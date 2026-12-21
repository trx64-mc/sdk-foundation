// SPDX-License-Identifier: GPL-3.0-or-later
// The cache of the MSX core's system memory (docs/specs/msx-architecture.md 3.3, 3.4). Own file of this core; the lookup/fill/queue structure follows
// MultiCore cores/snes/trx/snes_mem.v and snes_cch.v (a captured request, a tag read, a compare, a registered miss that holds the machine, an engine that
// fills a line and writes the tag last).
//
// Everything here runs on `fclk` = msx_free, the ungated copy of the machine's clock (rtl/msx_clk.v); the machine runs on msx_clk, the same MMCM
// output through a BUFGCE whose enable is `run` = ... && !stall (msx_clk.v). The machine's bus (msx_top ch1..ch3) changes only after an edge that
// the gate let through, so the request visible after machine edge k is looked up at the next fclk edge k+1 whatever the gate does, and the answer is
// ready before edge k+2, the earliest edge the CPU samples it (3.3). The CPU's address and ram_cs stay for the whole bus cycle (>= 3 clocks), which is
// what lets a stalled lookup be repeated every fclk until it hits.
//
// Data   dmem  512 sets x 2 ways x 16 bytes = 16 KiB, one 256-bit word per set, byte write enables (32): 4 RAMB36 in SDP mode.
// Tags   tmem  512 x 30: {v1, tag1[13:0], v0, tag0[13:0]}, tag = sysaddr[26:13], set = sysaddr[12:4]: 1 RAMB18. The LRU bit per set is 512 bits of LUT RAM.
// Reads  the set is read in every clock (ch1's address, or ch2's when ch1 is idle and a flash write waits); stage C (after the edge) compares the two
//        tags with the registered address `a_q` and picks the byte of the hit way: `ch1_q`. A read that is not in the cache (or any read under
//        the bypass, CTRL b3) is a miss: `stall` falls the machine's gate before the next edge, the engine closes the open write entry, queues a fill
//        behind it (the hub keeps the order), takes the line, writes data then tag, and the compare turns into a hit.
// Writes write-through, no allocate on a miss, byte update on a hit. A write is committed once (a new request: the request differs from the one of
//        the clock before, `new_q`; a write that finds no room is retried, `wretry_q`). The committed byte goes into the open entry of the write queue
//        (one 16-byte line, a byte mask): a write to the same line merges, one to another line, a fill, 64 clocks of age or a sweep close the entry and
//        push it into the hub's FIFO (msx_ddr.v), in order. ch2 (the flash programmer, write only) uses the same path in clocks where ch1 has no request
//        and no fill is running; its `done` is the commit.
// Bypass CTRL b3 (every access misses; the uncached path 0x02000000 + sysaddr): every read of ch1 goes to the DDR2 as a fill whose line is not cached but held in
//        `ub_line` for the access that asked (a new request clears it), and both transitions of the bit sweep the cache, so no stale line remains.
// INVAL  (any write to 0A6): a sweep writes 0 into all 512 tag words (512 clocks, `stall` meanwhile); STATUS b7 stays 0 until it is over.
//
// Critical path (3.3): tmem clk-to-out -> tag compare (14 bits + valid, two ways) -> miss -> `stall` -> msx_clk.v `run` -> BUFGCE CE, in one 46.6 ns period;
// about 4 LUT levels after the tag RAM. The byte path to the CPU: dmem clk-to-out -> 16:1 byte select (from `a_q`, early) -> way select by the compare
// (one LUT) -> bypass select -> ch1_q. The address path: the machine's registers -> slots -> ch1_addr -> set -> tmem/dmem address, also one clock.
`timescale 1ns / 1ps
module msx_mem (
    input  wire         fclk,                   // msx_free
    input  wire         cpu_clk,
    // ---- the machine (msx_top ch1..ch3), combinational from its registers on msx_clk
    input  wire [26:0]  ch1_addr,               // sysaddr (0x02000000 + sysaddr is the DDR2 byte address)
    input  wire [7:0]   ch1_data,
    input  wire         ch1_rnw,
    input  wire         ch1_ram_cs,
    output wire [7:0]   ch1_q,
    output wire         ch1_ready,
    output wire         ch1_done,
    input  wire [26:0]  ch2_addr,               // the flash programmer: writes only
    input  wire [7:0]   ch2_data,
    input  wire         ch2_rnw,
    input  wire         ch2_ram_cs,
    output wire [7:0]   ch2_q,
    output wire         ch2_ready,
    output wire         ch2_done,
    output wire [7:0]   ch3_q,                  // nvram's backup: idle (inert until WP-R2 removes it)
    output wire         ch3_ready,
    output wire         ch3_done,
    input  wire         acc_start,              // msx_top cpu_acc_start: a read that follows an access without a gap is a new request
    output wire         stall,                  // into msx_clk.v: the gate shuts before the next machine edge
    // ---- controls and status, cpu_clk
    input  wire         bypass_c,               // CTRL b3
    input  wire         inval_c,                // INVAL: one cpu_clk
    output wire         wr_idle_c,              // STATUS b7: no machine write in flight, and no invalidate under way
    // ---- the forwarded register bus `mm` of msx_regs.v (cpu_clk): TAPE 0F0-0F7, STATS 188-1BF. fw_addr[12:0] is the offset in page 0.
    input  wire         mm_we,
    input  wire         mm_re,
    input  wire [12:0]  fw_addr,
    input  wire [7:0]   fw_wdata,
    output reg  [7:0]   mm_rdata = 8'd0,        // registered at the clock mm_re is high
    // ---- the tape's registers to msx_avl.sv (cpu_clk)
    output wire [26:0]  tape_size,
    output wire         tape_go_tgl,
    output wire         tape_clr_tgl,
    input  wire [7:0]   tape_stat,              // b0 sticky address error, b1 strobe not yet done (cpu_clk, from msx_avl)
    // ---- the hub (msx_ddr.v)
    output wire         fq_we,
    output wire [167:0] fq_wd,
    input  wire [4:0]   fq_cnt,
    input  wire         cc_done_tgl,
    input  wire [127:0] cc_line
);
    // ------------------------------------------------------------------ the controls onto fclk
    reg         inval_tgl = 1'b0;                                   // cpu_clk
    always @(posedge cpu_clk) if (inval_c) inval_tgl <= ~inval_tgl;
    (* ASYNC_REG = "TRUE" *) reg [2:0] inv_s = 3'b000;
    (* ASYNC_REG = "TRUE" *) reg [1:0] byp_s = 2'b00;
    reg         byp_q = 1'b0;
    always @(posedge fclk) begin
        inv_s <= {inv_s[1:0], inval_tgl};
        byp_s <= {byp_s[0], bypass_c};
        byp_q <= byp_s[1];
    end
    wire        bypass   = byp_s[1];                                // quasi-static
    wire        sweep_ev = (inv_s[2] ^ inv_s[1]) | (byp_s[1] ^ byp_q);

    localparam [2:0] EN_IDLE = 3'd0, EN_CLOSE = 3'd1, EN_PUSH = 3'd2, EN_WAIT = 3'd3, EN_DATA = 3'd4, EN_TAG = 3'd5, EN_COOL1 = 3'd6, EN_COOL2 = 3'd7;
    reg  [2:0]  en_st = EN_IDLE;
    // ------------------------------------------------------------------ the request: stage L (the edge that samples the address)
    reg  [26:0] p_addr = 27'd0;
    reg  [7:0]  p_data = 8'd0;
    reg         p_cs = 1'b0, p_rnw = 1'b1;
    wire        new1 = ch1_ram_cs & (~p_cs | (ch1_addr != p_addr) | (ch1_rnw != p_rnw) | (~ch1_rnw & (ch1_data != p_data)) | acc_start);
    reg         c2_served = 1'b0;
    wire        c2_pend = ch2_ram_cs & ~c2_served;
    reg         miss_q = 1'b0;
    reg         room_ok_q = 1'b1;
    reg         sw_pend = 1'b0, sw_run = 1'b0;
    wire        sw_busy = sw_pend | sw_run;
    wire        sel2 = c2_pend & ~ch2_rnw & ~ch1_ram_cs & (en_st == EN_IDLE) & ~miss_q & ~sw_busy & room_ok_q;
    wire [26:0] la = sel2 ? ch2_addr : ch1_addr;
    wire [8:0]  rset = la[12:4];

    reg  [26:0] a_q = 27'd0;                                        // stage C: the request whose set was read at the last edge
    reg  [7:0]  d_q = 8'd0;
    reg         cs1_q = 1'b0, cs2_q = 1'b0, rd_q = 1'b1, new_q = 1'b0, wretry_q = 1'b0, collide_q = 1'b0;
    always @(posedge fclk) begin
        p_addr <= ch1_addr; p_data <= ch1_data; p_cs <= ch1_ram_cs; p_rnw <= ch1_rnw;
        a_q    <= la;
        d_q    <= sel2 ? ch2_data : ch1_data;
        cs1_q  <= ch1_ram_cs;                                       // sel2 needs ch1_ram_cs low
        cs2_q  <= sel2;
        rd_q   <= ch1_rnw;
        new_q  <= new1;
    end

    // ------------------------------------------------------------------ the RAMs
    wire [29:0] tq;
    wire [255:0] dq;
    reg         t_we;
    reg  [8:0]  t_wa;
    reg  [29:0] t_wd;
    (* ram_style = "block" *) reg [29:0] tmem [0:511];
    reg  [29:0] tq_r = 30'd0;
    integer     ti;
    initial for (ti = 0; ti < 512; ti = ti + 1) tmem[ti] = 30'd0;
    always @(posedge fclk) begin
        if (t_we) tmem[t_wa] <= t_wd;
        tq_r <= tmem[rset];
    end
    assign tq = tq_r;

    reg         d_wen_fill;
    reg  [31:0] d_we;
    reg  [8:0]  d_wa;
    reg  [255:0] d_wd;
    (* ram_style = "block" *) reg [255:0] dmem [0:511];
    reg  [255:0] dq_r = 256'd0;
    integer     di;
    always @(posedge fclk) begin
        for (di = 0; di < 32; di = di + 1)
            if (d_we[di]) dmem[d_wa][8 * di +: 8] <= d_wd[8 * di +: 8];
        dq_r <= dmem[rset];
    end
    assign dq = dq_r;

    reg         lru_mem [0:511];
    integer     li;
    initial for (li = 0; li < 512; li = li + 1) lru_mem[li] = 1'b0;
    reg         lru_we_q = 1'b0, lru_wd_q = 1'b0;
    reg  [8:0]  lru_wa_q = 9'd0;
    reg         lru_we;
    reg  [8:0]  lru_wa;
    reg         lru_wd;
    always @(posedge fclk) if (lru_we) lru_mem[lru_wa] <= lru_wd;
    wire        lru_r = lru_mem[a_q[12:4]];                         // the way to replace

    // ------------------------------------------------------------------ stage C: compare, hit, the answer
    reg         ub_ok = 1'b0;
    reg  [127:0] ub_line = 128'd0;
    wire [13:0] want = a_q[26:13];
    wire        h0 = tq[14] & (tq[13:0]  == want) & ~bypass;
    wire        h1 = tq[29] & (tq[28:15] == want) & ~bypass;
    wire        hit_c = h0 | h1;
    wire        hit_all = hit_c | (bypass & ub_ok);
    wire        miss = cs1_q & rd_q & ~hit_all;
    wire [3:0]  bi = a_q[3:0];
    wire [7:0]  b0 = dq[8 * bi +: 8];
    wire [7:0]  b1 = dq[128 + 8 * bi +: 8];
    wire [7:0]  bu = ub_line[8 * bi +: 8];
    assign ch1_q = bypass ? bu : (h1 ? b1 : b0);
    assign ch1_ready = 1'b1;                                        // the pacer holds the clock instead of a wait: a request is always accepted
    assign ch1_done  = 1'b1;
    assign ch2_q     = 8'hFF;
    assign ch2_ready = ~c2_served;
    assign ch2_done  = c2_served;
    assign ch3_q     = 8'hFF;
    assign ch3_ready = 1'b1;
    assign ch3_done  = 1'b1;

    wire        wvalid1  = cs1_q & ~rd_q & (new_q | wretry_q);
    wire        commit1  = wvalid1 & room_ok_q & ~sw_busy;
    wire        commit2  = cs2_q;
    wire        commit   = commit1 | commit2;
    wire        wblocked = wvalid1 & (~room_ok_q | sw_busy);
    assign stall = miss | wblocked | collide_q | sw_busy;
    always @(posedge fclk) begin
        miss_q   <= miss;
        wretry_q <= wvalid1 & ~commit1;
        room_ok_q <= (fq_cnt <= 5'd12);
        if (~ch2_ram_cs) c2_served <= 1'b0;
        else if (commit2 | (c2_pend & ch2_rnw)) c2_served <= 1'b1;
    end

    // ------------------------------------------------------------------ the write queue's open entry
    reg         op_v = 1'b0;
    reg  [22:0] op_line = 23'd0;
    reg  [127:0] op_data = 128'd0;
    reg  [15:0] op_mask = 16'd0;
    reg  [6:0]  op_age = 7'd0;
    wire [22:0] c_line = a_q[26:4];
    wire        same = op_v & (op_line == c_line);
    wire [15:0] lane = 16'd1 << a_q[3:0];
    wire        push_old = commit & op_v & ~same;
    wire        age_hit = op_v & (op_age == 7'd63);
    // the engine
    reg  [22:0] m_line = 23'd0;
    reg         m_way = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] cc_s = 3'b000;
    wire        cc_ev = cc_s[2] ^ cc_s[1];
    wire        eng_close = (en_st == EN_CLOSE) & op_v & room_ok_q & ~commit;
    wire        eng_rd    = (en_st == EN_PUSH) & room_ok_q & ~commit;
    wire        push_age  = ~commit & (en_st == EN_IDLE) & age_hit & room_ok_q;
    assign fq_we = push_old | push_age | eng_close | eng_rd;
    assign fq_wd = eng_rd ? {1'b1, m_line, 128'd0, 16'd0} : {1'b0, op_line, op_data, op_mask};
    always @(posedge fclk) begin
        if (commit) begin
            if (same) begin
                op_data[8 * a_q[3:0] +: 8] <= d_q;
                op_mask <= op_mask | lane;
            end else begin
                op_v    <= 1'b1;
                op_line <= c_line;
                op_data <= {16{d_q}};
                op_mask <= lane;
                op_age  <= 7'd0;
            end
        end else begin
            if (push_age | eng_close) op_v <= 1'b0;
            if (op_v && op_age != 7'd63) op_age <= op_age + 7'd1;
        end
    end

    // ------------------------------------------------------------------ the engine: fill, bypass fetch
    wire        victim = ~tq[14] ? 1'b0 : ~tq[29] ? 1'b1 : lru_r;
    always @(posedge fclk) begin
        cc_s <= {cc_s[1:0], cc_done_tgl};
        case (en_st)
        EN_IDLE: if (miss_q & ~sw_busy) begin
            m_line <= a_q[26:4];
            m_way  <= victim;
            en_st  <= EN_CLOSE;
        end
        EN_CLOSE: if (~commit & (~op_v | room_ok_q)) en_st <= EN_PUSH;
        EN_PUSH:  if (room_ok_q & ~commit) en_st <= EN_WAIT;
        EN_WAIT:  if (cc_ev) begin
            if (bypass) begin ub_line <= cc_line; en_st <= EN_COOL1; end
            else en_st <= EN_DATA;
        end
        EN_DATA:  en_st <= EN_TAG;
        EN_TAG:   en_st <= EN_COOL1;
        EN_COOL1: en_st <= EN_COOL2;               // the lookup of the tag edge still saw the old tag; its miss is dropped before idle looks
        default:  en_st <= EN_IDLE;
        endcase
    end

    // the bypass line: set when the fetch arrives, dropped by the next new request or a sweep
    always @(posedge fclk) begin
        if (en_st == EN_WAIT && cc_ev && bypass) ub_ok <= 1'b1;
        else if (new1 | sweep_ev | sw_run) ub_ok <= 1'b0;
    end

    // ------------------------------------------------------------------ the sweep (INVAL, both edges of the bypass bit)
    reg  [9:0]  sw_cnt = 10'd0;
    reg         inv_cap = 1'b0, inv_ack = 1'b0;
    always @(posedge fclk) begin
        if (sw_pend & ~sw_run & (en_st == EN_IDLE)) begin
            sw_run <= 1'b1; sw_cnt <= 10'd0; sw_pend <= 1'b0; inv_cap <= inv_s[1];
        end else if (sw_run) begin
            sw_cnt <= sw_cnt + 10'd1;
            if (sw_cnt == 10'd511) begin sw_run <= 1'b0; inv_ack <= inv_cap; end
        end
        if (sweep_ev) sw_pend <= 1'b1;
    end

    // ------------------------------------------------------------------ the RAM write ports
    wire        hw_we = commit & hit_c;
    wire [31:0] hw_lanes = 32'd1 << {h1, a_q[3:0]};
    wire        en_data = (en_st == EN_DATA);
    wire        en_tag  = (en_st == EN_TAG);
    always @(*) begin
        d_we = en_data ? (m_way ? 32'hFFFF0000 : 32'h0000FFFF) : (hw_we ? hw_lanes : 32'd0);
        d_wa = en_data ? m_line[8:0] : a_q[12:4];
        d_wd = en_data ? {cc_line, cc_line} : {32{d_q}};
        if (sw_run) begin t_we = 1'b1; t_wa = sw_cnt[8:0]; t_wd = 30'd0; end
        else begin
            t_we = en_tag & ~bypass;
            t_wa = m_line[8:0];
            t_wd = m_way ? {1'b1, m_line[22:9], tq[14:0]} : {tq[29:15], 1'b1, m_line[22:9]};
        end
        lru_we = en_tag | lru_we_q;
        lru_wa = en_tag ? m_line[8:0] : lru_wa_q;
        lru_wd = en_tag ? ~m_way : lru_wd_q;
    end
    always @(posedge fclk) begin
        lru_we_q <= cs1_q & hit_c;
        lru_wa_q <= a_q[12:4];
        lru_wd_q <= ~h1;
        // a write that hits writes its byte at this edge; a read of the same set looked up at this edge sees the old word: that lookup is repeated
        collide_q <= hw_we & ch1_ram_cs & ch1_rnw & (la[12:4] == a_q[12:4]);
    end

    // ------------------------------------------------------------------ the status, the statistics
    wire        idle_f = ~op_v & (fq_cnt == 5'd0) & ~sw_busy & (en_st == EN_IDLE) & ~wvalid1 & ~cs2_q;
    (* ASYNC_REG = "TRUE" *) reg [1:0] idle_s = 2'b00, ack_s = 2'b00;
    always @(posedge cpu_clk) begin
        idle_s <= {idle_s[0], idle_f};
        ack_s  <= {ack_s[0], inv_ack};
    end
    assign wr_idle_c = idle_s[1] & (ack_s[1] == inval_tgl);

    reg  [31:0] f_fills = 32'd0, f_writes = 32'd0, f_stall = 32'd0;
    reg  [7:0]  f_qhw = 8'd0;
    reg  [31:0] sh_fills = 32'd0, sh_writes = 32'd0, sh_stall = 32'd0;
    reg  [7:0]  sh_qhw = 8'd0;
    always @(posedge fclk) begin
        if (eng_rd) f_fills <= f_fills + 32'd1;
        if (commit) f_writes <= f_writes + 32'd1;
        if (stall) f_stall <= f_stall + 32'd1;
        if ({3'b000, fq_cnt} > f_qhw) f_qhw <= {3'b000, fq_cnt};
    end
    // cpu_clk asks for a snapshot about every 10 ms; the shadow is stable from its copy to the next request
    reg  [31:0] st_fills = 32'd0, st_writes = 32'd0, st_stall = 32'd0;
    reg  [7:0]  st_qhw = 8'd0;
    reg  [19:0] sn_cnt = 20'd0;
    reg         sn_req = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] snr_s = 3'b000, sna_s = 3'b000;
    reg         sn_ack = 1'b0;
    always @(posedge fclk) begin
        snr_s <= {snr_s[1:0], sn_req};
        if (snr_s[2] != snr_s[1]) begin
            sh_fills <= f_fills; sh_writes <= f_writes; sh_stall <= f_stall; sh_qhw <= f_qhw;
            sn_ack <= snr_s[1];
        end
    end
    always @(posedge cpu_clk) begin
        sn_cnt <= sn_cnt + 20'd1;
        sna_s <= {sna_s[1:0], sn_ack};
        if (sn_cnt == 20'd0 && sn_req == sna_s[1]) sn_req <= ~sn_req;
        if (sna_s[2] != sna_s[1]) begin
            st_fills <= sh_fills; st_writes <= sh_writes; st_stall <= sh_stall; st_qhw <= sh_qhw;
        end
    end

    // ------------------------------------------------------------------ the register bus (cpu_clk)
    //   0F0-0F3 TAPE_SIZE RW  bytes of the .CAS in the cassette area (27 bits; byte 3 b2:0), the value of `ioctl_addr` of the index-5 download
    //   0F4     TAPE_CTL  W   b0: start the download event (a toggle), b1: clear the sticky error (a toggle); reads b1:0 = 0
    //   0F5     TAPE_STAT R   b0 sticky error (an access outside the cassette area), b1 an event not yet through the machine
    //   188-18B FILLS, 18C-18F WRITES, 190-193 STALL (the cache's stall clocks), 194 QHW (high water of the command FIFO): R, little endian. A read of byte 0
    //           copies the whole 32-bit value, bytes 1-3 read that copy: a four-byte read is consistent. The values are those of a snapshot
    //           taken about every 10 ms. Reads 0 everywhere else of 188-1BF.
    reg  [26:0] t_size = 27'd0;
    reg         t_go = 1'b0, t_clr = 1'b0;
    reg  [31:0] sd_fills = 32'd0, sd_writes = 32'd0, sd_stall = 32'd0;
    assign tape_size    = t_size;
    assign tape_go_tgl  = t_go;
    assign tape_clr_tgl = t_clr;
    always @(posedge cpu_clk) begin
        if (mm_we) begin
            case (fw_addr[8:0])
            9'h0F0: t_size[7:0]   <= fw_wdata;
            9'h0F1: t_size[15:8]  <= fw_wdata;
            9'h0F2: t_size[23:16] <= fw_wdata;
            9'h0F3: t_size[26:24] <= fw_wdata[2:0];
            9'h0F4: begin
                if (fw_wdata[0]) t_go  <= ~t_go;
                if (fw_wdata[1]) t_clr <= ~t_clr;
            end
            default: ;
            endcase
        end
        if (mm_re) begin
            mm_rdata <= 8'd0;
            case (fw_addr[8:0])
            9'h0F0: mm_rdata <= t_size[7:0];
            9'h0F1: mm_rdata <= t_size[15:8];
            9'h0F2: mm_rdata <= t_size[23:16];
            9'h0F3: mm_rdata <= {5'd0, t_size[26:24]};
            9'h0F5: mm_rdata <= {6'd0, tape_stat[1:0]};
            9'h188: begin sd_fills  <= st_fills;  mm_rdata <= st_fills[7:0]; end
            9'h189: mm_rdata <= sd_fills[15:8];
            9'h18A: mm_rdata <= sd_fills[23:16];
            9'h18B: mm_rdata <= sd_fills[31:24];
            9'h18C: begin sd_writes <= st_writes; mm_rdata <= st_writes[7:0]; end
            9'h18D: mm_rdata <= sd_writes[15:8];
            9'h18E: mm_rdata <= sd_writes[23:16];
            9'h18F: mm_rdata <= sd_writes[31:24];
            9'h190: begin sd_stall  <= st_stall;  mm_rdata <= st_stall[7:0]; end
            9'h191: mm_rdata <= sd_stall[15:8];
            9'h192: mm_rdata <= sd_stall[23:16];
            9'h193: mm_rdata <= sd_stall[31:24];
            9'h194: mm_rdata <= st_qhw;
            default: ;
            endcase
        end
    end
endmodule
