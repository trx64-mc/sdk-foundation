// SPDX-License-Identifier: GPL-3.0-only
// Replaces vendor rtl/msx/devices/tc8566af.sv (stays vendored unchanged, not compiled: with peripheral/FDC/TC8566AF/, the modem library and the TC half of peripheral/FDD/)
// msx_tcface: the TC8566AF face of MSX2 / MSX2+ (WP-R4b, docs/specs/msx-architecture.md 6.5.3 R4, 9.1 row 9). It replaces the vendored chain dev_TC8566AF + tc8566af + the TC half of
// fdd (vendor/msx_mister/rtl/msx/devices/tc8566af.sv, peripheral/FDC/TC8566AF/, peripheral/FDD/) with a controller that works on sectors instead of flux: the same registers, the same
// command and result phases, the same status bits, but the drive is a model (head, motor, index, rotation) and the data comes from, and goes to, the sector window of the sector buffer
// (msx_secbuf, WP-R4a) instead of a modulator, a demodulator and a CRC.
//
// Derived from (the behaviour of the code, read, not its text): tc8566af.sv (Molekula, GPL-3.0-only; SystemVerilog port of PC88_MiSTer FDCs.vhd with the fixes of Yoshiaki Okuyama), its
// headseek.sv / seekcont.sv, msx/devices/tc8566af.sv (Molekula, GPL-3.0-or-later) and peripheral/FDD/{fdd,track,motor,transmit,receive,track_buffer}.sv (Molekula, GPL-3.0-or-later).
// MultiCore cores/cpc/rtl/u765/u765.sv (GPL-2.0-or-later, Gyorgy Szombathelyi) was weighed first and not taken: it reads EDSK track-info structures through two sd_lba streams and
// scans sector lists in an image file, none of which a plain .DSK has; its command set and status bits are the uPD765's, which the vendored TC code already carries with the fixes this
// face must reproduce.
//
// What the drive model reproduces (fdd.sv, transmit.sv): two drives, 80 tracks (head stop 85), 720/640/360/320 KB geometries, 300 rpm = 6250 MFM bytes of 32 us, index pulse 4 ms,
// IBM MFM layout with 512-byte sectors numbered 1..spt in order, N = 2, C = track, H = side; spin-up 3 ms; TRACK0 and WPROT only while the motor runs; READY = disk in (and side 1 only on
// a double sided drive); head settle 15 ms after a step; the drive is the one control 0 selects, the unit field of a command only chooses the controller's own unit state.
// Recorded differences to the vendored chain (the rule of 6.5.3, N4 / N5):
//   - FM (MF = 0): an FM command finds no ID, it ends after two index holes with IC = 01 and MA (the vendored chain regenerates the track in FM when asked); FORMAT with MF = 0 likewise.
//   - units 2 and 3: SEEK and RECALIBRATE end in a seek error (IC = 01, SE = 1, EC = 1, PCN 0); reads and writes use the drive control 0 selects, as upstream.
//   - (READ A TRACK with N other than 2 is no longer a difference: the data phase reads the byte stream of the track by position, as the vendored chain's demodulator delivers it - marks,
//     ID, CRC, gaps, the next sector's data - and the CRC check runs over those bytes; see the stream section.)
//   - timing is first-cut where a poll loop cannot see it: the track of the drive is not loaded from the image as a whole (no load delay after a step or a side change beyond the 15 ms
//     settle), a sector is fetched when its ID has passed (a late fetch stops the rotation counters at the data field until the page is there, instead of costing a turn), the gap after
//     a write is GPL/4 bytes, a format's body is counted.
//   - INT, DRQ and DACK are not connected in the machine (dev_TC8566AF leaves them open); they are not modelled.
// What a Z80 sees (MSR, data register, result bytes, ST0..ST3, byte pacing at 32 us with overrun / underrun, the 93 us before a read result, head load and unload times, step rate,
// the 800 ms not ready time out, the seek queue and Sense Interrupt) is the vendored chain's; sim/fdc/tc/ holds the bench that holds it to that.
//
// Sector port (msx_secbuf, WP-R4a: levels on msx_clk, four phases): f_req held with f_op (0 RD, 1 WR, 2 CM), f_drv and f_lba = (cyl * sides + side) * spt + sec - 1 until f_ack, dropped,
// the next operation only after f_ack has fallen. RD: the sector is in the page, read through f_ra -> f_rq (one clock). WR: a page for a sector this face overwrites whole (f_we, f_wa, f_wd),
// CM: it is that sector (dirty, queued). Time base and media come from the same block: t_ms (1 kHz), t_byte (32 us), t_rot0 (start of a rotation), t_idxw (index window, 4 ms); d_present,
// d_ds, d_spt8, d_ro, d_gen (toggles at every mount event: the disk change latch).
module msx_tcface #(parameter int sysCLK = 21477270)
(
   cpu_bus_if.device_mp    cpu_bus,
   input  MSX::block_info_t block_info,       // ROM size of the block: bank mask (turbo R disk ROM banks)
   input             [1:0] model,             // ioRegs: 0 both, 1 7FF2 (turbo R), 2 7FF8 (MSX2)
   input                   twoside,           // double sided drives (ST3 TS, READY of side 1)
   input                   cs,
   output logic      [7:0] data,
   output logic            data_oe_rq,
   // time base and media of the two drives (msx_secbuf)
   input                   t_ms,
   input                   t_byte,
   input                   t_rot0,
   input                   t_idxw,
   input             [1:0] d_present,
   input             [1:0] d_ds,
   input             [1:0] d_spt8,
   input             [1:0] d_ro,
   input             [1:0] d_gen,
   // sector port (msx_secbuf)
   output logic            f_req,
   output logic      [1:0] f_op,
   output logic            f_drv,
   output logic     [11:0] f_lba,
   input                   f_ack,
   output logic      [8:0] f_ra,
   input             [7:0] f_rq,
   output logic            f_we,
   output logic      [8:0] f_wa,
   output logic      [7:0] f_wd,
   // to the shell
   output logic            busy,              // a command or a seek runs (the SRAM save waits for its end)
   output logic            motor_led
);

   wire clk = cpu_bus.clk;
   wire rst = cpu_bus.reset;

   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   // The device: registers in the 3FF0-3FFF window of every page of the block, as dev_TC8566AF
   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   wire        dev_cs  = cs && cpu_bus.mreq && cpu_bus.addr[13:4] == 10'h3FF;
   wire        r7ff2   = model != 2'd2;
   wire        r7ff8   = model != 2'd1;
   wire  [3:0] a       = cpu_bus.addr[3:0];
   wire        fdc_reg = (r7ff2 && (a == 4'h4 || a == 4'h5)) || (r7ff8 && (a == 4'hA || a == 4'hB));
   wire        wr_req  = dev_cs && cpu_bus.wr && cpu_bus.req;

   logic [7:0] ctl0, bank;
   logic       tc;
   wire  [7:0] bank_mask = 8'(block_info.rom_size[22:14] - 1'b1);
   always_ff @(posedge clk) begin
      if (rst) begin
         ctl0 <= 8'h00;
         tc   <= 1'b0;
         bank <= 8'h00;
      end else begin
         if (wr_req && ((r7ff2 && a == 4'h2) || (r7ff8 && a == 4'h8))) ctl0 <= cpu_bus.data;
         if (wr_req && ((r7ff2 && a == 4'h3) || (r7ff8 && a == 4'h9))) tc   <= cpu_bus.data[0];
         if (wr_req && cpu_bus.addr == 16'h7FF0)                       bank <= cpu_bus.data & bank_mask;
      end
   end

   // disk change of both drives: power on = changed, an image mounted sets it, a read of 7FF1 (turbo R) clears it (fdd.sv, dev_TC8566AF)
   logic [1:0] dskchg = 2'b11;
   wire        rd_7ff1   = dev_cs && cpu_bus.rd && r7ff2 && a == 4'h1;
   logic       rd_7ff1_q = 1'b0;
   logic [1:0] gen_q = 2'b00;
   wire  [1:0] m_changed = d_gen ^ gen_q;                    // a mount event of a drive (secbuf: d_gen toggles at each)
   always_ff @(posedge clk) begin
      gen_q <= d_gen;
      rd_7ff1_q <= rd_7ff1;
   end
   wire        dskchg_ack = rd_7ff1_q && !rd_7ff1;
   always_ff @(posedge clk)
      for (int d = 0; d < 2; d++)
         if (m_changed[d])    dskchg[d] <= 1'b1;
         else if (dskchg_ack) dskchg[d] <= 1'b0;

   logic [7:0] fdc_dout;
   always_comb begin
      data       = 8'hFF;
      data_oe_rq = 1'b0;
      if (dev_cs && cpu_bus.rd) begin
         data_oe_rq = 1'b1;
         if (fdc_reg)                  data = fdc_dout;
         else if (r7ff2 && a == 4'h1)  data = {2'b00, ~dskchg, 4'b0011};
         else if (a == 4'h0)           data = bank;
         else if (a == 4'hC)           data = 8'hFC;
         else if (a == 4'hD)           data = 8'hFC;
         else if (a == 4'hF)           data = 8'h3F;
      end
   end

   // bus strobes of the data register (the controller sees the end of a write / read cycle as the event)
   wire        iowr_dat = dev_cs && cpu_bus.wr && fdc_reg && a[0];
   wire        iord_dat = dev_cs && cpu_bus.rd && fdc_reg && a[0];
   logic       iowr_q, iord_q;
   logic [7:0] wrdat;
   logic       wr_ev, rd_ev;                       // 1 clock after the end of a write / read of the data register
   always_ff @(posedge clk) begin
      iowr_q <= iowr_dat;
      iord_q <= iord_dat;
      wr_ev  <= !iowr_dat && iowr_q;
      rd_ev  <= !iord_dat && iord_q;
      if (iowr_dat) wrdat <= cpu_bus.data;
   end

   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   // Time bases: 1 ms and the 32 us byte are msx_secbuf's (t_ms, t_byte, shared with the WD face); the 0.5 ms of the step rate and the head timers has none there and is counted here
   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   localparam int HMS = sysCLK / 2000;
   logic [$clog2(HMS)-1:0] hms_cnt = '0;
   always_ff @(posedge clk) hms_cnt <= (rst || hms_cnt == ($clog2(HMS))'(HMS - 1)) ? '0 : hms_cnt + 1'b1;
   wire hmssft = hms_cnt == '0;
   wire msclk  = t_ms;
   logic bt;                                       // a byte time of the rotating disk (t_byte, held while the face waits for its page: see the stream section)
   logic pos_hold;

   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   // The drive: selection, motor, rotation, head position
   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   wire       sel      = ctl0[0];                                  // USEL: control 0 bit 0
   wire       mot_on   = !ctl0[1] && (sel ? ctl0[5] : ctl0[4]);    // MOTORn of dev_TC8566AF
   logic [1:0] spin [2];                                           // ms of spin-up, 3 = runs
   always_ff @(posedge clk) begin
      for (int d = 0; d < 2; d++) begin
         if (rst)                                   spin[d] <= 2'd0;
         else if (sel == 1'(d) && mot_on) begin
            if (msclk && spin[d] != 2'd3)           spin[d] <= spin[d] + 2'd1;
         end else                                   spin[d] <= 2'd0;
      end
   end
   wire spin_sel = spin[sel] == 2'd3;
   assign motor_led = mot_on;

   // media of the selected drive
   wire        pres_sel = d_present[sel];
   wire        ro_sel   = d_ro[sel];
   wire        ds_sel   = d_ds[sel];
   wire  [4:0] spt_sel  = d_spt8[sel] ? 5'd8 : 5'd9;

   // head position of both drives (7 bits, stop at 85), side of the last command
   logic [6:0] trk [2];
   wire  [6:0] trk_sel = trk[sel];
   logic       HD;
   wire disk_in   = pres_sel && (twoside || !HD);                   // READY (and side 1 only on a double sided drive)
   wire rotate    = disk_in && spin_sel;
   wire recorded  = disk_in && trk_sel < 7'd80 && (ds_sel || !HD);   // formatted track under the head
   wire sig_ok    = spin_sel;                                        // TRACK0 and WPROT need the motor (need_motor, TC style 0)
   wire wprot     = sig_ok && (!pres_sel || ro_sel);                 // WPRT low
   wire t0_high   = !(sig_ok && trk_sel == 7'd0);                    // TRACK0n

   // head settle: 15 ms after a step of the selected drive before its track is read (fdd.sv)
   logic [6:0] trk_q;
   logic       sel_q;
   logic [4:0] settle;
   always_ff @(posedge clk) begin
      trk_q <= trk_sel;
      sel_q <= sel;
      if (rst)                                      settle <= 5'd0;
      else if (trk_sel != trk_q && sel == sel_q)    settle <= 5'd15;
      else if (msclk && settle != 5'd0)             settle <= settle - 5'd1;
   end
   wire trk_rec = recorded && settle == 5'd0;

   // rotation: the sector block under the head (transmit.sv layout: 146 bytes of gap and IAM, then per sector 658 bytes), counted in byte times from the start of a rotation (t_rot0);
   // the index is t_idxw (a disk that turns).
   logic  [1:0] ph;                                // 0 head gap, 1 sectors, 2 tail gap
   logic  [7:0] hcnt;
   logic  [3:0] blk;
   logic  [9:0] off;
   always_ff @(posedge clk) begin
      if (t_rot0) begin
         ph <= 2'd0; hcnt <= '0; blk <= '0; off <= '0;
      end else if (bt) begin
         case (ph)
            2'd0: if (hcnt == 8'd145) begin ph <= 2'd1; hcnt <= '0; off <= '0; blk <= '0; end else hcnt <= hcnt + 8'd1;
            2'd1: if (off == 10'd657) begin
                     off <= '0;
                     if ({1'b0, blk} + 5'd1 >= spt_sel) ph <= 2'd2; else blk <= blk + 4'd1;
                  end else off <= off + 10'd1;
            default: ;
         endcase
      end
   end
   wire idx_lvl = rotate && t_idxw;
   logic idx_q;
   always_ff @(posedge clk) idx_q <= idx_lvl;
   wire idx_ev = idx_lvl && !idx_q;

   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   // Controller
   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   localparam logic [4:0] cmd_READDATA        = 5'b00110;
   localparam logic [4:0] cmd_READDELETEDDATA = 5'b01100;
   localparam logic [4:0] cmd_WRITEDATA       = 5'b00101;
   localparam logic [4:0] cmd_WRITEDELETEDDATA= 5'b01001;
   localparam logic [4:0] cmd_READATRACK      = 5'b00010;
   localparam logic [4:0] cmd_READID          = 5'b01010;
   localparam logic [4:0] cmd_FORMATATRACK    = 5'b01101;
   localparam logic [4:0] cmd_SCANEQUAL       = 5'b10001;
   localparam logic [4:0] cmd_SCANLOWEQUAL    = 5'b11001;
   localparam logic [4:0] cmd_SCANHIGHEQUAL   = 5'b11101;
   localparam logic [4:0] cmd_RECALIBRATE     = 5'b00111;
   localparam logic [4:0] cmd_SENSEINTSTATUS  = 5'b01000;
   localparam logic [4:0] cmd_SPECIFY         = 5'b00011;
   localparam logic [4:0] cmd_SENSEDRIVESTATUS= 5'b00100;
   localparam logic [4:0] cmd_SEEK            = 5'b01111;

   typedef enum logic [4:0] {
      X_IDLE,
      X_RDYCHK,         // SEEK / RECALIBRATE: ready check
      X_WSEEK,          // wait for the seek unit and the head load
      X_WINDEX,         // READ A TRACK, FORMAT: wait for the index
      X_SEARCH,         // wait for the next ID that passes under the head
      X_RWAIT,          // read-like command: ID found, wait for the data field and the sector
      X_RDATA,          // read stream: waiting for the next byte time
      X_RDATAW,         // read stream: byte delivered, waiting for the CPU
      X_RCRC0, X_RCRC1, // the two CRC bytes
      X_RPOST,          // end of a sector of a read / scan
      X_SDATAW,         // scan: byte delivered, waiting for the CPU's byte to compare
      X_WWAIT,          // write: ID found, wait for the data field
      X_WDATA,          // write stream: byte requested
      X_WDATAW,         // write stream: waiting for the next byte time
      X_WCRC0, X_WCRC1, X_WGAP,
      X_WPOST,          // end of a sector of a write
      X_FPRE,           // format: gap, IAM
      X_FREQ,           // format: ID byte requested
      X_FREQW,          // format: waiting for the next byte time
      X_FBODY,          // format: the rest of the sector
      X_FEND            // format: waiting for the index (or the abort of an overrun)
   } xs_t;
   xs_t xs;

   // command phase
   logic [4:0] command, ecommand;
   logic [4:0] datnum;
   logic       MT, MF, SK, ND, EXEC;
   logic [1:0] US, SISUS;
   logic [7:0] C, H, R, N, EOT, GPL, DTL, SC, D;
   logic [3:0] SRT, HUT;
   logic [6:0] HLT;
   logic       RD_CMD, sDIOc, sDIOd, sRQM;
   logic [7:0] RDDAT_CMD, RDDAT_DAT, sisPCNl;
   // status
   logic [1:0] sIC, sUS;
   logic       sSE, sEC, sNR, sHD, sEN, sDE, sOR, sND, sNW, sMA, sCM, sDD, sWC, sSH, sMD;
   logic       end_exec;
   // pulses to the C / H / R / N / HD registers (applied in the following clock, as the vendored chain)
   logic       p_setC, p_incC, p_resH, p_setH, p_setR, p_incR, p_resR, p_setN, p_setHD, p_resHD;
   logic [7:0] rxC, rxH, rxR, rxN;
   logic       DETSECT;
   logic       nturns;                             // 0: first index not seen, 1: one turn done
   logic [14:0] bcnt;                              // bytes of the sector still to go (128 << N, at most 16384)
   logic [8:0] sptr;                               // window write pointer (write and format: the bytes go into the page by sptr; reads are addressed by the rotation)
   logic       ld_done;                            // the page holds the sector wlba of drive wdrv (RD acknowledged)
   logic       wdrv;
   logic [11:0] wlba;
   logic       wr_ok;                              // a WR was acknowledged: the page is ours to fill
   logic [15:0] tcrc, ccrc;                        // tcrc: the CRC the track carries at the byte under the head; ccrc: the vendored controller's CRC over what it has read
   logic       skipsect, scancomp;
   logic [7:0] COMPDAT;
   logic       armed;                              // an ID search is running
   logic       seen_blk, blk_rec;                  // the block under the head is recorded / its ID mark has been seen from the start
   logic [14:0] fcnt_l;
   logic [1:0] fq;
   logic [7:0] cntR, fR, fN;
   logic [9:0] gcnt;
   logic [3:0] sDxB;
   logic       DxBclr, SISclr, SISclrd;
   logic [1:0] sCBq;

   // TC: a pulse of the CPU, the line itself as the chip's pin
   logic sTC, TCen, TCclr;
   always_ff @(posedge clk) begin
      if (rst) begin sTC <= 1'b0; TCen <= 1'b0; end
      else begin
         if (tc)         sTC <= 1'b1;
         else if (TCen)  sTC <= 1'b0;
         if (TCclr)      TCen <= 1'b0;
         else if (sTC)   TCen <= 1'b1;
      end
   end

   // head load and unload (tc8566af.sv): HLT x 4 ms before a read or write, HUT x 32 ms after it
   logic        hdld, hlrun;
   logic [10:0] hlcnt, hucnt;
   always_ff @(posedge clk) begin
      if (rst) begin
         hdld <= 1'b0; hlrun <= 1'b0; hlcnt <= '0; hucnt <= '0;
      end else begin
         if (xs == X_WSEEK && !hdld) begin
            if (!hlrun) begin
               hlrun <= 1'b1;
               hlcnt <= HLT == 7'd0 ? 11'd1024 : {1'b0, HLT, 3'b000};
            end else if (hmssft) begin
               if (hlcnt <= 11'd1) begin
                  hdld  <= 1'b1;
                  hlrun <= 1'b0;
               end else hlcnt <= hlcnt - 11'd1;
            end
         end else hlrun <= 1'b0;
         if (hdld && (xs == X_IDLE || ecommand == cmd_SEEK || ecommand == cmd_RECALIBRATE)) begin
            if (hmssft) begin
               if ((HUT == 4'd0 && hucnt >= 11'd1023) || (HUT != 4'd0 && hucnt >= {1'b0, HUT, 6'd0} - 11'd1)) begin
                  hdld  <= 1'b0;
                  hucnt <= '0;
               end else hucnt <= hucnt + 11'd1;
            end
         end else hucnt <= '0;
      end
   end

   // not ready time out: 800 ms (nrdet.sv)
   logic        nr_run, notrdy, nrdstart;
   logic [10:0] nr_cnt;
   always_ff @(posedge clk) begin
      notrdy <= 1'b0;
      if (rst) begin nr_run <= 1'b0; nr_cnt <= '0; end
      else if (nrdstart) begin nr_run <= 1'b1; nr_cnt <= 11'd1599; end
      else if (nr_run) begin
         if (disk_in) begin nr_run <= 1'b0; nr_cnt <= '0; end
         else if (hmssft) begin
            if (nr_cnt != 11'd0) nr_cnt <= nr_cnt - 11'd1;
            else begin notrdy <= 1'b1; nr_run <= 1'b0; end
         end
      end
   end

   // result phase of a read 93 us after its end (PC-8801FH): RQM stays low meanwhile
   localparam int RESDLY = (sysCLK / 1_000_000) * 93;
   logic [$clog2(RESDLY+1)-1:0] resdcnt;
   logic end_execd;
   wire  resdrd    = ecommand == cmd_READDATA || ecommand == cmd_READDELETEDDATA || ecommand == cmd_READID || ecommand == cmd_READATRACK;
   wire  resdstart = end_exec && resdrd;
   wire  end_execo = (end_exec && !resdrd) || end_execd;
   wire  resdhold  = resdstart || resdcnt != '0 || end_execd;
   always_ff @(posedge clk) begin
      end_execd <= 1'b0;
      if (rst)                       resdcnt <= '0;
      else if (resdstart)            resdcnt <= ($clog2(RESDLY+1))'(RESDLY);
      else if (resdcnt == ($clog2(RESDLY+1))'(1)) begin resdcnt <= '0; end_execd <= 1'b1; end
      else if (resdcnt != '0)        resdcnt <= resdcnt - 1'b1;
   end

   // the seek engine (headseek + seekcont): units 0 and 1 step the selected drive; units 2 and 3 end in a seek error (N5)
   typedef enum logic [2:0] {H_IDLE, H_INIWAIT, H_INIOUT, H_INIERR, H_CONTROL, H_WAITSET, H_NOP, H_ERRU} hs_t;
   hs_t        hs;
   logic [3:0] sk_inip, sk_skp;
   logic [7:0] sk_destb [4];
   logic       sk_run;
   logic [1:0] sk_unit;
   logic [7:0] sk_dest;
   logic [7:0] pcn [2];
   logic       movedir, curdir, mv_go;
   logic [2:0] mv;                                 // 0 idle, 1 STEP low, 2 STEP high, 3 and 4 wait
   logic [4:0] wset;
   logic       hs_busy;                            // the running unit's busy
   logic       seek_req_ini, seek_req_seek;        // pulses from the command side
   logic [1:0] push_drv;
   logic       push, push_err;
   logic [3:0] seek_busyv;
   wire        seekbusy  = (|sk_inip) || (|sk_skp) || sk_run;
   wire  [3:0] seek_pend = sk_inip | sk_skp;
   wire  [1:0] pick_u    = seek_pend[0] ? 2'd0 : seek_pend[1] ? 2'd1 : seek_pend[2] ? 2'd2 : 2'd3;
   wire        pick_ini  = sk_inip[pick_u];
   wire  [7:0] pick_dst  = sk_destb[pick_u];
   // step timing: one sft = (16 - SRT) x 0.5 ms; a step is four of them
   logic [4:0] sfc;
   logic       sft;
   always_ff @(posedge clk) begin
      sft <= 1'b0;
      if (rst) sfc <= '0;
      else if (hmssft) begin
         if (sfc == 5'd0) begin sft <= 1'b1; sfc <= {1'b0, ~SRT}; end
         else sfc <= sfc - 5'd1;
      end
   end
   wire intbusy = mv_go || mv != 3'd0;
   always_comb begin
      seek_busyv = '0;
      if (sk_run && !sk_unit[1]) seek_busyv[sk_unit] = hs_busy;
   end

   // Sense Interrupt: queue of completed seeks, result per drive
   logic [1:0] sqdrv [4];
   logic [3:0] sqerr, sqnr;
   logic [2:0] sqcnt;
   logic [7:0] sisst0 [4];
   logic [7:0] sispcn [4];
   logic [3:0] sisvld;
   wire        sisany = |sisvld;
   wire  [1:0] sisdrv = sisvld[0] ? 2'd0 : sisvld[1] ? 2'd1 : sisvld[2] ? 2'd2 : 2'd3;
   wire        sCB    = datnum != 5'd0;
   wire        dopop  = xs == X_IDLE && !sCB && sCBq == 2'b00 && sqcnt != 3'd0;
   logic [2:0] qn_pop, qn_next;
   logic [3:0] visv;
   always_comb begin
      qn_pop  = dopop ? sqcnt - 3'd1 : sqcnt;
      qn_next = push && qn_pop < 3'd4 ? qn_pop + 3'd1 : qn_pop;
      visv    = sisvld;
      if (SISclr && !SISclrd) visv[SISUS] = 1'b0;
      if (dopop) visv[sqdrv[0]] = 1'b1;
   end

   // drive signals for the status
   wire        nrdy = !disk_in;                                      // READYn of every unit (the drive is the selected one)
   wire  [7:0] pcn_us = US[0] ? pcn[1] : pcn[0];
   wire  [7:0] ST0 = {sIC, sSE, sEC, sNR, sHD, sUS};
   wire  [7:0] ST1 = {sEN, 1'b0, sDE, sOR, 1'b0, sND, sNW, sMA};
   wire  [7:0] ST2 = {1'b0, sCM, sDD, sWC, sSH, 1'b0, 1'b0, sMD};
   wire  [7:0] ST3 = {1'b0, wprot, disk_in, !t0_high, twoside, HD, US};
   wire        sDIO  = RD_CMD ? sDIOc : sDIOd;
   wire        sEXM  = (xs != X_IDLE || resdhold) && ND;
   wire  [7:0] MSR   = {sRQM && !resdhold, sDIO, sEXM, sCB, sDxB};
   assign fdc_dout   = !a[0] ? MSR : (RD_CMD ? RDDAT_CMD : RDDAT_DAT);
   assign busy       = hs_busy || datnum != 5'd0;
   assign f_wa       = sptr;

   // the sector of the image under the head
   wire [7:0]  lba_x   = ds_sel ? {trk_sel, HD} : {1'b0, trk_sel};
   wire [11:0] lba_trk = {1'b0, lba_x, 3'b000} + (spt_sel[0] ? {4'd0, lba_x} : 12'd0);    // spt is 8 or 9
   wire [11:0] lba_cur = lba_trk + {8'd0, blk};
   wire        lastsect = R == EOT && (!MT || HD);

   // the ID that passes under the head: C = track, H = side, R = slot + 1, N = 2
   wire [7:0]  idC = {1'b0, trk_sel};
   wire [7:0]  idH = {7'b0, HD};
   wire [7:0]  idR = {4'b0, blk} + 8'd1;
   wire        id_eq = idC == C && idH == H && idR == R && N == 8'd2;
   wire        id_ev = bt && ph == 2'd1 && off == 10'd22 && seen_blk && armed && MF;

   // length of a sector: 128 << N, at most 16384; N = 0 with DTL below 128: DTL
   function automatic logic [14:0] seclen(input logic [7:0] n, input logic [7:0] dtl);
      if (n == 8'd0 && dtl < 8'h80) return {7'd0, dtl};
      case (n)
         8'd0: return 15'd128;
         8'd1: return 15'd256;
         8'd2: return 15'd512;
         8'd3: return 15'd1024;
         8'd4: return 15'd2048;
         8'd5: return 15'd4096;
         8'd6: return 15'd8192;
         default: return 15'd16384;
      endcase
   endfunction
   wire [14:0] rat_len = seclen(N, DTL);

   // the failures that end a command in the middle of its states (priority as the vendored chain)
   wire is_wr_cmd   = ecommand == cmd_WRITEDATA || ecommand == cmd_WRITEDELETEDDATA;
   wire is_rd_cmd   = ecommand == cmd_READDATA || ecommand == cmd_READDELETEDDATA || ecommand == cmd_READATRACK;
   wire is_scan_cmd = ecommand == cmd_SCANEQUAL || ecommand == cmd_SCANLOWEQUAL || ecommand == cmd_SCANHIGHEQUAL;
   wire is_fmt_cmd  = ecommand == cmd_FORMATATRACK && MF;            // an FM format ends like a search (the FM rule)
   wire rd_data_st  = xs == X_RDATA || xs == X_RDATAW || xs == X_RCRC0 || xs == X_RCRC1 || xs == X_RPOST;
   wire busy_cmd    = xs != X_IDLE && xs != X_RDYCHK;
   wire turn_ev     = busy_cmd && idx_ev && !(xs == X_WSEEK && !hdld) && !is_fmt_cmd && !(is_rd_cmd && rd_data_st);
   wire f_wp        = (is_wr_cmd || ecommand == cmd_FORMATATRACK) && busy_cmd && wprot;
   wire f_turn      = turn_ev && nturns && !(ecommand == cmd_READID && MT && !HD);
   wire f_turn_hd   = turn_ev && nturns && ecommand == cmd_READID && MT && !HD;
   wire f_fmt_end   = is_fmt_cmd && busy_cmd && idx_ev && xs != X_WSEEK && (sOR || xs != X_WINDEX);
   wire f_nrdy      = busy_cmd && notrdy;
   // the data CRC of a read: the controller's CRC over the A1 A1 A1 mark, the data mark, the bytes it has read and the two after them is zero (tc8566af.sv es_CRCdc: crczero)
   wire crc_ok      = ccrc == 16'h0000;

   // finishing a command: ST0 fields, the pulse for the result phase
`define TCF_FIN(IC) begin sHD <= HD; sUS <= US; sIC <= IC; sNR <= nrdy; sEC <= 1'b0; sSE <= 1'b0; end_exec <= 1'b1; xs <= X_IDLE; armed <= 1'b0; end

   // sector port: one operation at a time, four phases (the sequencer sits at the end of the controller block)
   typedef enum logic [1:0] {FS_IDLE, FS_REQ, FS_FALL} fs_t;
   fs_t         fs;
   logic        rq_pend;
   logic  [1:0] rq_op;
   logic [11:0] rq_lba;
   logic        st_done;                           // the CM of a write / format sector is acknowledged
   logic        fw_fill, fw_store, fw_do, fw_wait;  // format: WR of the sector, image fill of the page with D, then the CM
   logic  [7:0] fw_byte;

   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   // The byte stream of the track under the head. A read of a sector does not end at its 512 bytes: the vendored controller counts 128 << N bytes of what the demodulator delivers and then
   // two for the CRC, whatever they are. The bytes are those of transmit.sv, one per byte time, at the position of the rotation counters: the head gap (80 x 4E, 12 x 00, C2 C2 C2 FC, 50 x 4E),
   // per sector 12 x 00, A1 A1 A1 FE, C H R N, CRC (2), 22 x 4E, 12 x 00, A1 A1 A1 FB, 512 data bytes, CRC (2), 84 x 4E, then 4E to the index. The demodulator hands over a mark (A1, C2) as a byte
   // of its own, so every byte time is one byte. A byte of the data field comes from the page (f_ra by position), the CRC bytes from tcrc, which follows the bytes at their positions.
   // The page holds one sector: while a read command streams and the next byte is a data byte of a sector the page does not hold, the rotation counters stand and the sector is fetched.
   // ------------------------------------------------------------------------------------------------------------------------------------------------------------
   localparam logic [15:0] K_DAM = FDC_PKG::crc16(FDC_PKG::CRC_A1x3, 8'hFB);   // after A1 A1 A1 FB
   wire        rec_cur  = trk_rec && rotate;                                    // the track under the head is recorded
   wire        rec_blk  = off == 10'd0 ? rec_cur : blk_rec;
   wire        in_data  = ph == 2'd1 && off >= 10'd60 && off <= 10'd571;
   wire  [9:0] doff     = off - 10'd60;
   assign f_ra = doff[8:0];
   logic [7:0] sb_b;
   always_comb begin
      sb_b = 8'h4E;
      case (ph)
         2'd0: begin
            if (hcnt >= 8'd80 && hcnt < 8'd92)       sb_b = 8'h00;
            else if (rec_cur && hcnt >= 8'd92 && hcnt < 8'd95) sb_b = 8'hC2;
            else if (rec_cur && hcnt == 8'd95)       sb_b = 8'hFC;
         end
         2'd1: if (rec_blk) begin
            if (off < 10'd12)                        sb_b = 8'h00;
            else if (off < 10'd15)                   sb_b = 8'hA1;
            else if (off == 10'd15)                  sb_b = 8'hFE;
            else if (off == 10'd16)                  sb_b = idC;
            else if (off == 10'd17)                  sb_b = idH;
            else if (off == 10'd18)                  sb_b = idR;
            else if (off == 10'd19)                  sb_b = 8'd2;
            else if (off == 10'd20)                  sb_b = tcrc[15:8];
            else if (off == 10'd21)                  sb_b = tcrc[7:0];
            else if (off >= 10'd44 && off < 10'd56)  sb_b = 8'h00;
            else if (off >= 10'd56 && off < 10'd59)  sb_b = 8'hA1;
            else if (off == 10'd59)                  sb_b = 8'hFB;
            else if (off < 10'd572 && off >= 10'd60) sb_b = f_rq;
            else if (off == 10'd572)                 sb_b = tcrc[15:8];
            else if (off == 10'd573)                 sb_b = tcrc[7:0];
         end
         default: ;
      endcase
   end
   // tcrc after the byte at the position: the ID field and the data field start their CRC at their first A1 (transmit.sv: b_crc_init at cnt 0 of IDAM_M / DAM_M)
   logic [15:0] tcrc_n;
   always_comb begin
      tcrc_n = tcrc;
      if (ph == 2'd1 && rec_blk) begin
         if (off == 10'd12 || off == 10'd56)                                   tcrc_n = FDC_PKG::crc16(FDC_PKG::CRC_INIT, sb_b);
         else if ((off >= 10'd13 && off <= 10'd19) || (off >= 10'd57 && off <= 10'd571)) tcrc_n = FDC_PKG::crc16(tcrc, sb_b);
      end
   end
   // the byte time that delivers a byte of the stream: the controller's CRC and tcrc follow it
`define TCF_TK begin ccrc <= FDC_PKG::crc16(ccrc, sb_b); tcrc <= tcrc_n; end

   // the page is the sector under the head, the next one, or none of them
   wire        rd_stream = xs == X_RWAIT || xs == X_RDATA || xs == X_RDATAW || xs == X_SDATAW || xs == X_RCRC0 || xs == X_RCRC1;
   wire        win_ok    = ld_done && wdrv == sel && wlba == lba_cur;
   wire  [3:0] ub        = (ph == 2'd1 && {1'b0, blk} + 5'd1 < spt_sel) ? blk + 4'd1 : 4'd0;           // the sector whose data comes next, once the data field of this one is past
   wire [11:0] ulba      = lba_trk + {8'd0, ub};
   wire        pf        = ((xs == X_RDATA) || (xs == X_RDATAW && bcnt > 15'd1)) && !(ph == 2'd1 && off <= 10'd571);
   wire        dmd       = xs == X_RWAIT || (rd_stream && in_data);
   wire        rd_need   = rec_cur && (dmd || pf);
   wire [11:0] rd_tgt    = dmd ? lba_cur : ulba;
   wire        rd_hold   = rd_stream && rec_cur && in_data && !win_ok;
   wire        wr_hold   = xs == X_WWAIT && ph == 2'd1 && off == 10'd60 && !wr_ok;
   assign pos_hold = rd_hold || wr_hold;
   assign bt       = t_byte && !pos_hold;

   always_ff @(posedge clk) begin
      // pulses
      end_exec <= 1'b0;
      EXEC     <= 1'b0;
      DxBclr   <= 1'b0;
      SISclr   <= 1'b0;
      TCclr    <= 1'b0;
      nrdstart <= 1'b0;
      p_setC <= 1'b0; p_incC <= 1'b0; p_resH <= 1'b0; p_setH <= 1'b0; p_setR <= 1'b0; p_incR <= 1'b0; p_resR <= 1'b0; p_setN <= 1'b0; p_setHD <= 1'b0; p_resHD <= 1'b0;
      seek_req_ini <= 1'b0; seek_req_seek <= 1'b0;
      push <= 1'b0; push_err <= 1'b0; push_drv <= 2'd0;
      f_we <= 1'b0;

      if (rst) begin
         command <= '0; ecommand <= '0; datnum <= '0;
         MT <= 1'b0; MF <= 1'b0; SK <= 1'b0; ND <= 1'b0; HD <= 1'b0;
         US <= '0; SISUS <= '0;
         C <= '0; H <= '0; R <= '0; N <= '0; EOT <= '0; GPL <= '0; DTL <= '0; SC <= '0; D <= '0;
         SRT <= '0; HUT <= '0; HLT <= '0;
         RD_CMD <= 1'b1; sDIOc <= 1'b0; sDIOd <= 1'b0; sRQM <= 1'b1;
         RDDAT_CMD <= '0; RDDAT_DAT <= '0; sisPCNl <= '0;
         sIC <= '0; sUS <= '0; sSE <= 1'b0; sEC <= 1'b0; sNR <= 1'b0; sHD <= 1'b0; sEN <= 1'b0; sDE <= 1'b0; sOR <= 1'b0; sND <= 1'b0; sNW <= 1'b0; sMA <= 1'b0;
         sCM <= 1'b0; sDD <= 1'b0; sWC <= 1'b0; sSH <= 1'b0; sMD <= 1'b0;
         xs <= X_IDLE; armed <= 1'b0; nturns <= 1'b0; DETSECT <= 1'b0;
         rxC <= '0; rxH <= '0; rxR <= '0; rxN <= '0;
         bcnt <= '0; sptr <= '0; ld_done <= 1'b0; wdrv <= 1'b0; wlba <= '0; wr_ok <= 1'b0; tcrc <= '0; ccrc <= '0; skipsect <= 1'b0; scancomp <= 1'b0; COMPDAT <= '0;
         seen_blk <= 1'b0; blk_rec <= 1'b0;
         fcnt_l <= '0; fq <= '0; cntR <= '0; fR <= '0; fN <= '0; gcnt <= '0;
         sDxB <= '0; SISclrd <= 1'b0; sCBq <= 2'b11;
         hs <= H_IDLE; sk_inip <= '0; sk_skp <= '0; sk_run <= 1'b0; sk_unit <= '0; sk_dest <= '0;
         for (int i = 0; i < 4; i++) begin sk_destb[i] <= '0; sqdrv[i] <= '0; sisst0[i] <= '0; sispcn[i] <= '0; end
         pcn[0] <= '0; pcn[1] <= '0;
         movedir <= 1'b1; curdir <= 1'b0; mv_go <= 1'b0; mv <= 3'd0; wset <= '0; hs_busy <= 1'b0;
         trk[0] <= '0; trk[1] <= '0;
         sqerr <= '0; sqnr <= '0; sqcnt <= '0; sisvld <= '0;
         rq_pend <= 1'b0; rq_op <= '0; rq_lba <= '0; fs <= FS_IDLE; st_done <= 1'b0;
         fw_fill <= 1'b0; fw_store <= 1'b0; fw_byte <= '0; fw_do <= 1'b0; fw_wait <= 1'b0;
         f_req <= 1'b0; f_op <= '0; f_drv <= 1'b0; f_lba <= '0; f_wd <= '0;
      end else begin
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // registers set by the pulses of the execution
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (p_setC)      C <= rxC;
         else if (p_incC) C <= C + 8'd1;
         if (p_setH)      H <= 8'h01;
         else if (p_resH) H <= 8'h00;
         if (p_setR)      R <= rxR;
         else if (p_incR) R <= R + 8'd1;
         else if (p_resR) R <= 8'h01;
         if (p_setN)      N <= rxN;
         if (p_setHD)     HD <= 1'b1;
         else if (p_resHD)HD <= 1'b0;
         sCBq <= {sCBq[0], sCB};

         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // command and result phase
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (datnum == 5'd0) begin
            RDDAT_CMD <= '0;
            RD_CMD    <= 1'b1;
            sDIOc     <= 1'b0;
            if (wr_ev) begin
               command <= wrdat[4:0];
               case (wrdat[4:0])
                  cmd_READDATA, cmd_READDELETEDDATA, cmd_SCANEQUAL, cmd_SCANLOWEQUAL, cmd_SCANHIGHEQUAL: begin
                     MT <= wrdat[7]; MF <= wrdat[6]; SK <= wrdat[5];
                  end
                  cmd_WRITEDATA, cmd_WRITEDELETEDDATA: begin
                     MT <= wrdat[7]; MF <= wrdat[6];
                  end
                  cmd_READATRACK: begin
                     MT <= 1'b0; MF <= wrdat[6]; SK <= 1'b0;
                  end
                  cmd_READID: MF <= wrdat[6];
                  cmd_FORMATATRACK: begin
                     MF <= wrdat[6]; R <= 8'h00;
                  end
                  default: ;
               endcase
               datnum <= 5'd1;
            end
         end else begin
            case (command)
               cmd_READDATA, cmd_READDELETEDDATA, cmd_WRITEDATA, cmd_WRITEDELETEDDATA, cmd_READATRACK, cmd_SCANEQUAL, cmd_SCANLOWEQUAL, cmd_SCANHIGHEQUAL: begin
                  case (datnum)
                     5'd1: if (wr_ev) begin US <= wrdat[1:0]; HD <= wrdat[2]; datnum <= datnum + 5'd1; end
                     5'd2: if (wr_ev) begin C <= wrdat;   datnum <= datnum + 5'd1; end
                     5'd3: if (wr_ev) begin H <= wrdat;   datnum <= datnum + 5'd1; end
                     5'd4: if (wr_ev) begin R <= wrdat;   datnum <= datnum + 5'd1; end
                     5'd5: if (wr_ev) begin N <= wrdat;   datnum <= datnum + 5'd1; end
                     5'd6: if (wr_ev) begin EOT <= wrdat; datnum <= datnum + 5'd1; end
                     5'd7: if (wr_ev) begin GPL <= wrdat; datnum <= datnum + 5'd1; end
                     5'd8: if (wr_ev) begin DTL <= wrdat; RD_CMD <= 1'b0; sDIOc <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd9: begin EXEC <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd10: if (end_execo) begin RD_CMD <= 1'b1; RDDAT_CMD <= ST0; datnum <= datnum + 5'd1; end
                     5'd11: if (rd_ev) begin RDDAT_CMD <= ST1; datnum <= datnum + 5'd1; end
                     5'd12: if (rd_ev) begin RDDAT_CMD <= ST2; datnum <= datnum + 5'd1; end
                     5'd13: if (rd_ev) begin RDDAT_CMD <= C;   datnum <= datnum + 5'd1; end
                     5'd14: if (rd_ev) begin RDDAT_CMD <= H;   datnum <= datnum + 5'd1; end
                     5'd15: if (rd_ev) begin RDDAT_CMD <= R;   datnum <= datnum + 5'd1; end
                     5'd16: if (rd_ev) begin RDDAT_CMD <= N;   datnum <= datnum + 5'd1; end
                     5'd17: if (rd_ev) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               cmd_READID: begin
                  case (datnum)
                     5'd1: if (wr_ev) begin US <= wrdat[1:0]; HD <= wrdat[2]; sDIOc <= 1'b1; RD_CMD <= 1'b0; datnum <= datnum + 5'd1; end
                     5'd2: begin EXEC <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd3: if (end_execo) begin RD_CMD <= 1'b1; RDDAT_CMD <= ST0; datnum <= datnum + 5'd1; end
                     5'd4: if (rd_ev) begin RDDAT_CMD <= ST1; datnum <= datnum + 5'd1; end
                     5'd5: if (rd_ev) begin RDDAT_CMD <= ST2; datnum <= datnum + 5'd1; end
                     5'd6: if (rd_ev) begin RDDAT_CMD <= C;   datnum <= datnum + 5'd1; end
                     5'd7: if (rd_ev) begin RDDAT_CMD <= H;   datnum <= datnum + 5'd1; end
                     5'd8: if (rd_ev) begin RDDAT_CMD <= R;   datnum <= datnum + 5'd1; end
                     5'd9: if (rd_ev) begin RDDAT_CMD <= N;   datnum <= datnum + 5'd1; end
                     5'd10: if (rd_ev) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               cmd_FORMATATRACK: begin
                  case (datnum)
                     5'd1: if (wr_ev) begin US <= wrdat[1:0]; HD <= wrdat[2]; datnum <= datnum + 5'd1; end
                     5'd2: if (wr_ev) begin N <= wrdat;  datnum <= datnum + 5'd1; end
                     5'd3: if (wr_ev) begin SC <= wrdat; datnum <= datnum + 5'd1; end
                     5'd4: if (wr_ev) begin GPL <= wrdat; datnum <= datnum + 5'd1; end
                     5'd5: if (wr_ev) begin D <= wrdat; R <= 8'h01; sDIOc <= 1'b1; RD_CMD <= 1'b0; datnum <= datnum + 5'd1; end
                     5'd6: begin EXEC <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd7: if (end_execo) begin RD_CMD <= 1'b1; RDDAT_CMD <= ST0; datnum <= datnum + 5'd1; end
                     5'd8: if (rd_ev) begin RDDAT_CMD <= ST1; datnum <= datnum + 5'd1; end
                     5'd9: if (rd_ev) begin RDDAT_CMD <= ST2; datnum <= datnum + 5'd1; end
                     5'd10: if (rd_ev) begin RDDAT_CMD <= C;  datnum <= datnum + 5'd1; end
                     5'd11: if (rd_ev) begin RDDAT_CMD <= H;  datnum <= datnum + 5'd1; end
                     5'd12: if (rd_ev) begin RDDAT_CMD <= R;  datnum <= datnum + 5'd1; end
                     5'd13: if (rd_ev) begin RDDAT_CMD <= N;  datnum <= datnum + 5'd1; end
                     5'd14: if (rd_ev) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               cmd_RECALIBRATE: begin
                  case (datnum)
                     5'd1: if (wr_ev) begin US <= wrdat[1:0]; HD <= wrdat[2]; C <= 8'h00; RD_CMD <= 1'b0; datnum <= datnum + 5'd1; end
                     5'd2: begin EXEC <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd3: if (end_execo) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               cmd_SENSEINTSTATUS: begin
                  case (datnum)
                     5'd1: begin
                        RD_CMD <= 1'b1;
                        sDIOc  <= 1'b1;
                        if (sisany) begin
                           RDDAT_CMD <= sisst0[sisdrv] & 8'hFB;
                           sisPCNl   <= sispcn[sisdrv];
                           SISUS     <= sisdrv;
                           datnum    <= datnum + 5'd1;
                        end else begin
                           RDDAT_CMD <= 8'h80;
                           datnum    <= 5'd4;
                        end
                     end
                     5'd2: if (rd_ev) begin RDDAT_CMD <= sisPCNl; datnum <= datnum + 5'd1; end
                     5'd3: if (rd_ev) begin RD_CMD <= 1'b1; DxBclr <= 1'b1; SISclr <= 1'b1; datnum <= 5'd0; end
                     5'd4: if (rd_ev) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               cmd_SPECIFY: begin
                  case (datnum)
                     5'd1: if (wr_ev) begin HUT <= wrdat[3:0]; SRT <= wrdat[7:4]; datnum <= datnum + 5'd1; end
                     5'd2: if (wr_ev) begin HLT <= wrdat[7:1]; ND <= wrdat[0]; RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               cmd_SENSEDRIVESTATUS: begin
                  case (datnum)
                     5'd1: if (wr_ev) begin US <= wrdat[1:0]; HD <= wrdat[2]; RD_CMD <= 1'b1; sDIOc <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd2: begin RDDAT_CMD <= ST3; datnum <= datnum + 5'd1; end
                     5'd3: if (rd_ev) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               cmd_SEEK: begin
                  case (datnum)
                     5'd1: if (wr_ev) begin US <= wrdat[1:0]; HD <= wrdat[2]; datnum <= datnum + 5'd1; end
                     5'd2: if (wr_ev) begin C <= wrdat; RD_CMD <= 1'b0; datnum <= datnum + 5'd1; end
                     5'd3: begin EXEC <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd4: if (end_execo) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
               default: begin                                  // an invalid command: ST0 = 80h
                  case (datnum)
                     5'd1: begin RD_CMD <= 1'b1; RDDAT_CMD <= 8'h80; sDIOc <= 1'b1; datnum <= datnum + 5'd1; end
                     5'd2: if (rd_ev) begin RD_CMD <= 1'b1; datnum <= 5'd0; end
                     default: datnum <= 5'd0;
                  endcase
               end
            endcase
         end

         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // seek completions into the Sense Interrupt results, seek busy
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (dopop) begin
            for (int i = 0; i < 3; i++) begin
               sqdrv[i] <= sqdrv[i+1];
               sqerr[i] <= sqerr[i+1];
               sqnr[i]  <= sqnr[i+1];
            end
         end
         if (push && qn_pop < 3'd4) begin
            sqdrv[qn_pop[1:0]] <= push_drv;
            sqerr[qn_pop[1:0]] <= push_err;
            sqnr[qn_pop[1:0]]  <= nrdy;
         end
         sqcnt   <= qn_next;
         SISclrd <= SISclr;
         sisvld  <= visv;
         if (dopop) begin
            sispcn[sqdrv[0]] <= sqdrv[0][1] ? 8'h00 : (sqdrv[0][0] ? pcn[1] : pcn[0]);
            sisst0[sqdrv[0]] <= {sqerr[0] ? 2'b01 : 2'b00, 1'b1, sqerr[0], sqnr[0], HD, sqdrv[0]};
         end
         for (int i = 0; i < 4; i++)
            if (seek_busyv[i] || seek_pend[i]) sDxB[i] <= 1'b1;
         if (DxBclr) sDxB[SISUS] <= 1'b0;

         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // the seek engine
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (seek_req_ini || seek_req_seek) begin
            sk_inip[US]  <= seek_req_ini;
            sk_skp[US]   <= seek_req_seek;
            sk_destb[US] <= C;
         end
         mv_go <= 1'b0;
         if (mv_go) begin
            curdir <= movedir;
            mv     <= 3'd1;
         end else if (sft) begin
            case (mv)
               3'd1: begin                                    // STEP falls: the head of the selected drive moves (curdir 1 = out)
                  mv <= 3'd2;
                  if (!curdir) begin if (trk[sel] < 7'd85) trk[sel] <= trk[sel] + 7'd1; end
                  else         begin if (trk[sel] != 7'd0) trk[sel] <= trk[sel] - 7'd1; end
               end
               3'd2: mv <= 3'd3;
               3'd3: mv <= 3'd4;
               default: mv <= 3'd0;
            endcase
         end
         if (!sk_run) begin
            if (seek_pend != 4'd0) begin                         // seekcont: the lowest unit with a request runs
               sk_run         <= 1'b1;
               sk_unit        <= pick_u;
               sk_dest        <= pick_dst;
               sk_inip[pick_u] <= 1'b0;
               sk_skp[pick_u]  <= 1'b0;
               if (pick_u[1]) begin                              // N5: unit 2 and 3 end in a seek error
                  hs <= H_ERRU;
               end else begin
                  hs_busy <= 1'b1;
                  if (pick_ini) begin
                     pcn[pick_u[0]] <= 8'd77;
                     wset           <= 5'd30;
                     hs             <= H_INIWAIT;
                  end else if (pcn[pick_u[0]] == pick_dst) begin
                     hs <= H_NOP;
                  end else begin
                     movedir <= !(pick_dst > pcn[pick_u[0]]);
                     hs      <= H_CONTROL;
                  end
               end
            end
         end else begin
            case (hs)
               H_ERRU: begin
                  push <= 1'b1; push_err <= 1'b1; push_drv <= sk_unit;
                  sk_run <= 1'b0; hs <= H_IDLE;
               end
               H_INIWAIT: begin
                  if (wset != 5'd0) wset <= wset - 5'd1;
                  else hs <= H_INIOUT;
               end
               H_INIOUT: if (!intbusy) begin
                  if (t0_high) begin
                     if (pcn[sk_unit[0]] != 8'd0) begin
                        pcn[sk_unit[0]] <= pcn[sk_unit[0]] - 8'd1;
                        movedir <= 1'b1;
                        mv_go   <= 1'b1;
                     end else hs <= H_INIERR;
                  end else begin
                     pcn[sk_unit[0]] <= 8'd0;
                     wset <= 5'd0;
                     hs   <= H_WAITSET;
                  end
               end
               H_INIERR: if (sft) begin
                  push <= 1'b1; push_err <= 1'b1; push_drv <= sk_unit;
                  hs_busy <= 1'b0; sk_run <= 1'b0; hs <= H_IDLE;
               end
               H_CONTROL: if (!intbusy) begin
                  if (pcn[sk_unit[0]] == sk_dest) begin
                     wset <= 5'd0;
                     hs   <= H_WAITSET;
                  end else begin
                     mv_go <= 1'b1;
                     pcn[sk_unit[0]] <= movedir ? pcn[sk_unit[0]] - 8'd1 : pcn[sk_unit[0]] + 8'd1;
                  end
               end
               H_WAITSET: if (sft) begin
                  if (wset != 5'd0) wset <= wset - 5'd1;
                  else begin
                     push <= !(sk_inip[sk_unit] || sk_skp[sk_unit]); push_err <= 1'b0; push_drv <= sk_unit;
                     hs_busy <= 1'b0; sk_run <= 1'b0; hs <= H_IDLE;
                  end
               end
               H_NOP: begin
                  push <= !(sk_inip[sk_unit] || sk_skp[sk_unit]); push_err <= 1'b0; push_drv <= sk_unit;
                  hs_busy <= 1'b0; sk_run <= 1'b0; hs <= H_IDLE;
               end
               default: hs <= H_IDLE;
            endcase
         end

         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // the sector port: a read the stream needs, then the sequencer (RD / WR / CM, levels, four phases)
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (rd_need && !(ld_done && wdrv == sel && wlba == rd_tgt) && !rq_pend && fs == FS_IDLE) begin
            rq_pend <= 1'b1; rq_op <= 2'd0; rq_lba <= rd_tgt;
         end
         if (m_changed != 2'b00) ld_done <= 1'b0;                  // a mount event: the page is not the image any more
         case (fs)
            FS_IDLE: if (rq_pend) begin
               f_req <= 1'b1; f_op <= rq_op; f_drv <= sel; f_lba <= rq_lba;
               rq_pend <= 1'b0;
               fs <= FS_REQ;
               if (rq_op != 2'd2) begin ld_done <= 1'b0; wdrv <= sel; wlba <= rq_lba; end
               if (rq_op == 2'd1) wr_ok <= 1'b0;
               if (rq_op == 2'd2) st_done <= 1'b0;
            end
            FS_REQ: begin
               if (f_ack) begin
                  f_req <= 1'b0; fs <= FS_FALL;
                  case (f_op)
                     2'd0: ld_done <= m_changed == 2'b00;
                     2'd1: wr_ok <= 1'b1;
                     default: st_done <= 1'b1;
                  endcase
               end else if (xs == X_IDLE && f_op == 2'd0) begin      // the command is over: a read nobody waits for is dropped (it cancels)
                  f_req <= 1'b0; fs <= FS_FALL;
               end
            end
            default: if (!f_ack) fs <= FS_IDLE;
         endcase
         if (f_we) sptr <= sptr + 9'd1;

         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // the format's image fill (after a sector's body): WR of the sector, the page gets D, then CM
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (fw_do) begin
            fw_do   <= 1'b0;
            fw_wait <= 1'b1;
            rq_pend <= 1'b1; rq_op <= 2'd1; rq_lba <= lba_trk + {4'd0, fR} - 12'd1;
            wr_ok   <= 1'b0;
         end else if (fw_wait) begin
            if (wr_ok && fs == FS_IDLE && !rq_pend) begin
               fw_wait <= 1'b0;
               fw_fill <= 1'b1;
               sptr    <= '0;
            end
         end else if (fw_fill) begin
            f_we    <= 1'b1;
            f_wd    <= fw_byte;
            if (sptr == 9'd511 && f_we) begin
               fw_fill  <= 1'b0;
               f_we     <= 1'b0;
               fw_store <= 1'b1;
            end
         end else if (fw_store && !rq_pend && fs == FS_IDLE) begin
            fw_store <= 1'b0;
            rq_pend  <= 1'b1;
            rq_op    <= 2'd2;
            rq_lba   <= lba_trk + {4'd0, fR} - 12'd1;
            st_done  <= 1'b0;
         end

         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // block under the head: recorded, ID mark seen
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (bt && ph == 2'd1) begin
            if (off == 10'd0)  begin blk_rec <= trk_rec && rotate; seen_blk <= 1'b0; end
            if (off == 10'd12) seen_blk <= armed && MF && blk_rec && rotate;
            if (off == 10'd22) seen_blk <= 1'b0;
         end
         if (bt && ph != 2'd1) seen_blk <= 1'b0;

         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         // execution
         // ---------------------------------------------------------------------------------------------------------------------------------------------------
         if (xs == X_IDLE) begin
            sRQM <= 1'b1;
            if (EXEC) begin
               sIC <= 2'b00; sNR <= nrdy; sHD <= HD; sUS <= US;
               sOR <= 1'b0; sND <= 1'b0; sDE <= 1'b0; sEN <= 1'b0; sNW <= 1'b0; sMA <= 1'b0; sWC <= 1'b0; sDD <= 1'b0; sSH <= 1'b0; sMD <= 1'b0;
               sRQM <= 1'b0; sCM <= 1'b0; sSE <= 1'b0; sEC <= 1'b0;
               skipsect <= 1'b0;
               TCclr <= 1'b1;
               DETSECT <= 1'b0;
               nrdstart <= 1'b1;
               ecommand <= command;
               nturns <= 1'b0;
               armed <= 1'b0;
               case (command)
                  cmd_READDATA, cmd_READDELETEDDATA, cmd_WRITEDATA, cmd_WRITEDELETEDDATA, cmd_READATRACK, cmd_READID,
                  cmd_SCANEQUAL, cmd_SCANLOWEQUAL, cmd_SCANHIGHEQUAL: xs <= X_WSEEK;
                  cmd_FORMATATRACK: begin xs <= X_WSEEK; cntR <= 8'h01; end
                  cmd_RECALIBRATE, cmd_SEEK: xs <= X_RDYCHK;
                  default: begin xs <= X_IDLE; sRQM <= 1'b1; end
               endcase
            end
         end else begin
            // a command that ends in the middle of its states
            if (!nturns && turn_ev) nturns <= 1'b1;
            if (f_wp) begin
               `TCF_FIN(2'b01)
               sNW <= 1'b1;
            end else if (f_fmt_end) begin
               if (sOR) begin `TCF_FIN(2'b01) end
               else     begin `TCF_FIN(2'b00) end
            end else if (f_turn) begin
               `TCF_FIN(2'b01)
               if (DETSECT) sND <= 1'b1; else sMA <= 1'b1;
            end else if (f_turn_hd) begin
               p_setHD <= 1'b1;
            end else if (f_nrdy) begin
               `TCF_FIN(2'b11)
               sND <= 1'b0; sMA <= 1'b0;
            end else begin
               case (xs)
                  X_RDYCHK: begin                                // SEEK, RECALIBRATE: ready check first
                     if (disk_in) begin
                        if (ecommand == cmd_RECALIBRATE) seek_req_ini  <= 1'b1;
                        else                             seek_req_seek <= 1'b1;
                        sRQM <= 1'b1;
                        end_exec <= 1'b1;
                        xs <= X_IDLE;
                     end else begin                              // not ready: ends at once, abnormal with SE
                        sHD <= HD; sUS <= US; sIC <= 2'b01; sNR <= nrdy; sEC <= 1'b0; sSE <= 1'b1; sND <= 1'b0; sMA <= 1'b0;
                        sisst0[US] <= {2'b01, 1'b1, 1'b0, nrdy, HD, US};
                        sispcn[US] <= pcn_us;
                        sisvld[US] <= 1'b1;
                        end_exec <= 1'b1;
                        xs <= X_IDLE;
                     end
                  end
                  X_WSEEK: if (!seekbusy && hdld) begin
                     if (!MF) begin
                        xs <= X_SEARCH;                          // the FM rule: nothing matches, two index holes end it
                        armed <= 1'b0;
                     end else if (ecommand == cmd_READATRACK || ecommand == cmd_FORMATATRACK) xs <= X_WINDEX;
                     else begin xs <= X_SEARCH; armed <= 1'b1; end
                  end
                  X_WINDEX: if (idx_ev) begin
                     if (ecommand == cmd_READATRACK) begin xs <= X_SEARCH; armed <= 1'b1; end
                     else begin xs <= X_FPRE; fcnt_l <= 15'd162; end
                  end
                  X_SEARCH: if (id_ev) begin
                     DETSECT <= 1'b1;
                     rxC <= idC; rxH <= idH; rxR <= idR; rxN <= 8'd2;
                     if (ecommand == cmd_READID) begin
                        p_setC <= 1'b1;
                        if (idH == 8'h00) p_resH <= 1'b1; else p_setH <= 1'b1;
                        p_setR <= 1'b1; p_setN <= 1'b1;
                        `TCF_FIN(2'b00)
                     end else if (id_eq || ecommand == cmd_READATRACK) begin
                        if (!id_eq) begin sND <= 1'b1; rxN <= N; end
                        else sWC <= 1'b0;
                        nturns <= 1'b0;
                        armed <= 1'b0;
                        TCclr <= 1'b1;
                        sptr <= '0;
                        tcrc <= K_DAM; ccrc <= K_DAM;
                        bcnt <= (ecommand == cmd_READATRACK) ? rat_len : 15'd512;
                        if (is_wr_cmd) begin
                           rq_pend <= 1'b1; rq_op <= 2'd1; rq_lba <= lba_cur; wr_ok <= 1'b0;   // WR: the page for the sector this command overwrites
                           xs <= X_WWAIT;
                        end else begin
                           if (ecommand == cmd_READDELETEDDATA) sCM <= 1'b1;   // the image holds normal data marks only
                           if (ecommand == cmd_READDELETEDDATA && SK) begin
                              skipsect <= 1'b1;                 // SK: the sector with the other mark is skipped
                              xs <= X_RPOST;
                           end else xs <= X_RWAIT;               // the page is fetched by the stream's rule (rd_need)
                        end
                     end else if (idC != C) sWC <= 1'b1;
                  end
                  // ---- read and scan stream
                  X_RWAIT: begin
                     if (bt && ph == 2'd1 && off == 10'd60) begin
                        `TCF_TK
                        if (is_scan_cmd) begin
                           COMPDAT <= sb_b; sDIOd <= 1'b0; sRQM <= 1'b1; scancomp <= 1'b0; xs <= X_SDATAW;
                        end else begin
                           if (!sOR && !TCen) begin
                              RDDAT_DAT <= sb_b; sDIOd <= 1'b1; sRQM <= 1'b1;
                           end
                           xs <= X_RDATAW;
                        end
                     end
                  end
                  X_RDATA: if (bt) begin
                     `TCF_TK
                     if (is_scan_cmd) begin
                        COMPDAT <= sb_b; sDIOd <= 1'b0; sRQM <= 1'b1; xs <= X_SDATAW;
                     end else begin
                        if (!sOR && !TCen) begin
                           RDDAT_DAT <= sb_b; sDIOd <= 1'b1; sRQM <= 1'b1;
                        end
                        xs <= X_RDATAW;
                     end
                  end
                  X_RDATAW: begin
                     if (rd_ev || sOR || TCen) begin
                        sRQM <= 1'b0;
                        if (bcnt > 15'd1) begin bcnt <= bcnt - 15'd1; xs <= X_RDATA; end
                        else xs <= X_RCRC0;
                     end else if (bt) begin                       // the next byte came while this one was not taken
                        `TCF_TK
                        sOR <= 1'b1; sRQM <= 1'b0;
                        if (bcnt > 15'd2) begin bcnt <= bcnt - 15'd2; xs <= X_RDATA; end
                        else if (bcnt == 15'd2) xs <= X_RCRC0;
                        else xs <= X_RCRC1;
                     end
                  end
                  X_SDATAW: begin
                     if (wr_ev) begin
                        sRQM <= 1'b0;
                        if (wrdat == 8'hFF || wrdat == COMPDAT || scancomp ||
                            (COMPDAT < wrdat && ecommand == cmd_SCANLOWEQUAL) || (COMPDAT > wrdat && ecommand == cmd_SCANHIGHEQUAL)) begin
                           if (!(wrdat == 8'hFF || wrdat == COMPDAT || scancomp)) scancomp <= 1'b1;
                           if (bcnt > 15'd1) begin
                              bcnt <= bcnt - 15'd1;
                              xs <= X_RDATA;
                           end else xs <= X_RCRC0;
                        end else begin
                           sOR <= 1'b0;
                           `TCF_FIN(2'b01)
                        end
                     end else if (bt) begin
                        sOR <= 1'b1;
                        `TCF_FIN(2'b01)
                     end
                  end
                  X_RCRC0: if (bt) begin
                     `TCF_TK
                     if (is_scan_cmd) sSH <= !scancomp;
                     xs <= X_RCRC1;
                  end
                  X_RCRC1: if (bt) begin `TCF_TK xs <= X_RPOST; end
                  X_RPOST: begin
                     // end of a sector of a read, read a track, scan
                     if (crc_ok || ecommand == cmd_READATRACK || skipsect) begin     // READ A TRACK goes on after a data CRC error, DE DD reported (es_CRCdc)
                        skipsect <= 1'b0;
                        if (ecommand == cmd_READATRACK && !crc_ok) begin sDE <= 1'b1; sDD <= 1'b1; end
                        if (R != EOT) p_incR <= 1'b1;
                        else if (MT) begin
                           if (!HD) begin p_resR <= 1'b1; p_setH <= 1'b1; p_setHD <= 1'b1; end
                           else     begin p_resR <= 1'b1; p_resH <= 1'b1; p_resHD <= 1'b1; p_incC <= 1'b1; end
                        end else begin p_resR <= 1'b1; p_incC <= 1'b1; end
                        if (is_scan_cmd) sDE <= 1'b0;
                        if (!is_scan_cmd && sOR) begin
                           `TCF_FIN(2'b01)
                        end else if (!is_scan_cmd && !SK && sCM && (ecommand == cmd_READDATA || ecommand == cmd_READDELETEDDATA)) begin
                           p_incR <= 1'b0; p_resR <= 1'b0; p_setH <= 1'b0; p_setHD <= 1'b0; p_resH <= 1'b0; p_resHD <= 1'b0; p_incC <= 1'b0;
                           `TCF_FIN(2'b00)
                        end else if (TCen) begin
                           `TCF_FIN(2'b00)
                        end else if (lastsect) begin
                           p_resR <= 1'b0; p_resH <= 1'b0; p_incC <= 1'b0;
                           sEN <= 1'b1;
                           if (is_scan_cmd) begin `TCF_FIN(2'b00) end
                           else             begin `TCF_FIN(2'b01) end
                        end else begin
                           nturns <= 1'b0;
                           xs <= X_SEARCH; armed <= 1'b1;
                        end
                     end else begin
                        sDE <= 1'b1; sDD <= 1'b1;
                        `TCF_FIN(2'b01)
                     end
                  end
                  // ---- write stream
                  X_WWAIT: if (bt && ph == 2'd1 && off == 10'd60) begin
                     sRQM <= 1'b1; sDIOd <= 1'b0; TCclr <= 1'b1;
                     xs <= X_WDATA;
                  end
                  X_WDATA: begin
                     if (wr_ev) begin
                        sRQM <= 1'b0;
                        f_we <= 1'b1; f_wd <= wrdat;
                        if (bcnt > 15'd1) begin bcnt <= bcnt - 15'd1; xs <= X_WDATAW; end
                        else xs <= X_WCRC0;
                     end else if (bt) begin                       // the CPU did not answer within a byte: underrun, zeros
                        sOR <= 1'b1; sRQM <= 1'b0;
                        f_we <= 1'b1; f_wd <= 8'h00;
                        if (bcnt > 15'd1) begin bcnt <= bcnt - 15'd1; xs <= X_WDATAW; end
                        else xs <= X_WCRC0;
                     end
                  end
                  X_WDATAW: if (bt) begin
                     if (!sOR && !TCen) begin
                        sRQM <= 1'b1; sDIOd <= 1'b0;
                        xs <= X_WDATA;
                     end else begin
                        sRQM <= 1'b0;
                        f_we <= 1'b1; f_wd <= 8'h00;
                        if (bcnt > 15'd1) bcnt <= bcnt - 15'd1;
                        else xs <= X_WCRC0;
                     end
                  end
                  X_WCRC0: if (bt) begin
                     rq_pend <= 1'b1; rq_op <= 2'd2; rq_lba <= lba_cur; st_done <= 1'b0;   // the page is complete: CM
                     xs <= X_WCRC1;
                  end
                  X_WCRC1: if (bt) xs <= X_WGAP;
                  X_WGAP: if (bt) begin
                     gcnt <= {2'b00, GPL} >> 2;
                     xs <= X_WPOST;
                  end
                  X_WPOST: begin
                     if (gcnt != 10'd0) begin
                        if (bt) gcnt <= gcnt - 10'd1;
                     end else if (st_done) begin
                        if (R != EOT) p_incR <= 1'b1;
                        else if (MT) begin
                           if (!HD) begin p_resR <= 1'b1; p_setH <= 1'b1; p_setHD <= 1'b1; end
                           else     begin p_resR <= 1'b1; p_resH <= 1'b1; p_resHD <= 1'b1; p_incC <= 1'b1; end
                        end else begin p_resR <= 1'b1; p_incC <= 1'b1; end
                        if (sOR) begin
                           `TCF_FIN(2'b01)
                        end else if (TCen) begin
                           `TCF_FIN(2'b00)
                        end else if (lastsect) begin
                           p_resR <= 1'b0; p_resH <= 1'b0; p_incC <= 1'b0;
                           sEN <= 1'b1;
                           `TCF_FIN(2'b01)
                        end else begin
                           nturns <= 1'b0;
                           xs <= X_SEARCH; armed <= 1'b1;
                        end
                     end
                  end
                  // ---- format
                  X_FPRE: if (bt) begin
                     if (fcnt_l > 15'd1) fcnt_l <= fcnt_l - 15'd1;
                     else begin sRQM <= 1'b1; sDIOd <= 1'b0; fq <= 2'd0; xs <= X_FREQ; end
                  end
                  X_FREQ: begin
                     if (wr_ev) begin
                        sRQM <= 1'b0;
                        if (fq == 2'd2) fR <= wrdat;
                        if (fq == 2'd3) fN <= wrdat;
                        xs <= X_FREQW;
                     end else if (bt) begin
                        sOR <= 1'b1; sRQM <= 1'b0;
                        xs <= X_FEND;
                     end
                  end
                  X_FREQW: if (bt) begin
                     if (fq == 2'd3) begin
                        fcnt_l <= seclen(fN, 8'hFF) + 15'd58 + {7'd0, GPL};
                        xs <= X_FBODY;
                     end else begin
                        fq <= fq + 2'd1;
                        sRQM <= 1'b1; sDIOd <= 1'b0;
                        xs <= X_FREQ;
                     end
                  end
                  X_FBODY: if (bt) begin
                     if (fcnt_l > 15'd1) fcnt_l <= fcnt_l - 15'd1;
                     else if (!fw_do && !fw_wait && !fw_fill && !fw_store && !rq_pend && fs == FS_IDLE) begin
                        if (fN == 8'd2 && fR != 8'd0 && fR <= {3'd0, spt_sel} && recorded && rotate) begin
                           fw_do <= 1'b1; fw_byte <= D;
                        end
                        if (cntR < SC) begin
                           cntR <= cntR + 8'd1;
                           sRQM <= 1'b1; sDIOd <= 1'b0; fq <= 2'd0;
                           xs <= X_FREQ;
                        end else xs <= X_FEND;
                     end
                  end
                  X_FEND: ;
                  default: xs <= X_IDLE;
               endcase
            end
         end
      end
   end
`undef TCF_FIN
`undef TCF_TK

endmodule
