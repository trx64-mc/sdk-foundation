// SPDX-License-Identifier: GPL-3.0-or-later
// Replaces vendor rtl/blockDevMux.sv (stays vendored unchanged, not compiled: its disk side; with fdd.sv and the sector side of the FDD images)
// The sector buffer of the disk faces (WP-R4a, docs/specs/msx-architecture.md 3.2, 9.2, 9.5) and the link of both to the app. Written for this core from the
// interfaces of the vendored `fdd` / `track_buffer` / `blockDevMux` (MSX_MiSTer, GPL-3.0-or-later, Copyright (c) 2025-2026 Molekula) which it replaces on the
// sector side; the sector service follows the shape of MultiCore's cores/cpc/trx/cpc_fdc.v (a block of 512 bytes at a time, the lines of 16 bytes through the
// host's DDR2 port, every wait bounded), not its code.
//
// WHAT IT HOLDS
//   * a 1 KiB block RAM: two pages of one 512 byte sector (a RAMB18). A page is tagged (drive, LBA of the .DSK image: (cylinder * sides + side) * spt + sector - 1)
//     and may be dirty (written by a face, not yet in the image). One face reads and writes it through the sector port below.
//   * the engine (clk_free = msx_free, never gated, so a write-back goes on while the menu has the machine frozen): serves the face's operations
//       RD  (drive, lba)  the sector is in the page `cur` (a hit, or fetched: mailbox -> staging sector in DDR2 -> the page), and then the next LBA is read ahead
//                         into the other page while the face streams this one
//       WR  (drive, lba)  a page for a sector the face is about to overwrite whole (no fetch): `cur` is that page
//       CM                commit: the page of the last WR is the sector (tagged, dirty); the write-back (page -> staging sector -> mailbox) runs in the background,
//                         in order, one at a time; a later RD of that LBA hits the page, so the face never reads an old sector
//   * the mount state of the two units, from the app's mount registers (the base's [sector_media] announces a unit: size, present), the geometry derived from the
//     size as the vendored `fdd` does (720 / 640 KB double sided, 360 / 320 KB single sided, 80 tracks; any other size: no disk), the read-only flag, and a
//     toggle at every (re)mount that a face turns into its disk-change latch;
//   * the timebase of a spinning disk (1 kHz, the MFM byte time of 32 us, the rotation of 200 ms with the index window of 4 ms), in machine time, so that two
//     faces share one and no rotation differs between them.
//
// THE LINK TO THE APP is the base's sector-server media kind (`[sector_media]`, coreapp/src/sectors.h: SectorMediaSpec; one request at a time in a mailbox, a
// staging sector in the DDR2 window), at the DISK registers 100-13F (9.5), `fw_addr` = offset - 0x100:
//   00-07 unit 0, 08-0F unit 1 (mount_reg = 0x100, mount_step = 8)   +0 b0 present (the base writes it last, 0 at eject; every write is a mount event)
//                                                                   +1 b0 read only (the app's msxdisk writes it; the base cannot say, 0 = writable)
//                                                                   +4..7 size, little endian, in SECTORS (the FEATURES bit below)
//   10 FEATURES  R  = 01   b0: the size registers hold sectors (feat_reg = 0x110, feat_sectors = 1)
//   14 MBOX      R  b0 pending, b1 write, b2 unit, b7:4 tag (a counter the core bumps with every request; done_tag_mask = 0xF0)   (mbox_status = 0x114)
//   18-1B LBA    R  little endian                                                                                                      (mbox_lba = 0x118)
//   1C DONE      W  answers the request when the tag in b7:4 is the pending one (a stale answer is ignored)                            (mbox_done = 0x11C)
//   20 STATUS    R  b0 a page is dirty or its write-back runs (the app waits for b0 = 0 before it ejects a unit), b1 the hub gave up on a line (sticky),
//                   b2 the engine is busy;  W1C: b1
//   24-27 FETCHES R, 28-2B FLUSHES R   32 bit counters of the sectors read from / written to the app (statistics; read, not latched: a torn value is possible)
//   30 STAGE_OFF R  the staging sector's DDR2 offset in the window (0x01000000 + it): 0x00B10000 (4 bytes, little endian, 30-33); the app checks it against its desc.toml
// The staging sector is bytes 0x000-0x1FF of the 64 KiB region of 3.2 at 0x01B10000; the rest of the region is not used (512 of 65,536 bytes).
//
// THE SECTOR PORT of a face (clk = msx_clk, levels only: the face holds f_req with f_op, f_drv, f_lba until f_ack, drops it, and starts the next operation when
// f_ack has fallen; a stopped msx_clk loses nothing; dropping f_req early cancels, the engine finishes what it started):
//   f_ra[8:0] -> f_rq[7:0]    read a byte of the page `cur` (one clk latency), valid after an RD's f_ack
//   f_we, f_wa[8:0], f_wd     write a byte into `cur`, after a WR's f_ack and before the CM
// THE HUB PORT (ui_clk) is coder M's (m1-mem.md 1): sb_req/sb_we/sb_line/sb_wdata/sb_mask, sb_done, sb_rdata; the region base 0x01B10000 is added here. A line that is
// not answered in 2^17 ui_clk ends as an error (STATUS b1). Two clocks between two commands (the hub's rule) are met: the engine needs more than that to start the next.
`timescale 1ns / 1ps
module msx_secbuf #(
    parameter int sysCLK = 21477270,
    parameter [31:0] STAGE_OFF = 32'h00B10000
) (
    input  logic        clk,                // msx_clk (gated): the faces, the timebase
    input  logic        clk_free,           // msx_free: the engine
    input  logic        rst_free,           // engine reset (no lock / power on)
    // timebase, clk
    output logic        t_ms,               // 1 kHz enable
    output logic        t_byte,             // 31.25 kHz enable: one MFM byte time (32 us); an FM face uses every second one
    output logic        t_rot0,             // first clk of a rotation (every 200 ms)
    output logic        t_idxw,             // the index window: the first 4 ms of a rotation
    // the drives, clk
    input  logic  [1:0] fdd_en,             // msx_config.fdd[1:0]: the machine has the drive (blockDevMux shows no image otherwise)
    output logic  [1:0] d_present,          // image mounted, a size of the four, and the drive is there
    output logic  [1:0] d_ds,               // double sided image
    output logic  [1:0] d_spt8,             // 8 sectors a track (640 / 320 KB), else 9
    output logic  [1:0] d_ro,               // read only
    output logic  [1:0] d_gen,              // toggles at every mount event of the unit
    // the sector port, clk
    input  logic        f_req,
    input  logic  [1:0] f_op,               // 0 RD, 1 WR, 2 CM
    input  logic        f_drv,
    input  logic [11:0] f_lba,
    output logic        f_ack,
    input  logic  [8:0] f_ra,
    output logic  [7:0] f_rq,
    input  logic        f_we,
    input  logic  [8:0] f_wa,
    input  logic  [7:0] f_wd,
    // the register window DISK, cpu_clk (msx_regs forwards 100-13F; rdata valid one clock after re, as px_rdata)
    input  logic        cpu_clk,
    input  logic        dk_we,
    input  logic        dk_re,
    input  logic  [5:0] fw_addr,
    input  logic  [7:0] fw_wdata,
    output logic  [7:0] dk_rdata,
    // the hub, ui_clk
    input  logic        ui_clk,
    input  logic        ui_rst,
    output logic        sb_req,             // coder M's msx_ddr contract (docs/handover/m1-mem.md, 1): held with the rest stable until sb_done
    output logic        sb_we,
    output logic [22:0] sb_line,            // DDR2 byte address >> 4
    output logic [127:0] sb_wdata,
    output logic [15:0] sb_mask,            // 0: whole line (bit i = 1: byte i is not written)
    input  logic        sb_done,            // one ui_clk: a write was taken, or the read's data is in sb_rdata
    input  logic [127:0] sb_rdata
);
    import FDC_PKG::*;
    logic        dirty_f = 1'b0, busy_f = 1'b0, herr_f = 1'b0;      // engine (clk_free) status, read by the app's side

    // ================================================================ the mount registers and the mailbox: cpu_clk
    logic  [1:0] m_present = 2'b00, m_ro = 2'b00, m_gen = 2'b00;
    logic [31:0] m_size [2] = '{32'd0, 32'd0};
    logic  [1:0] g_ok = 2'b00, g_ds = 2'b00, g_s8 = 2'b00;      // derived from the size, registered: they change only with a write of +0
    // mailbox: payload set by the engine (clk_free) before it toggles rq_tgl, quasi-static while pending
    logic        rq_tgl_f = 1'b0;                        // clk_free
    logic        mb_wr_f = 1'b0, mb_unit_f = 1'b0;
    logic [31:0] mb_lba_f = 32'd0;
    logic  [3:0] mb_tag_f = 4'd0;
    (* ASYNC_REG = "TRUE" *) logic [1:0] rq_s_c = 2'b00;  // cpu_clk
    logic        dn_tgl_c = 1'b0;
    wire         pending_c = rq_s_c[1] != dn_tgl_c;
    logic        dirty_c_s = 1'b0, herr_c_s = 1'b0, busy_c_s = 1'b0;
    (* ASYNC_REG = "TRUE" *) logic [1:0] dirty_s_c = 2'b00, busy_s_c = 2'b00;
    (* ASYNC_REG = "TRUE" *) logic [1:0] herr_s_c = 2'b00;
    logic        herr_clr_c = 1'b0;                       // cpu_clk toggle: W1C of STATUS b1
    logic [31:0] n_fetch_f = 32'd0, n_flush_f = 32'd0;

    function automatic logic [3:0] geo(input logic [31:0] sz);     // {ok, ds, spt8, -}
        case (sz)
            32'd1440: geo = 4'b1100;
            32'd1280: geo = 4'b1110;
            32'd720:  geo = 4'b1000;
            32'd640:  geo = 4'b1010;
            default:  geo = 4'b0000;
        endcase
    endfunction

    wire        reg_unit = fw_addr[3];
    wire  [3:0] geo_u = geo(m_size[reg_unit]);
    always_ff @(posedge cpu_clk) begin
        rq_s_c    <= {rq_s_c[0], rq_tgl_f};
        dirty_s_c <= {dirty_s_c[0], dirty_f};
        busy_s_c  <= {busy_s_c[0], busy_f};
        herr_s_c  <= {herr_s_c[0], herr_f};
        if (dk_we) begin
            if (fw_addr[5:4] == 2'b00) begin
                case (fw_addr[2:0])
                    3'd0: begin
                        m_present[reg_unit] <= fw_wdata[0];
                        m_gen[reg_unit]     <= ~m_gen[reg_unit];
                        g_ok[reg_unit]      <= geo_u[3] && fw_wdata[0];
                        g_ds[reg_unit]      <= geo_u[2];
                        g_s8[reg_unit]      <= geo_u[1];
                    end
                    3'd1: m_ro[reg_unit] <= fw_wdata[0];
                    3'd4: m_size[reg_unit][7:0]   <= fw_wdata;
                    3'd5: m_size[reg_unit][15:8]  <= fw_wdata;
                    3'd6: m_size[reg_unit][23:16] <= fw_wdata;
                    3'd7: m_size[reg_unit][31:24] <= fw_wdata;
                    default: ;
                endcase
            end
            if (fw_addr == 6'h1C && fw_wdata[7:4] == mb_tag_f && pending_c) dn_tgl_c <= ~dn_tgl_c;   // mb_tag_f is quasi-static while pending
            if (fw_addr == 6'h20 && fw_wdata[1]) herr_clr_c <= ~herr_clr_c;
        end
        if (dk_re || dk_we) begin
            case (fw_addr)
                6'h00, 6'h08: dk_rdata <= {7'd0, m_present[reg_unit]};
                6'h01, 6'h09: dk_rdata <= {7'd0, m_ro[reg_unit]};
                6'h04, 6'h0C: dk_rdata <= m_size[reg_unit][7:0];
                6'h05, 6'h0D: dk_rdata <= m_size[reg_unit][15:8];
                6'h06, 6'h0E: dk_rdata <= m_size[reg_unit][23:16];
                6'h07, 6'h0F: dk_rdata <= m_size[reg_unit][31:24];
                6'h10: dk_rdata <= 8'h01;
                6'h14: dk_rdata <= {mb_tag_f, 1'b0, mb_unit_f, mb_wr_f, pending_c};
                6'h18: dk_rdata <= mb_lba_f[7:0];
                6'h19: dk_rdata <= mb_lba_f[15:8];
                6'h1A: dk_rdata <= mb_lba_f[23:16];
                6'h1B: dk_rdata <= mb_lba_f[31:24];
                6'h20: dk_rdata <= {5'd0, busy_s_c[1], herr_s_c[1], dirty_s_c[1]};
                6'h24: dk_rdata <= n_fetch_f[7:0];
                6'h25: dk_rdata <= n_fetch_f[15:8];
                6'h26: dk_rdata <= n_fetch_f[23:16];
                6'h27: dk_rdata <= n_fetch_f[31:24];
                6'h28: dk_rdata <= n_flush_f[7:0];
                6'h29: dk_rdata <= n_flush_f[15:8];
                6'h2A: dk_rdata <= n_flush_f[23:16];
                6'h2B: dk_rdata <= n_flush_f[31:24];
                6'h30: dk_rdata <= STAGE_OFF[7:0];
                6'h31: dk_rdata <= STAGE_OFF[15:8];
                6'h32: dk_rdata <= STAGE_OFF[23:16];
                6'h33: dk_rdata <= STAGE_OFF[31:24];
                default: dk_rdata <= 8'd0;
            endcase
        end
    end

    // quasi-static mount bits and the toggles into clk and clk_free
    (* ASYNC_REG = "TRUE" *) logic [1:0] gen_s_m [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] gen_s_f [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] ok_s_m [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] ds_s_m [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] s8_s_m [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] ro_s_m [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] ds_s_f [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] s8_s_f [2];
    (* ASYNC_REG = "TRUE" *) logic [1:0] dn_s_f = 2'b00;
    (* ASYNC_REG = "TRUE" *) logic [1:0] herrc_s_f = 2'b00;
    initial for (int i = 0; i < 2; i++) begin
        gen_s_m[i] = 2'b00; gen_s_f[i] = 2'b00; ok_s_m[i] = 2'b00; ds_s_m[i] = 2'b00; s8_s_m[i] = 2'b00; ro_s_m[i] = 2'b00; ds_s_f[i] = 2'b00; s8_s_f[i] = 2'b00;
    end
    always_ff @(posedge clk) begin
        for (int i = 0; i < 2; i++) begin
            gen_s_m[i] <= {gen_s_m[i][0], m_gen[i]};
            ok_s_m[i]  <= {ok_s_m[i][0], g_ok[i]};
            ds_s_m[i]  <= {ds_s_m[i][0], g_ds[i]};
            s8_s_m[i]  <= {s8_s_m[i][0], g_s8[i]};
            ro_s_m[i]  <= {ro_s_m[i][0], m_ro[i]};
        end
    end
    always_comb begin
        for (int i = 0; i < 2; i++) begin
            d_present[i] = ok_s_m[i][1] && fdd_en[i];
            d_ds[i]      = ds_s_m[i][1];
            d_spt8[i]    = s8_s_m[i][1];
            d_ro[i]      = ro_s_m[i][1];
            d_gen[i]     = gen_s_m[i][1];
        end
    end

    // ================================================================ the timebase, clk (machine time)
    // The phase accumulators of the vendored clockEnabler: the period alternates between the two whole clock counts around the ideal one.
    localparam int W = $clog2(sysCLK + 1);
    logic [W-1:0] acc_ms = '0, acc_b = '0;
    wire  [W-1:0] wrap_ms = W'(sysCLK - 1000), wrap_b = W'(sysCLK - 31250);
    assign t_ms   = acc_ms >= wrap_ms;
    assign t_byte = acc_b  >= wrap_b;
    localparam int ROT = sysCLK / 5;
    localparam int INDEX_LEN = ROT / 50;
    logic [$clog2(ROT)-1:0] angle = '0;
    always_ff @(posedge clk) begin
        acc_ms <= t_ms ? acc_ms - wrap_ms : acc_ms + W'(1000);
        acc_b  <= t_byte ? acc_b - wrap_b : acc_b + W'(31250);
        angle  <= angle == ($clog2(ROT))'(ROT - 1) ? '0 : angle + 1'b1;
    end
    assign t_rot0 = angle == '0;
    assign t_idxw = angle < ($clog2(ROT))'(INDEX_LEN);

    // ================================================================ the page RAM: port A clk_free (engine), port B clk (face); one process a port
    logic [7:0] mem [0:1023];
    initial for (int k = 0; k < 1024; k++) mem[k] = 8'd0;
    logic [9:0] a_addr = 10'd0;
    logic [7:0] a_d = 8'd0, a_q = 8'd0;
    logic       a_we = 1'b0;
    logic       cur = 1'b0;                              // the page the face works in (clk_free)
    logic [7:0] b_q = 8'd0;
    wire  [9:0] b_addr = {cur, f_we ? f_wa : f_ra};
    always @(posedge clk_free) begin
        if (a_we) begin mem[a_addr] <= a_d; a_q <= a_d; end else a_q <= mem[a_addr];
    end
    always @(posedge clk) begin
        if (f_we) begin mem[b_addr] <= f_wd; b_q <= f_wd; end else b_q <= mem[b_addr];
    end
    assign f_rq = b_q;

    // ================================================================ the hub side, ui_clk: one line at a time by toggles
    logic        x_tgl = 1'b0, x_we = 1'b0;               // clk_free: request, held with x_line, x_wdata until the answer
    logic  [4:0] x_line = 5'd0;
    logic [127:0] x_wdata = 128'd0;
    logic        xd_tgl = 1'b0;                           // ui_clk: answer
    logic [127:0] xd_rdata = 128'd0;
    logic        xd_err = 1'b0;
    (* ASYNC_REG = "TRUE" *) logic [2:0] xr_s = 3'b000;
    (* ASYNC_REG = "TRUE" *) logic [1:0] xd_s_f = 2'b00;
    logic  [1:0] us = 2'd0;
    logic [16:0] utmr = 17'd0;
    logic        h_req_i = 1'b0, h_we_i = 1'b0;
    logic  [4:0] h_line_i = 5'd0;
    logic [127:0] h_wd_i = 128'd0;
    localparam [22:0] REGION = 23'h1B1000;                // 0x01B10000 >> 4
    assign sb_req = h_req_i; assign sb_we = h_we_i; assign sb_line = REGION + {18'd0, h_line_i}; assign sb_wdata = h_wd_i; assign sb_mask = 16'h0000;
    always_ff @(posedge ui_clk) begin
        xr_s <= {xr_s[1:0], x_tgl};
        if (ui_rst) begin
            us <= 2'd0; h_req_i <= 1'b0;
            if (xd_tgl != xr_s[2]) begin xd_err <= 1'b1; xd_tgl <= xr_s[2]; end     // the line in flight is answered as failed
        end else case (us)
            2'd0: begin
                utmr <= 17'd0;
                if (xr_s[2] != xd_tgl) begin h_req_i <= 1'b1; h_we_i <= x_we; h_line_i <= x_line; h_wd_i <= x_wdata; us <= 2'd1; end   // a level: never missed
            end
            default: begin
                utmr <= utmr + 17'd1;
                if (sb_done) begin
                    h_req_i <= 1'b0; xd_rdata <= sb_rdata; xd_err <= 1'b0; xd_tgl <= ~xd_tgl; us <= 2'd0;      // sb_req falls the clock after sb_done; the next command waits two (hub)
                end else if (&utmr) begin h_req_i <= 1'b0; xd_err <= 1'b1; xd_tgl <= ~xd_tgl; us <= 2'd0; end
            end
        endcase
    end

    // ================================================================ the engine, clk_free
    logic        pv [2];
    logic        pd [2];                                  // dirty: written, not yet in the image
    logic        pdrv [2];
    logic [11:0] plba [2];
    logic        first_d = 1'b0;                          // the dirty page that goes first
    logic        w_drv = 1'b0;                            // the sector the last WR announced
    logic [11:0] w_lba = 12'd0;
    initial for (int i = 0; i < 2; i++) begin pv[i] = 1'b0; pd[i] = 1'b0; pdrv[i] = 1'b0; plba[i] = 12'd0; end

    typedef enum logic [4:0] {
        S_IDLE, S_MB, S_MB2, S_MBW, S_FL0, S_FLS, S_FLW, S_FILL0, S_FILLW, S_FILLP, S_FETCH_DONE, S_FLUSH_DONE
    } st_t;
    st_t         st = S_IDLE;
    logic        job_fl = 1'b0;                           // the job in S_MB..: a flush (mailbox write) or a fetch
    logic        job_pg = 1'b0, job_drv = 1'b0;
    logic [11:0] job_lba = 12'd0;
    logic        job_face = 1'b0;                         // a fetch the face waits for: ack when it is in
    logic  [4:0] ln = 5'd0;
    logic  [4:0] kk = 5'd0;
    logic [127:0] acc = 128'd0;
    logic [127:0] lat = 128'd0;
    logic        ack_r = 1'b0;
    logic        gen_seen [2];
    logic        gen_ev [2];
    initial begin gen_seen[0] = 1'b0; gen_seen[1] = 1'b0; gen_ev[0] = 1'b0; gen_ev[1] = 1'b0; end
    logic        ra_arm = 1'b0, ra_drv = 1'b0;            // read-ahead candidate after an RD
    logic [11:0] ra_lba = 12'd0;
    (* ASYNC_REG = "TRUE" *) logic [1:0] req_s = 2'b00;
    logic        req_q = 1'b0;
    assign f_ack = ack_r;

    // nothing of the face is trusted before it has been stable: the request is a level of clk, the engine samples it two clock_free later
    wire        rq   = req_s[1] && !ack_r;                  // a request not yet answered
    wire        hit0 = pv[0] && pdrv[0] == f_drv && plba[0] == f_lba;
    wire        hit1 = pv[1] && pdrv[1] == f_drv && plba[1] == f_lba;
    wire        hit  = hit0 || hit1;
    wire        hpg  = hit1 && !hit0;
    wire        oth  = ~cur;
    function automatic logic [11:0] nsec(input logic ds, input logic s8);
        nsec = ds ? (s8 ? 12'd1280 : 12'd1440) : (s8 ? 12'd640 : 12'd720);
    endfunction
    wire        ra_ok = ra_arm && !pd[oth] && ra_lba < nsec(ds_s_f[ra_drv][1], s8_s_f[ra_drv][1]) &&
                        !(pv[0] && pdrv[0] == ra_drv && plba[0] == ra_lba) && !(pv[1] && pdrv[1] == ra_drv && plba[1] == ra_lba);

    always_ff @(posedge clk_free) begin
        req_s <= {req_s[0], f_req};
        dn_s_f <= {dn_s_f[0], dn_tgl_c};
        xd_s_f <= {xd_s_f[0], xd_tgl};
        herrc_s_f <= {herrc_s_f[0], herr_clr_c};
        for (int i = 0; i < 2; i++) begin
            gen_s_f[i] <= {gen_s_f[i][0], m_gen[i]};
            ds_s_f[i]  <= {ds_s_f[i][0], g_ds[i]};
            s8_s_f[i]  <= {s8_s_f[i][0], g_s8[i]};
        end
        dirty_f <= pd[0] || pd[1] || st == S_FL0 || st == S_FLS || st == S_FLW || ((st == S_MB || st == S_MB2 || st == S_MBW) && job_fl);
        busy_f  <= st != S_IDLE;
        if (herrc_s_f[1] != herrc_s_f[0]) herr_f <= 1'b0;
        a_we <= 1'b0;
        if (!req_s[1]) ack_r <= 1'b0;
        if (rst_free) begin
            st <= S_IDLE; ack_r <= 1'b0; cur <= 1'b0; ra_arm <= 1'b0;
            for (int i = 0; i < 2; i++) begin pv[i] <= 1'b0; pd[i] <= 1'b0; end
            rq_tgl_f <= dn_s_f[1]; x_tgl <= xd_s_f[1];
        end else begin
            case (st)
            S_IDLE: begin
                // a (re)mounted unit: its pages are not the image any more (a dirty page of it is dropped: the app drains the write-back before it ejects, STATUS b0)
                if (gen_ev[0] || gen_ev[1]) begin
                    for (int i = 0; i < 2; i++) begin
                        if (pv[i] && (pdrv[i] ? gen_ev[1] : gen_ev[0])) begin pv[i] <= 1'b0; pd[i] <= 1'b0; end
                    end
                    if (ra_arm && (ra_drv ? gen_ev[1] : gen_ev[0])) ra_arm <= 1'b0;
                    gen_ev[0] <= 1'b0; gen_ev[1] <= 1'b0;
                end else if (rq) begin
                    case (f_op)
                    2'd0: begin                                                    // RD
                        if (hit) begin
                            cur <= hpg; ack_r <= 1'b1;
                            ra_arm <= 1'b1; ra_drv <= f_drv; ra_lba <= f_lba + 12'd1;
                        end else if (pd[oth]) begin                                // the victim is still to be written back
                            job_pg <= oth; st <= S_FL0; job_fl <= 1'b1; ln <= 5'd0; kk <= 5'd0;
                        end else begin
                            job_pg <= oth; job_drv <= f_drv; job_lba <= f_lba; job_fl <= 1'b0; job_face <= 1'b1; pv[oth] <= 1'b0;
                            st <= S_MB;
                        end
                    end
                    2'd1: begin                                                    // WR
                        if (!pd[oth]) begin cur <= oth; pv[oth] <= 1'b0; w_drv <= f_drv; w_lba <= f_lba; ack_r <= 1'b1; ra_arm <= 1'b0; end
                        else if (!pd[cur]) begin pv[cur] <= 1'b0; w_drv <= f_drv; w_lba <= f_lba; ack_r <= 1'b1; ra_arm <= 1'b0; end
                        else begin job_pg <= first_d; st <= S_FL0; job_fl <= 1'b1; ln <= 5'd0; kk <= 5'd0; end
                    end
                    2'd2: begin                                                    // CM
                        pv[cur] <= 1'b1; pd[cur] <= 1'b1; pdrv[cur] <= w_drv; plba[cur] <= w_lba;
                        if (!pd[oth]) first_d <= cur;
                        ack_r <= 1'b1;
                    end
                    default: ack_r <= 1'b1;
                    endcase
                end else if (pd[0] || pd[1]) begin                                 // the write-back, in order
                    job_pg <= (pd[0] && pd[1]) ? first_d : pd[1]; job_fl <= 1'b1; st <= S_FL0; ln <= 5'd0; kk <= 5'd0;
                end else if (ra_ok) begin                                          // read ahead into the page the face does not hold
                    job_pg <= oth; job_drv <= ra_drv; job_lba <= ra_lba; job_fl <= 1'b0; job_face <= 1'b0; pv[oth] <= 1'b0; ra_arm <= 1'b0;
                    st <= S_MB;
                end else if (ra_arm) ra_arm <= 1'b0;
            end
            // ---------------- flush: the page into the staging sector, then the mailbox
            S_FL0: begin                                                           // kk 0..15: addresses; the byte of kk arrives at kk + 2
                a_addr <= {job_pg, ln[4:0], kk[3:0]};
                kk <= kk + 5'd1;
                if (kk >= 5'd2) acc[8 * (int'(kk) - 2) +: 8] <= a_q;
                if (kk == 5'd17) st <= S_FLS;
            end
            S_FLS: begin
                x_we <= 1'b1; x_line <= ln; x_wdata <= acc; x_tgl <= ~x_tgl; st <= S_FLW;
            end
            S_FLW: if (xd_s_f[1] == x_tgl) begin
                if (xd_err) herr_f <= 1'b1;
                if (ln == 5'd31) begin
                    job_drv <= pdrv[job_pg]; job_lba <= plba[job_pg];
                    st <= S_MB;
                end else begin ln <= ln + 5'd1; kk <= 5'd0; st <= S_FL0; end
            end
            // ---------------- the mailbox: fetch (read) or flush (write)
            S_MB: begin
                mb_wr_f <= job_fl; mb_unit_f <= job_drv; mb_lba_f <= {20'd0, job_lba}; mb_tag_f <= mb_tag_f + 4'd1;
                st <= S_MB2;
            end
            S_MB2: begin rq_tgl_f <= ~rq_tgl_f; st <= S_MBW; end                     // the payload was set a clock before the toggle
            S_MBW: if (dn_s_f[1] == rq_tgl_f) begin
                if (job_fl) st <= S_FLUSH_DONE; else begin ln <= 5'd0; st <= S_FILL0; end
            end
            // ---------------- fetch: the staging sector into the page
            S_FILL0: begin x_we <= 1'b0; x_line <= ln; x_tgl <= ~x_tgl; st <= S_FILLW; end
            S_FILLW: if (xd_s_f[1] == x_tgl) begin
                if (xd_err) herr_f <= 1'b1;
                lat <= xd_rdata; kk <= 5'd0; st <= S_FILLP;
            end
            S_FILLP: begin
                a_addr <= {job_pg, ln[4:0], kk[3:0]}; a_d <= lat[8 * kk[3:0] +: 8]; a_we <= 1'b1;
                kk <= kk + 5'd1;
                if (kk[3:0] == 4'd15) begin
                    if (ln == 5'd31) st <= S_FETCH_DONE; else begin ln <= ln + 5'd1; st <= S_FILL0; end
                end
            end
            S_FETCH_DONE: begin
                n_fetch_f <= n_fetch_f + 32'd1;
                // a unit (re)mounted while its sector was on the way is not the one that was asked
                if (!(job_drv ? gen_ev[1] : gen_ev[0])) begin pv[job_pg] <= 1'b1; pdrv[job_pg] <= job_drv; plba[job_pg] <= job_lba; end
                if (job_face) begin
                    if (job_drv == f_drv && job_lba == f_lba && req_s[1]) begin
                        cur <= job_pg; ack_r <= 1'b1;
                        ra_arm <= 1'b1; ra_drv <= job_drv; ra_lba <= job_lba + 12'd1;
                    end
                end
                st <= S_IDLE;
            end
            S_FLUSH_DONE: begin
                n_flush_f <= n_flush_f + 32'd1;
                pd[job_pg] <= 1'b0;
                if (pd[~job_pg]) first_d <= ~job_pg;
                st <= S_IDLE;
            end
            default: st <= S_IDLE;
            endcase
        end
        for (int i = 0; i < 2; i++)                                                 // after the case: an event meanwhile beats the clearing in S_IDLE
            if (gen_s_f[i][1] != gen_seen[i]) begin gen_seen[i] <= gen_s_f[i][1]; gen_ev[i] <= 1'b1; end
    end
endmodule
