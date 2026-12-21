// SPDX-License-Identifier: GPL-3.0-or-later
// Replaces vendor rtl/msx/devices/wd2793.sv (stays vendored unchanged, not compiled: with wd279x*, the modulators, fdd.sv and its parts)
// The WD279x face of the MSX core (WP-R4a, docs/specs/msx-architecture.md 6.5.3 R4, 9.2). Replaces MSX_MiSTer's dev_WD2793 (msx/devices/wd2793.sv), the
// controller wd279x*.sv with its modulator and demodulator, and the drive `fdd` (track buffer, transmit, receive, motor, track) for the WD279x machines.
// Derived from those files (GPL-3.0-or-later, Copyright (c) 2025-2026 Molekula): the register styles, the command state machines and every status bit are
// theirs, read instruction by instruction; what is new is the medium. The vendored drive turns each sector of the .DSK image into MFM flux and the
// controller demodulates it again; the medium is a plain sector image (fdd.sv:62-68), so nothing the bit level adds reaches the software. This face puts
// the byte stream of a formatted IBM track together from the sectors directly ("the virtual track": the generator below is the field machine of `transmit`
// without the modulator), at the byte time of 32 us, and the command machines see the same events (ID complete, data mark, one byte) the demodulator gave them.
//
// WHAT IS IN: every `model` style of dev_WD2793 (0 Philips, 1 National, 2 Sony, 3 Canon, 4 Sanyo, 5 Toshiba, 6 Victor; the Philips cartridge VY0010 is style 0
// at the cartridge's FDC position), types I-IV: Restore, Seek, Step, Step in/out (u, h, V, r1 r0), Read Sector (m, S/E, side compare), Write Sector (m, a0),
// Read Address, Read Track, Write Track, Force Interrupt (I0-I3); both drives, the motor with its spin-up and the Sony 4 s run-on, the head per drive, the
// settle time, the index pulse, READY / TRACK0 / WPROT as `fdd` gives them, the disk-change latches of both drives.
// WHAT IS NOT: FM. The patched fdc.sv (N4, rtl/patched/fdc.sv.diff) ties the vendored controller's density to MFM, no in-scope machine sets param[5], so the
// vendored FM path is dead logic in the bitstream and the reference of the equivalence bench is MFM only; a machine that sets param[5] would need the FM
// field lengths (a constant table of the generator) and the shorter write gap. A literal CRC in a Write Track stream (instead of F7) is not checked either (the
// vendored receive.sv compares it): every formatter sends F7. Both are recorded differences, 9.1 "first-cut".
// TIMING: events are at the byte times of the vendored path, +- a few byte times (the flux decoder's latency); a sector the app has not delivered yet holds
// the rotation of the virtual track at the data field (the page: msx_secbuf.sv), so a slow app makes a sector late, never wrong.
//
// Clock and reset: the machine's (msx_clk); `reset` is cpu_bus.reset. The sector port (sp_*) is msx_secbuf's face port, levels only.
`timescale 1ns / 1ps
module msx_wdface (
    input  logic        clk,
    input  logic        reset,
    // the CPU bus, as cpu_bus_if
    input  logic        mreq,
    input  logic        req,
    input  logic        rd,
    input  logic        wr,
    input  logic [15:0] addr,
    input  logic  [7:0] din,
    // the machine definition
    input  logic        cs,                 // io_device[DEV_WD2793][i].enable and device_ref match
    input  logic  [7:0] param,              // io_device[DEV_WD2793][i].param: [1:0],[6] style, [4] single sided drives, [5] density (ignored: MFM)
    output logic  [7:0] data,
    output logic        data_oe_rq,
    output logic        busy,               // a command runs (fdc_busy)
    output logic        motor_on,           // a motor runs (leds.fdd)
    // msx_secbuf: timebase and drives
    input  logic        t_ms,
    input  logic        t_byte,
    input  logic        t_rot0,
    input  logic        t_idxw,
    input  logic  [1:0] d_present,
    input  logic  [1:0] d_ds,
    input  logic  [1:0] d_spt8,
    input  logic  [1:0] d_ro,
    input  logic  [1:0] d_gen,
    // msx_secbuf: the sector port
    output logic        sp_req,
    output logic  [1:0] sp_op,
    output logic        sp_drv,
    output logic [11:0] sp_lba,
    input  logic        sp_ack,
    output logic  [8:0] sp_ra,
    input  logic  [7:0] sp_rq,
    output logic        sp_we,
    output logic  [8:0] sp_wa,
    output logic  [7:0] sp_wd
);
    import FDC_PKG::*;

    // ================================================================ the registers of the interfaces (dev_WD2793, unchanged but for the drive wires)
    typedef enum logic [1:0] {DRIVE_NONE, DRIVE_A, DRIVE_B} drive_t;
    localparam logic [2:0] PHILIPS = 3'd0, NATIONAL = 3'd1, SONY = 3'd2, CANON = 3'd3, SANYO = 3'd4, TOSHIBA = 3'd5, VICTOR = 3'd6;
    wire [2:0] model = {param[6], param[1:0]};
    wire       drive_ss = param[4];                  // single sided drives: side 1 is not ready (msx_system: drive_ds)

    logic [7:0] philips_sideReg, philips_driveReg;
    logic [4:0] ctrl_reg;
    logic [5:0] victor_sysctl;
    wire  [2:0] a      = addr[2:0];
    wire        area_8 = addr[13:3] == 11'h7FF;
    logic area_device;
    always_comb begin
        case (model)
            PHILIPS, SONY, SANYO: area_device = area_8;
            NATIONAL:             area_device = addr[13:6] == 8'hFE;
            CANON:                area_device = area_8 && a <= 3'd4;
            VICTOR:               area_device = area_8 && a <= 3'd5;
            TOSHIBA:              area_device = addr[13:3] == 11'h7FE;
            default:              area_device = 1'b0;
        endcase
    end
    wire device_cs = cs && area_device && mreq;
    wire wdcs      = device_cs && !a[2];
    wire wr_ctrl   = wr && req && device_cs && a[2];

    logic motor, side;
    drive_t drive;
    wire usel = drive == DRIVE_B;
    wire sel  = usel;
    logic [1:0] dskchg = 2'b11;                          // power on: changed (not touched by reset)
    logic [1:0] gen_q = 2'b00;
    logic       rd_dskchg_q = 1'b0;
    logic [1:0] ack_mask = 2'b00;
    wire        dskchg_n = drive == DRIVE_NONE ? 1'b1 : !dskchg[drive == DRIVE_B];
    wire        rd_dskchg = rd && device_cs && (((model == PHILIPS || model == SONY) && a == 3'd5) || (model == CANON && a == 3'd4) || (model == TOSHIBA && a == 3'd6));
    wire  [1:0] dskchg_ack = rd_dskchg_q && !rd_dskchg ? ack_mask : 2'b00;
    always_ff @(posedge clk) begin
        rd_dskchg_q <= rd_dskchg;
        if (rd_dskchg) ack_mask <= {drive == DRIVE_B, drive == DRIVE_A};
        gen_q <= d_gen;
        for (int d = 0; d < 2; d++)
            if (gen_q[d] != d_gen[d])    dskchg[d] <= 1'b1;
            else if (dskchg_ack[d])      dskchg[d] <= 1'b0;
    end

    always_ff @(posedge clk) begin
        if (reset) begin
            philips_sideReg  <= 8'd0;
            philips_driveReg <= 8'd0;
            ctrl_reg <= model == VICTOR ? 5'h10 : 5'h00;
            victor_sysctl <= 6'd0;
            drive    <= model == VICTOR ? DRIVE_NONE : DRIVE_A;
            side     <= 0;
            motor    <= 0;
        end else if (wr_ctrl) begin
            case (model)
                PHILIPS, SONY: begin
                    if (a == 3'd4) begin philips_sideReg <= din; side <= din[0]; end
                    if (a == 3'd5) begin
                        philips_driveReg <= din;
                        motor            <= din[7];
                        case (din[1:0])
                            0, 2: drive <= DRIVE_A;
                            1:    drive <= DRIVE_B;
                            3:    drive <= DRIVE_NONE;
                        endcase
                    end
                end
                NATIONAL, SANYO: begin
                    case (din[1:0])
                        1:       drive <= DRIVE_A;
                        2:       drive <= DRIVE_B;
                        default: drive <= DRIVE_NONE;
                    endcase
                    side  <= din[2];
                    motor <= din[3];
                end
                CANON: begin
                    ctrl_reg <= {1'b0, din[3:0]};
                    case (din[1:0])
                        0:       drive <= DRIVE_A;
                        1:       drive <= DRIVE_B;
                        default: drive <= DRIVE_NONE;
                    endcase
                    side  <= din[2];
                    motor <= din[3];
                end
                TOSHIBA: begin
                    if (a == 3'd4) begin side <= din[0]; motor <= din[1]; end
                    if (a == 3'd5) drive <= din[0] ? DRIVE_B : DRIVE_A;
                end
                VICTOR:
                    if (a == 3'd5) victor_sysctl <= din[5:0];
                    else begin
                        ctrl_reg <= din[4:0];
                        drive    <= din[4] ? DRIVE_NONE : din[2] ? DRIVE_B : DRIVE_A;
                        side     <= din[3];
                        motor    <= din[2] ? din[1] : din[0];
                    end
                default: ;
            endcase
        end
    end

    wire [7:0] d_from_wd17;
    wire       drq, intrq;
    always_comb begin
        data = 8'hFF;
        data_oe_rq = 0;
        if (rd && device_cs) begin
            data_oe_rq = 1;
            if (!a[2])
                data = d_from_wd17;
            else
                case (model)
                    PHILIPS, SONY:
                        case (a[1:0])
                            0: data = philips_sideReg;
                            1: data = {philips_driveReg[7:3], dskchg_n, philips_driveReg[1:0]};
                            2: data_oe_rq = 0;
                            3: data = {~drq, ~intrq, 6'b111111};
                        endcase
                    NATIONAL: data = {intrq, ~drq, 6'b111111};
                    CANON:    data = {drq, intrq, 1'b1, dskchg_n, ctrl_reg[3:0]};
                    SANYO:    data = {intrq, drq, 6'b111111};
                    TOSHIBA:
                        case (a[1:0])
                            0: data = {6'b111111, motor, side};
                            1: data = {7'b1111111, drive == DRIVE_B};
                            2: data = {7'b1111111, dskchg_n};
                            3: data = {~drq, ~intrq, 6'b111111};
                        endcase
                    VICTOR:   data = a[0] ? {2'b10, victor_sysctl}
                                          : {intrq, drq, 1'b0, ctrl_reg[4], ~ctrl_reg[3], ctrl_reg[2:0]};
                    default:  data_oe_rq = 0;
                endcase
        end
    end
    assign motor_on = motor && drive != DRIVE_NONE;

    // ================================================================ the drive (fdd.sv: motor.sv, track.sv, settle, the signals)
    localparam int SPINUP_MS = 3;
    logic  [2:0] spin  [2];
    logic [15:0] hold  [2];
    logic  [6:0] head  [2];
    logic  [1:0] motor_run;
    wire [15:0]  off_ms  = model == SONY ? 16'd4000 : 16'd0;
    wire         need_motor = model == PHILIPS;
    initial for (int i = 0; i < 2; i++) begin spin[i] = 3'd0; hold[i] = 16'd0; head[i] = 7'd0; end
    always_ff @(posedge clk) begin
        for (int i = 0; i < 2; i++) begin
            if (reset) begin spin[i] <= 3'd0; hold[i] <= 16'd0; end
            else if ((usel ? 1 : 0) == i && motor_on) begin
                hold[i] <= off_ms;
                if (t_ms && spin[i] != 3'(SPINUP_MS)) spin[i] <= spin[i] + 3'd1;
            end else if (hold[i] != 16'd0) begin
                if (t_ms) hold[i] <= hold[i] - 16'd1;
            end else spin[i] <= 3'd0;
        end
    end
    always_comb for (int i = 0; i < 2; i++) motor_run[i] = spin[i] == 3'(SPINUP_MS);

    logic       step_go, sdir_in;                    // a STEP pulse of the selected drive, 1 = in
    wire [6:0]  head_track = head[sel];
    always_ff @(posedge clk) begin
        if (reset) begin head[0] <= 7'd0; head[1] <= 7'd0; end
        else if (step_go) begin
            if (sdir_in) begin if (head[sel] < 7'd85) head[sel] <= head[sel] + 7'd1; end
            else         begin if (head[sel] != 7'd0) head[sel] <= head[sel] - 7'd1; end
        end
    end

    wire        g_present = d_present[sel];
    wire        g_ds      = d_ds[sel];
    wire        g_s8      = d_spt8[sel];
    wire        spin_sel  = motor_run[sel];
    wire        disk_in   = g_present && (!drive_ss || !side);
    wire        rotate    = disk_in && spin_sel;
    wire        recorded  = disk_in && head_track < 7'd80 && (g_ds || !side);
    wire        sig_ok    = !need_motor || spin_sel;
    logic [6:0] track_q;
    logic       sel_q;
    logic [4:0] settle;
    always_ff @(posedge clk) begin
        track_q <= head_track;
        sel_q   <= sel;
        if (reset)                                       settle <= 5'd0;
        else if (head_track != track_q && sel == sel_q)  settle <= 5'd15;
        else if (t_ms && settle != 5'd0)                 settle <= settle - 5'd1;
    end
    wire valid = recorded && settle == 5'd0;
    wire INDEXn  = !(rotate && t_idxw);
    wire READYn  = !disk_in;
    wire TRK00n  = !(sig_ok && head_track == 7'd0);
    wire WPROTn  = !(sig_ok && (!g_present || d_ro[sel]));

    // ================================================================ the byte time and the virtual track (transmit.sv without the modulator)
    wire bt = t_byte;
    typedef enum logic [4:0] {
        F_GAP4A, F_SYNC0, F_IAM_M, F_IAM, F_GAP1, F_SYNC1, F_IDAM_M, F_IDAM, F_ID, F_ICRC, F_GAP2,
        F_SYNC2, F_DAM_M, F_DAM, F_DATA, F_DCRC, F_GAP3, F_GAP4B
    } field_t;
    function automatic logic [9:0] field_len(input field_t f);
        case (f)
            F_GAP4A:                     return 10'd80;
            F_SYNC0, F_SYNC1, F_SYNC2:   return 10'd12;
            F_IAM_M, F_IDAM_M, F_DAM_M:  return 10'd3;
            F_GAP1:                      return 10'd50;
            F_ID:                        return 10'd4;
            F_ICRC, F_DCRC:              return 10'd2;
            F_GAP2:                      return 10'd22;
            F_DATA:                      return 10'd512;
            F_GAP3:                      return 10'd84;
            default:                     return 10'd1;
        endcase
    endfunction
    function automatic field_t next_field(input field_t f, input logic last_sector);
        case (f)
            F_GAP4A:  return F_SYNC0;
            F_SYNC0:  return F_IAM_M;
            F_IAM_M:  return F_IAM;
            F_IAM:    return F_GAP1;
            F_GAP1:   return F_SYNC1;
            F_SYNC1:  return F_IDAM_M;
            F_IDAM_M: return F_IDAM;
            F_IDAM:   return F_ID;
            F_ID:     return F_ICRC;
            F_ICRC:   return F_GAP2;
            F_GAP2:   return F_SYNC2;
            F_SYNC2:  return F_DAM_M;
            F_DAM_M:  return F_DAM;
            F_DAM:    return F_DATA;
            F_DATA:   return F_DCRC;
            F_DCRC:   return F_GAP3;
            F_GAP3:   return last_sector ? F_GAP4B : F_SYNC1;
            default:  return F_GAP4B;
        endcase
    endfunction

    field_t      fld;
    logic  [9:0] cnt;
    logic  [3:0] sec;
    logic  [4:0] spt_l;
    logic        sec_ok;
    logic [15:0] crc;
    logic        pg_want, pg_ok;
    wire   [4:0] spt = g_s8 ? 5'd8 : 5'd9;
    wire         hold_adv = fld == F_DAM && pg_want && !pg_ok;        // the data field waits for the page
    wire         adv      = bt && !hold_adv;
    wire         in_sector = fld >= F_SYNC1 && fld <= F_GAP3;
    wire         rec       = in_sector ? sec_ok : (fld == F_IAM_M || fld == F_IAM) ? valid : 1'b1;
    logic  [7:0] b;
    logic        b_crc_init, b_crc_upd;
    wire   [7:0] idc = {1'b0, head_track};
    always_comb begin
        b = 8'h4E;
        {b_crc_init, b_crc_upd} = '0;
        case (fld)
            F_SYNC0, F_SYNC1, F_SYNC2: b = 8'h00;
            F_IAM_M:  b = 8'hC2;
            F_IAM:    b = 8'hFC;
            F_IDAM_M, F_DAM_M: begin b = 8'hA1; b_crc_upd = 1'b1; b_crc_init = cnt == 0; end
            F_IDAM:   begin b = 8'hFE; b_crc_upd = 1'b1; end
            F_DAM:    begin b = 8'hFB; b_crc_upd = 1'b1; end
            F_ID: begin
                b_crc_upd = 1'b1;
                case (cnt[1:0])
                    2'd0: b = idc;
                    2'd1: b = {7'd0, side};
                    2'd2: b = {4'd0, sec + 4'd1};
                    2'd3: b = 8'd2;
                endcase
            end
            F_DATA:   begin b = sp_rq; b_crc_upd = 1'b1; end
            F_ICRC, F_DCRC: b = cnt[0] ? crc[7:0] : crc[15:8];
            default: ;
        endcase
        if (!rec) begin b = 8'h4E; {b_crc_init, b_crc_upd} = '0; end
    end
    assign sp_ra = cnt[8:0];
    wire [8:0] lba_trk = g_ds ? {1'b0, head_track, side} : {2'b0, head_track};                  // up to 159
    wire [11:0] lba_base = {lba_trk, 3'b000} + (g_s8 ? 12'd0 : {3'd0, lba_trk});          // x spt (8 or 9)
    wire [11:0] lba_sec  = lba_base + {8'd0, sec};

    wire go     = rotate;                                              // the disk turns: the flux reaches the controller
    wire fdd_rx = adv && go;                                           // a byte of the track
    wire ev_idc = fdd_rx && fld == F_ICRC && cnt == 10'd1 && sec_ok;   // an ID field is complete
    wire ev_dam = fdd_rx && fld == F_DAM && sec_ok;
    wire rx_dat = fdd_rx && fld == F_DATA && sec_ok;
    wire rx_crc = fdd_rx && fld == F_DCRC && sec_ok;
    wire dat_last = rx_dat && cnt == 10'd511;
    logic [7:0] id_h, id_r, id_n;
    logic [15:0] id_crc;
    always_ff @(posedge clk) begin
        if (reset) begin fld <= F_GAP4B; cnt <= '0; sec <= '0; spt_l <= 5'd9; sec_ok <= 1'b0; end
        else begin
            if (!valid) sec_ok <= 1'b0;
            if (t_rot0) begin fld <= F_GAP4A; cnt <= '0; sec <= '0; spt_l <= spt; end
            else if (adv) begin
                if (b_crc_upd) crc <= crc16(b_crc_init ? CRC_INIT : crc, b);
                if (fld != F_GAP4B) begin
                    if (cnt == field_len(fld) - 10'd1) begin
                        fld <= next_field(fld, {1'b0, sec} == spt_l - 5'd1);
                        cnt <= '0;
                        if (fld == F_GAP3) sec <= sec + 4'd1;
                        if (fld == F_GAP1 || fld == F_GAP3) sec_ok <= valid;
                    end else cnt <= cnt + 10'd1;
                end
            end
        end
        if (ev_idc) begin id_h <= {7'd0, side}; id_r <= {4'd0, sec + 4'd1}; id_n <= 8'd2; id_crc <= crc; end
    end

    // ================================================================ the sector port: one operation at a time
    logic        op_q = 1'b0;                      // an operation waits for the port to be idle
    logic  [1:0] op_q_code;
    logic        op_q_drv;
    logic [11:0] op_q_lba;
    logic        op_done = 1'b0;                   // the last operation is answered
    logic  [1:0] op_code_q = 2'd0;
    logic        op_go;                            // 1 clk: ask for op_code on op_lba
    logic  [1:0] op_code;
    logic [11:0] op_lba;
    logic        op_cancel;
    wire         op_idle = !sp_req && !sp_ack;
    initial begin sp_req = 1'b0; sp_op = 2'd0; sp_drv = 1'b0; sp_lba = 12'd0; end
    always_ff @(posedge clk) begin
        if (reset || op_cancel) begin sp_req <= 1'b0; op_q <= 1'b0; op_done <= 1'b0; end
        else begin
            if (op_go) begin op_q <= 1'b1; op_q_code <= op_code; op_q_drv <= usel; op_q_lba <= op_lba; op_done <= 1'b0; end
            if (op_q && op_idle) begin sp_req <= 1'b1; sp_op <= op_q_code; sp_drv <= op_q_drv; sp_lba <= op_q_lba; op_code_q <= op_q_code; op_q <= 1'b0; end
            if (sp_req && sp_ack) begin sp_req <= 1'b0; op_done <= 1'b1; end
        end
    end
    wire rd_ok = op_done && op_code_q == 2'd0;
    wire wr_ok = op_done && op_code_q == 2'd1;
    wire cm_ok = op_done && op_code_q == 2'd2;
    always_ff @(posedge clk) begin
        if (reset || op_cancel) begin pg_want <= 1'b0; pg_ok <= 1'b0; end
        else begin
            if (op_go && op_code == 2'd0) begin pg_want <= 1'b1; pg_ok <= 1'b0; end
            if (rd_ok) pg_ok <= 1'b1;
            if (fld == F_GAP3 || fld == F_GAP4B) pg_want <= 1'b0;
        end
    end

    // ================================================================ the controller (wd279x.sv and its four command machines)
    localparam A_COMMAND = 0, A_STATUS = 0, A_TRACK = 1, A_SECTOR = 2, A_DATA = 3;
    wire       MRn = ~reset;
    wire [1:0] A   = addr[1:0];
    logic [7:0] reg_cmd, reg_track, reg_sector, reg_data, status;
    logic       command_start;
    logic       INTRQ_ACK;
    logic       HLD;
    logic       DRQ_r;
    wire        INTRQ_I, INTRQ_II, INTRQ_III, INTRQ_IV;
    assign busy = command_start | status[0];
    wire [7:0] status_I, status_II, status_III, status_IV;
    assign status = status_I | status_II | status_III | status_IV;
    assign drq   = DRQ_r;
    assign intrq = INTRQ_I | INTRQ_II | INTRQ_III | INTRQ_IV;

    // Head load: stays loaded until 15 index pulses pass with no command or a type I command with h = 0 unloads it
    logic       last_INDEXn;
    logic [3:0] idle_index;
    logic       head_load_I, head_unload_I, head_load_II, head_load_III;
    always_ff @(posedge clk) begin
        last_INDEXn <= INDEXn;
        if (~MRn) begin
            HLD        <= 1'b0;
            idle_index <= '0;
        end else begin
            if (busy) idle_index <= '0;
            else if (HLD && last_INDEXn && !INDEXn) begin
                idle_index <= idle_index + 4'd1;
                if (idle_index == 4'd14) HLD <= 1'b0;
            end
            if (head_unload_I) HLD <= 1'b0;
            if (head_load_I || head_load_II || head_load_III) HLD <= 1'b1;
        end
    end

    always_comb begin
        INTRQ_ACK = 0;
        if (rd && wdcs && A == A_STATUS) INTRQ_ACK = 1;
    end
    logic [7:0] dout_r;
    always_comb begin
        dout_r = '1;
        if (rd && wdcs)
            case (A)
                A_DATA:   dout_r = reg_data;
                A_STATUS: dout_r = status;
                A_SECTOR: dout_r = reg_sector;
                A_TRACK:  dout_r = reg_track;
            endcase
    end
    assign d_from_wd17 = dout_r;

    logic last_rd, last_wr, write_rq, read_rq;
    always_ff @(posedge clk) begin last_rd <= rd; last_wr <= wr; end
    assign write_rq = wdcs && !last_wr && wr;
    assign read_rq  = wdcs && !last_rd && rd;

    always_ff @(posedge clk) begin
        command_start <= 0;
        if (~MRn) begin
            reg_cmd <= 8'h03;
            command_start <= 1;
        end else if (write_rq && A == A_COMMAND) begin
            if (!busy || din[7:4] == 4'hD) begin reg_cmd <= din; command_start <= 1; end
        end
    end
    logic [7:0] reg_track_out; logic reg_track_write;
    logic [7:0] reg_sector_out; logic reg_sector_write;
    logic [7:0] sector_out_III; logic sector_write_III;
    always_ff @(posedge clk) begin
        if (~MRn) reg_track <= 0;
        else begin
            if (write_rq && A == A_TRACK && !busy) reg_track <= din;
            if (reg_track_write) reg_track <= reg_track_out;
        end
    end
    always_ff @(posedge clk) begin
        if (~MRn) reg_sector <= 1;
        else begin
            if (write_rq && A == A_SECTOR && !busy) reg_sector <= din;
            if (reg_sector_write) reg_sector <= reg_sector_out;
            if (sector_write_III) reg_sector <= sector_out_III;
        end
    end
    logic       reg_data_write_I, drq_set_II, drq_set_III, data_write_III, enable_write_reg_data_II;
    logic [7:0] reg_data_out_I, data_out_III;
    always_ff @(posedge clk) begin
        if (~MRn) begin reg_data <= 0; DRQ_r <= 0; end
        else begin
            if (write_rq && A == A_DATA) begin reg_data <= din; DRQ_r <= 0; end
            if (read_rq && A == A_DATA) DRQ_r <= 0;
            if (command_start) DRQ_r <= 0;
            if (reg_data_write_I) reg_data <= reg_data_out_I;
            if (enable_write_reg_data_II && fdd_rx) begin reg_data <= b; DRQ_r <= 1; end
            if (data_write_III) begin reg_data <= data_out_III; DRQ_r <= 1; end
            if (drq_set_II || drq_set_III) DRQ_r <= 1;
        end
    end

    wire [7:0] track_now = reg_track_write ? reg_track_out : reg_track;
    logic       interrupt;
    logic [2:0] index_count;
    logic       last_index_c;
    wire        index_fall = last_index_c && !INDEXn;
    logic idx_clr_I, idx_clr_II, idx_clr_III;
    always_ff @(posedge clk) begin
        last_index_c <= INDEXn;
        if (idx_clr_I || idx_clr_II || idx_clr_III) index_count <= 3'd0;
        else if (index_fall) index_count <= index_count + 3'd1;
    end

    // ---------------------------------------------------------------- Type I
    typedef enum logic [2:0] {T1_IDLE, T1_STEP_A, T1_STEP_BC, T1_STEP_WAIT, T1_VERIFY, T1_VERIFY_II} t1_t;
    t1_t   t1;
    logic  reg_CRC_ERROR_I, reg_SEEK_ERROR, INTRQ_I_r;
    logic  [7:0] track_rq;
    logic  [4:0] wait_count_I;
    logic  SDIRn;
    assign INTRQ_I = INTRQ_I_r;
    assign sdir_in = !SDIRn;
    wire   busy_I = t1 != T1_IDLE;
    assign status_I = reg_cmd[7] ? 8'h00 : {READYn, ~WPROTn, HLD, reg_SEEK_ERROR, reg_CRC_ERROR_I, ~TRK00n, ~INDEXn, busy_I};
    always_ff @(posedge clk) begin
        reg_track_write <= 0;
        {head_load_I, head_unload_I} <= '0;
        step_go <= 0;
        idx_clr_I <= 0;
        if (~MRn || interrupt) begin
            SDIRn <= 1;
            reg_CRC_ERROR_I <= 0;
            reg_SEEK_ERROR <= 0;
            INTRQ_I_r <= 0;
            t1 <= T1_IDLE;
            reg_data_write_I <= 0;
        end else begin
            reg_data_write_I <= 0;
            if (INTRQ_ACK) INTRQ_I_r <= 0;
            case (t1)
                T1_IDLE: begin
                    if (command_start) begin
                        INTRQ_I_r <= 0;
                        if (!reg_cmd[7]) begin
                            reg_CRC_ERROR_I <= 0;
                            reg_SEEK_ERROR <= 0;
                            if (reg_cmd[3]) head_load_I   <= 1;
                            else            head_unload_I <= 1;
                            t1 <= T1_STEP_BC;
                            case (reg_cmd[6:5])
                                2'b00: begin
                                    if (!reg_cmd[4]) begin                       // RESTORE
                                        reg_track_out <= 8'hFF;
                                        track_rq      <= 0;
                                        reg_track_write <= 1;
                                        reg_data_out_I <= '0;
                                        reg_data_write_I <= 1;
                                    end else track_rq <= reg_data;               // SEEK
                                    t1 <= T1_STEP_A;
                                end
                                2'b01: begin                                     // Step
                                    if (SDIRn) begin track_rq <= reg_track + 8'd1; reg_track_out <= reg_track + 8'd1; end
                                    else       begin track_rq <= reg_track - 8'd1; reg_track_out <= reg_track - 8'd1; end
                                    reg_track_write <= reg_cmd[4];
                                end
                                2'b10: begin                                     // Step in
                                    SDIRn <= 1;
                                    track_rq <= reg_track + 8'd1; reg_track_out <= reg_track + 8'd1;
                                    reg_track_write <= reg_cmd[4];
                                end
                                2'b11: begin                                     // Step out
                                    SDIRn <= 0;
                                    track_rq <= reg_track - 8'd1; reg_track_out <= reg_track - 8'd1;
                                    reg_track_write <= reg_cmd[4];
                                end
                            endcase
                        end
                    end
                end
                T1_STEP_A: begin
                    t1 <= T1_STEP_BC;
                    if (track_now == track_rq) t1 <= T1_VERIFY;
                    else begin
                        if (track_rq > track_now) begin SDIRn <= 1; reg_track_out <= reg_track_out + 8'd1; end
                        else                      begin SDIRn <= 0; reg_track_out <= reg_track_out - 8'd1; end
                        reg_track_write <= 1;
                    end
                end
                T1_STEP_BC: begin
                    if (!SDIRn && !TRK00n) begin
                        reg_track_out <= 0;
                        reg_track_write <= 1;
                        t1 <= T1_VERIFY;
                    end else begin
                        t1 <= T1_STEP_WAIT;
                        step_go <= 1;
                        case (reg_cmd[1:0])
                            2'b00: wait_count_I <= 6;
                            2'b01: wait_count_I <= 12;
                            2'b10: wait_count_I <= 20;
                            2'b11: wait_count_I <= 30;
                        endcase
                    end
                end
                T1_STEP_WAIT: begin
                    if (t_ms) begin
                        if (wait_count_I == 0) begin
                            if (reg_cmd[7:5] == 3'b000) t1 <= T1_STEP_A; else t1 <= T1_VERIFY;
                        end else wait_count_I <= wait_count_I - 5'd1;
                    end
                end
                T1_VERIFY: begin
                    if (!reg_cmd[2]) begin t1 <= T1_IDLE; INTRQ_I_r <= 1; end
                    else begin head_load_I <= 1; wait_count_I <= 5'd30; t1 <= T1_VERIFY_II; idx_clr_I <= 1; end
                end
                T1_VERIFY_II: begin
                    if (wait_count_I != 0) begin
                        if (t_ms) begin wait_count_I <= wait_count_I - 5'd1; idx_clr_I <= 1; end
                    end else begin
                        if (index_count > 4) begin t1 <= T1_IDLE; INTRQ_I_r <= 1; reg_SEEK_ERROR <= 1; end
                        if (ev_idc && idc == track_now) begin t1 <= T1_IDLE; INTRQ_I_r <= 1; end   // the track register, not the target
                    end
                end
                default: ;
            endcase
        end
    end

    // ---------------------------------------------------------------- Type II
    typedef enum logic [4:0] {
        T2_IDLE, T2_PREPARE, T2_CHECK, T2_CHECK_II, T2_WAIT_DAM, T2_READ, T2_CRC_CHECK, T2_CMD_END,
        T2_WR_ALLOC, T2_WR_GAP, T2_WR_SYNC, T2_WR_MARK, T2_WR_DATA, T2_WR_CRC, T2_WR_END, T2_WR_COMMIT
    } t2_t;
    t2_t   t2;
    logic  reg_CRC_ERROR_II, reg_LOST_DATA_II, reg_RNF_II, reg_WPROT_II, reg_RECTYPE;
    logic  INTRQ_II_r;
    logic  [4:0] wait_count_II;
    logic  [1:0] crc_count;
    logic  [5:0] gap_cnt;
    logic  [3:0] sync_cnt;
    logic  [1:0] mark_cnt;
    logic  [9:0] wr_i;
    logic  [1:0] fin_cnt;
    logic        gap_sent;
    logic  [7:0] sector_II_out;
    logic        sector_II_write;
    logic        op_go_II, op_cancel_II; logic [1:0] op_code_II; logic [11:0] op_lba_II;
    logic        wr_we_II; logic [7:0] wr_wd_II; logic [8:0] wr_wa_II;
    assign INTRQ_II = INTRQ_II_r;
    assign reg_sector_out = sector_II_out;
    assign reg_sector_write = sector_II_write;
    assign enable_write_reg_data_II = t2 == T2_READ;
    assign status_II = reg_cmd[7:6] != 2'b10 ? 8'h00 : {READYn, reg_WPROT_II, reg_RECTYPE, reg_RNF_II, reg_CRC_ERROR_II, reg_LOST_DATA_II, DRQ_r, t2 != T2_IDLE};
    wire   id_match = idc == track_now && {4'd0, sec + 4'd1} == reg_sector && (reg_cmd[1] == 1'b0 || side == reg_cmd[3]);
    always_ff @(posedge clk) begin
        sector_II_write <= 0;
        {drq_set_II, head_load_II} <= '0;
        op_go_II <= 0; wr_we_II <= 0;
        idx_clr_II <= 0;
        if (~MRn || interrupt) begin
            t2 <= T2_IDLE;
            reg_CRC_ERROR_II <= 0; reg_LOST_DATA_II <= 0; reg_RNF_II <= 0; reg_WPROT_II <= 0; reg_RECTYPE <= 0;
            INTRQ_II_r <= 0;
            gap_sent <= 0;
            op_cancel_II <= 1;
        end else begin
            op_cancel_II <= 0;
            if (INTRQ_ACK) INTRQ_II_r <= 0;
            case (t2)
                T2_IDLE: begin
                    if (command_start) begin
                        INTRQ_II_r <= 0;
                        if (reg_cmd[7:6] == 2'b10) begin
                            reg_CRC_ERROR_II <= 0; reg_LOST_DATA_II <= 0; reg_RNF_II <= 0; reg_WPROT_II <= 0; reg_RECTYPE <= 0;
                            t2 <= T2_PREPARE;
                        end
                    end
                end
                T2_PREPARE: begin
                    if (READYn) begin t2 <= T2_IDLE; INTRQ_II_r <= 1; end
                    else begin head_load_II <= 1; t2 <= T2_CHECK; wait_count_II <= reg_cmd[2] ? 5'd30 : 5'd0; end
                end
                T2_CHECK:
                    if (wait_count_II > 0) begin
                        if (t_ms) wait_count_II <= wait_count_II - 5'd1;
                    end else begin
                        t2 <= T2_CHECK_II;
                        idx_clr_II <= 1;
                        if (reg_cmd[5] && !WPROTn) begin INTRQ_II_r <= 1; t2 <= T2_IDLE; reg_WPROT_II <= 1; end
                    end
                T2_CHECK_II: begin
                    if (index_count > 4) begin t2 <= T2_IDLE; INTRQ_II_r <= 1; reg_RNF_II <= 1; end
                    else if (ev_idc && id_match) begin
                        gap_cnt <= '0;
                        if (reg_cmd[5]) begin t2 <= T2_WR_ALLOC; op_go_II <= 1; op_code_II <= 2'd1; op_lba_II <= lba_sec; end
                        else            begin t2 <= T2_WAIT_DAM; op_go_II <= 1; op_code_II <= 2'd0; op_lba_II <= lba_sec; end
                    end
                end
                T2_WAIT_DAM: begin
                    if (ev_dam) begin reg_RECTYPE <= 0; t2 <= T2_READ; end            // the image keeps no deleted marks: FB
                    else if (!go) t2 <= T2_CHECK_II;
                end
                T2_READ: begin
                    if (rx_dat && DRQ_r) reg_LOST_DATA_II <= 1;
                    if (dat_last) begin t2 <= T2_CRC_CHECK; crc_count <= 2; end
                end
                T2_CRC_CHECK: begin
                    if (crc_count > 0) begin
                        if (rx_crc) crc_count <= crc_count - 2'd1;
                    end else begin
                        // the CRC of an image sector is the one the generator made: always good
                        if (reg_cmd[4]) begin sector_II_out <= reg_sector + 8'd1; sector_II_write <= 1; t2 <= T2_CHECK; end
                        else t2 <= T2_CMD_END;
                    end
                end
                T2_CMD_END:
                    if (!DRQ_r || reg_LOST_DATA_II) begin INTRQ_II_r <= 1; t2 <= T2_IDLE; end
                // ---- write: the page first, then the gap after the ID with the gate closed
                T2_WR_ALLOC: if (wr_ok) begin t2 <= T2_WR_GAP; gap_cnt <= '0; end
                T2_WR_GAP:
                    if (bt) begin
                        gap_cnt <= gap_cnt + 6'd1;
                        if (gap_cnt == 6'd1) drq_set_II <= 1;
                        if (gap_cnt == 6'd10 && DRQ_r) begin reg_LOST_DATA_II <= 1; INTRQ_II_r <= 1; t2 <= T2_IDLE; op_cancel_II <= 1; end
                        if (gap_cnt == 6'd21) begin sync_cnt <= 4'd12; mark_cnt <= 2'd3; t2 <= T2_WR_SYNC; end
                    end
                T2_WR_SYNC:
                    if (bt) begin
                        sync_cnt <= sync_cnt - 4'd1;
                        if (sync_cnt == 4'd1) t2 <= T2_WR_MARK;
                    end
                T2_WR_MARK:
                    if (bt) begin
                        if (mark_cnt != 2'd0) mark_cnt <= mark_cnt - 2'd1;
                        else begin t2 <= T2_WR_DATA; wr_i <= '0; end
                    end
                T2_WR_DATA:
                    if (bt) begin
                        wr_we_II <= 1; wr_wa_II <= wr_i[8:0];
                        if (DRQ_r) begin wr_wd_II <= 8'h00; reg_LOST_DATA_II <= 1; end
                        else wr_wd_II <= reg_data;
                        wr_i <= wr_i + 10'd1;
                        if (wr_i == 10'd511) t2 <= T2_WR_CRC;
                        else drq_set_II <= 1;
                    end
                T2_WR_CRC: if (bt) t2 <= T2_WR_END;
                T2_WR_END:
                    if (!gap_sent) begin
                        if (bt) begin gap_sent <= 1; fin_cnt <= 2'd2; end
                    end else if (bt) begin
                        if (fin_cnt == 2'd1) begin t2 <= T2_WR_COMMIT; op_go_II <= 1; op_code_II <= 2'd2; op_lba_II <= lba_sec; end
                        else fin_cnt <= fin_cnt - 2'd1;
                    end
                T2_WR_COMMIT:
                    if (cm_ok) begin
                        gap_sent <= 0;
                        if (reg_cmd[4]) begin sector_II_out <= reg_sector + 8'd1; sector_II_write <= 1; t2 <= T2_CHECK; end
                        else begin INTRQ_II_r <= 1; t2 <= T2_IDLE; end
                    end
                default: ;
            endcase
        end
    end

    // ---------------------------------------------------------------- Type III
    typedef enum logic [3:0] {
        T3_IDLE, T3_PREPARE, T3_DELAY, T3_RA_WAIT, T3_RA_SEND, T3_RA_END, T3_RT_WAIT, T3_RT_READ, T3_WT_WAIT, T3_WT_WRITE
    } t3_t;
    t3_t   t3;
    wire   is_III = reg_cmd[7:6] == 2'b11 && reg_cmd[5:4] != 2'b01;
    wire   cmd_ra = reg_cmd[5:4] == 2'b00;
    wire   cmd_rt = reg_cmd[5:4] == 2'b10;
    wire   cmd_wt = reg_cmd[5:4] == 2'b11;
    logic  reg_WPROT_III, reg_RNF_III, reg_CRC_ERROR_III, reg_LOST_DATA_III, INTRQ_III_r;
    logic  [4:0] wait_count_III;
    logic  [2:0] ra_idx;
    logic  ra_skip;
    logic  op_go_III; logic [1:0] op_code_III; logic [11:0] op_lba_III;
    logic  op_cancel_III;
    logic  wt_we; logic [8:0] wt_wa; logic [7:0] wt_wd;
    assign INTRQ_III = INTRQ_III_r;
    assign status_III = !is_III ? 8'h00 : {READYn, reg_WPROT_III, 1'b0, reg_RNF_III, reg_CRC_ERROR_III, reg_LOST_DATA_III, DRQ_r, t3 != T3_IDLE};
    wire   index_edge = index_fall;
    wire [7:0] ra_byte = ra_idx == 3'd1 ? id_h : ra_idx == 3'd2 ? id_r : ra_idx == 3'd3 ? id_n : ra_idx == 3'd4 ? id_crc[15:8] : id_crc[7:0];

    // Write Track: the stream of the CPU's bytes, one per byte time, parsed as receive.sv does (MFM: F5 = A1 mark, F6 = C2, F7 = the CRC)
    typedef enum logic [1:0] {W_IDLE, W_ID, W_DATA} wp_t;
    wp_t         wp;
    logic        wt_after_a1, wt_skip, wt_slot_ok;
    logic  [9:0] wt_cnt;
    logic  [7:0] wt_id_r;
    logic  [3:0] wt_slot;
    logic        wt_tx;
    logic  [7:0] wt_byte;
    logic        wt_lost;
    wire   wt_f7 = wt_byte == 8'hF7 && !wt_lost;
    wire   wt_f5 = wt_byte == 8'hF5 && !wt_lost;
    always_ff @(posedge clk) begin
        {drq_set_III, data_write_III, sector_write_III} <= '0;
        head_load_III <= 0;
        op_go_III <= 0; wt_we <= 0; wt_tx <= 0;
        idx_clr_III <= 0;
        if (~MRn || interrupt) begin
            t3 <= T3_IDLE;
            reg_WPROT_III <= 0; reg_RNF_III <= 0; reg_CRC_ERROR_III <= 0; reg_LOST_DATA_III <= 0;
            INTRQ_III_r <= 0;
            wp <= W_IDLE; wt_after_a1 <= 0; wt_skip <= 0;
            op_cancel_III <= 1;
        end else begin
            op_cancel_III <= 0;
            if (INTRQ_ACK) INTRQ_III_r <= 0;
            case (t3)
                T3_IDLE:
                    if (command_start && is_III) begin
                        INTRQ_III_r <= 0;
                        reg_WPROT_III <= 0; reg_RNF_III <= 0; reg_CRC_ERROR_III <= 0; reg_LOST_DATA_III <= 0;
                        t3 <= T3_PREPARE;
                    end
                T3_PREPARE:
                    if (READYn) begin INTRQ_III_r <= 1; t3 <= T3_IDLE; end
                    else begin head_load_III <= 1; wait_count_III <= reg_cmd[2] ? 5'd30 : 5'd0; t3 <= T3_DELAY; end
                T3_DELAY:
                    if (wait_count_III != 5'd0) begin
                        if (t_ms) wait_count_III <= wait_count_III - 5'd1;
                    end else begin
                        idx_clr_III <= 1;
                        if (cmd_ra) t3 <= T3_RA_WAIT;
                        if (cmd_rt) t3 <= T3_RT_WAIT;
                        if (cmd_wt) begin
                            if (!WPROTn) begin reg_WPROT_III <= 1; INTRQ_III_r <= 1; t3 <= T3_IDLE; end
                            else begin drq_set_III <= 1; t3 <= T3_WT_WAIT; end
                        end
                    end
                // --- Read Address
                T3_RA_WAIT:
                    if (index_count > 3'd4) begin reg_RNF_III <= 1; INTRQ_III_r <= 1; t3 <= T3_IDLE; end
                    else if (ev_idc) begin
                        reg_CRC_ERROR_III <= 0;
                        sector_out_III <= idc; sector_write_III <= 1;
                        data_out_III <= idc; data_write_III <= 1;
                        ra_idx <= 3'd1; ra_skip <= 1'b1;
                        t3 <= T3_RA_SEND;
                    end
                T3_RA_SEND:
                    if (bt && ra_skip) ra_skip <= 1'b0;
                    else if (bt) begin
                        if (ra_idx < 3'd6) begin
                            if (DRQ_r) reg_LOST_DATA_III <= 1;
                            data_out_III <= ra_byte; data_write_III <= 1;
                            ra_idx <= ra_idx + 3'd1;
                        end else t3 <= T3_RA_END;
                    end
                T3_RA_END:
                    if (!DRQ_r || reg_LOST_DATA_III) begin INTRQ_III_r <= 1; t3 <= T3_IDLE; end
                // --- Read Track: every byte from index to index; a sector is asked for at its ID
                T3_RT_WAIT: if (index_edge) t3 <= T3_RT_READ;
                T3_RT_READ: begin
                    if (index_edge) begin INTRQ_III_r <= 1; t3 <= T3_IDLE; end
                    else if (fdd_rx) begin
                        if (DRQ_r) reg_LOST_DATA_III <= 1;
                        data_out_III <= b; data_write_III <= 1;
                    end
                    if (ev_idc) begin op_go_III <= 1; op_code_III <= 2'd0; op_lba_III <= lba_sec; end
                end
                // --- Write Track
                T3_WT_WAIT:
                    if (index_edge) begin
                        if (DRQ_r) begin reg_LOST_DATA_III <= 1; INTRQ_III_r <= 1; t3 <= T3_IDLE; end
                        else begin wp <= W_IDLE; wt_after_a1 <= 0; wt_skip <= 0; t3 <= T3_WT_WRITE; end
                    end
                T3_WT_WRITE: begin
                    if (index_edge) begin INTRQ_III_r <= 1; t3 <= T3_IDLE; op_cancel_III <= 1; end
                    else if (bt) begin
                        if (wt_skip) wt_skip <= 0;                                       // the second byte time of an F7 (the CRC)
                        else begin
                            drq_set_III <= 1;
                            wt_tx <= 1;
                            if (DRQ_r) begin wt_byte <= 8'h00; reg_LOST_DATA_III <= 1; wt_lost <= 1; end
                            else begin wt_byte <= reg_data; wt_lost <= 0; end
                        end
                    end
                end
                default: t3 <= T3_IDLE;
            endcase
            // the stream parser, one clock after the byte is taken (wt_byte, wt_lost, wt_tx valid)
            if (t3 == T3_WT_WRITE && wt_tx) begin
                if (wt_f7) wt_skip <= 1;
                wt_after_a1 <= wt_f5;
                case (wp)
                    W_IDLE: if (!wt_f5 && !wt_f7 && wt_after_a1 && !wt_lost) begin
                        if (wt_byte == 8'hFE) begin wp <= W_ID; wt_cnt <= '0; end
                        else if (wt_byte == 8'hFB || wt_byte == 8'hF8) begin
                            wp <= W_DATA; wt_cnt <= '0;
                            wt_slot_ok <= valid && wr_ok && {1'b0, wt_slot} < spt;
                        end
                    end
                    W_ID: begin
                        if (wt_f7) begin
                            // C H R N then the CRC: complete with exactly four bytes before it
                            if (wt_cnt == 10'd4 && wt_id_r != 8'd0 && wt_id_r <= {3'd0, spt}) begin
                                wt_slot <= wt_id_r[3:0] - 4'd1;
                                op_go_III <= 1; op_code_III <= 2'd1; op_lba_III <= lba_base + {8'd0, wt_id_r[3:0] - 4'd1};
                            end
                            wp <= W_IDLE;
                        end else begin
                            if (wt_cnt == 10'd2) wt_id_r <= wt_byte;
                            wt_cnt <= wt_cnt + 10'd1;
                        end
                    end
                    W_DATA: begin
                        if (wt_f7) begin
                            if (wt_cnt == 10'd512 && wt_slot_ok) begin op_go_III <= 1; op_code_III <= 2'd2; op_lba_III <= lba_base + {8'd0, wt_slot}; end
                            wp <= W_IDLE;
                        end else begin
                            if (wt_cnt < 10'd512 && wt_slot_ok) begin wt_we <= 1; wt_wa <= wt_cnt[8:0]; wt_wd <= wt_byte; end
                            wt_cnt <= wt_cnt + 10'd1;
                        end
                    end
                    default: wp <= W_IDLE;
                endcase
            end
        end
    end

    // ---------------------------------------------------------------- Type IV (Force Interrupt)
    logic INTRQ_IV_r, last_READY;
    assign INTRQ_IV = INTRQ_IV_r;
    assign status_IV = reg_cmd[7:4] != 4'hD ? 8'h00 : {READYn, ~WPROTn, HLD, 1'b0, 1'b0, ~TRK00n, ~INDEXn, 1'b0};
    always_ff @(posedge clk) begin
        last_READY <= READYn;
        interrupt <= 0;
        if (~MRn) INTRQ_IV_r <= 0;
        else begin
            if (command_start) INTRQ_IV_r <= 0;
            if (INTRQ_ACK) INTRQ_IV_r <= 0;
            if (reg_cmd[7:4] == 4'hD) begin
                if (command_start) begin INTRQ_IV_r <= reg_cmd[3]; interrupt <= 1; end
                if (reg_cmd[0] && !READYn && last_READY) INTRQ_IV_r <= 1;
                if (reg_cmd[1] && READYn && !last_READY) INTRQ_IV_r <= 1;
                if (reg_cmd[2] && !INDEXn) INTRQ_IV_r <= 1;
            end
        end
    end

    // the machines share the port
    assign op_go     = op_go_II | op_go_III;
    assign op_code   = op_go_II ? op_code_II : op_code_III;
    assign op_lba    = op_go_II ? op_lba_II : op_lba_III;
    assign op_cancel = op_cancel_II | op_cancel_III;
    assign sp_we     = wr_we_II | wt_we;
    assign sp_wa     = wr_we_II ? wr_wa_II : wt_wa;
    assign sp_wd     = wr_we_II ? wr_wd_II : wt_wd;
endmodule
