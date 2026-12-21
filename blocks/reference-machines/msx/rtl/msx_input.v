// SPDX-License-Identifier: GPL-3.0-or-later
// The joysticks and the mouse of the MSX core (docs/specs/msx-architecture.md 9.1 row 6, 9.2 WP3c / WP16, P11, the MOUSE registers of 9.5): msx_top's joy_a /
// joy_b (MiSTer's joystick word) and ps2_mouse (the PS/2 packet with a toggle), on msx_clk, from what the base brings:
//   - the host's joystick lines c64_joy1 / c64_joy2 (the C64 Ultimate's two DB9 ports, the USB keyboard as a joystick, and a USB pad of a menu record's
//     `[pad] output = "joystick"`, which the base merges into them: app_input.v ORs the physical and the application's lines), {fire, right, left, down, up};
//   - the pad words of the base's `[pad]` in register mode (coreapp/src/pad.h PAD_OUT_REGS: a 16 bit word a player, low byte first), at 0B8 / 0B9 and 0BA / 0BB:
//     the register mode carries a second trigger, which the joystick lines cannot (MSX has two triggers a port, a joystick line only one fire);
//   - the USB mouse of the base's `[mouse]` sink (coreapp/src/mousesink.h, kind "counters"): one write of the button byte when a button changed, DX, then DY,
//     whose write sends the pair (the pair is a clamped step, +-127 every 2 ms).
// Weighed against an input of our own: nothing here reads USB; the base turns reports into registers and lines, this file only puts them on the machine's
// words. Prior art: cores/amiga/rtl/trx/amiga_input.v (the joystick merge, the mouse toggle), vendored peripheral/ps2mouse.sv (what the machine reads).
//
// Registers (offsets from 0x101A0000; msx_regs.v's `ms` bus forwards 0B4-0B7 today, and 0B8-0BB once the integrator widens it, as `we`, `re`, `addr` = fw_addr[3:0], `wdata`; reads give the last written value):
//   0B4 MOUSE_BTN  b0 left, b1 right, b2 middle (the sink's order); sends a packet with the new buttons (no motion)
//   0B5 MOUSE_DX   signed 8 bit, the x step of the next pair (to the right is positive: the USB driver's)
//   0B6 MOUSE_DY   signed 8 bit, the y step (down is positive: the USB driver's); this write adds the pair to the pending motion
//   0B7            unused
//   0B8 / 0B9      pad word, player 1 (port A): b0 up, b1 down, b2 left, b3 right, b4 trigger A, b5 trigger B; b15:6 unused
//   0BA / 0BB      pad word, player 2 (port B)
// The PS/2 packet is built here: ps2_mouse[7:0] = {0, 0, y sign, x sign, 1, middle, right, left}, [15:8] x, [23:16] y (up is positive: PS/2's, the USB step
// negated), [24] the toggle. Motion that arrives while a packet is on its way, or while msx_clk is stopped, adds up (+-2047) and goes in the next packet
// (+-255 a packet, the 9 bit value the vendored ps2mouse takes: its x is {sign, [15:8]}), so none is lost.
//
// Ports: joy_a (MSX port 1) is the host's joystick port 1 and the pad of player 1, joy_b (port 2) port 2 and player 2; the machine's own swap (status
// bit 13, "Joysticks swap") moves them. Unused in this file: nothing; the mouse port the packet goes to (status [95:96]) is the machine's.
// Polarity: the machine takes joy[i] as MiSTer's word, 1 = pressed: {B, A, up, down, left, right} = joy[5:0] with joy[0] right ... joy[3] up
// (vendored msx.sv:61-64, psg.sv).
//
// Clocks and crossings:
//   cpu_clk -> clk   the mouse packet: payload in cpu_clk registers, set two clocks before the toggle `m_tgl`, held until `m_ack` returns; m_tgl through three
//                    flops on clk, the packet is copied into ps2_mouse when it moves; the pad words: two flops a bit (each bit is independent: a state, not an event).
//   clk -> cpu_clk   m_ack, a toggle, two flops.
//   host -> clk      c64_joy1 / c64_joy2 (the C64's clock, slow bits): two flops a bit.
// msx.xdc's group makes msx_free (= msx_clk) asynchronous to every other clock.
`timescale 1ns / 1ps
module msx_input (
    // ---- cpu_clk: the register window
    input  wire         cpu_clk,
    input  wire         cpu_rst,
    input  wire         we,                         // a write of 0B4-0BB
    input  wire [3:0]   addr,                       // its low 4 bits: 4 .. B
    input  wire [7:0]   wdata,
    input  wire         re,                         // a read: rdata is registered at this clock (the integrator's `ms` bus, no ack)
    output reg  [7:0]   rdata = 8'd0,           // what the last write left: BTN, DX, the pending DY (negated), the pad bytes; other offsets 0
    // ---- host lines (quasi static)
    input  wire [4:0]   c64_joy1,                   // {fire, right, left, down, up}, 1 = pressed
    input  wire [4:0]   c64_joy2,
    // ---- clk (msx_clk): the machine
    input  wire         clk,
    output reg  [5:0]   joy_a = 6'd0,
    output reg  [5:0]   joy_b = 6'd0,
    output reg  [24:0]  ps2_mouse = 25'd0
);
    // ================================================================== cpu_clk: the registers and the packet's sender
    reg  [2:0]  m_btn = 3'd0;
    reg  signed [7:0] m_dx = 8'sd0;
    reg  signed [11:0] a_dx = 12'sd0, a_dy = 12'sd0;       // motion that has not gone out
    reg         dirty = 1'b0;
    reg  [15:0] pad1 = 16'd0, pad2 = 16'd0;
    reg  [23:0] pkt = 24'd0;
    reg         m_tgl = 1'b0;
    reg  [1:0]  go = 2'd0;
    wire        m_ack;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ack_s = 2'b00;
    wire        idle = (ack_s[1] == m_tgl) && (go == 2'd0);

    function signed [11:0] sat12(input signed [12:0] v);
        sat12 = (v > 13'sd2047) ? 12'sd2047 : (v < -13'sd2047) ? -12'sd2047 : v[11:0];
    endfunction
    wire signed [8:0] cx = (a_dx > 12'sd255) ? 9'sd255 : (a_dx < -12'sd255) ? -9'sd255 : a_dx[8:0];
    wire signed [8:0] cy = (a_dy > 12'sd255) ? 9'sd255 : (a_dy < -12'sd255) ? -9'sd255 : a_dy[8:0];

    always @(posedge cpu_clk) begin
        ack_s <= {ack_s[0], m_ack};
        if (go != 2'd0) begin
            go <= go - 2'd1;
            if (go == 2'd1) m_tgl <= ~m_tgl;                // the payload has been stable for two clocks
        end
        if (re) begin
            case (addr)
            4'h4: rdata <= {5'd0, m_btn};
            4'h5: rdata <= m_dx;
            4'h6: rdata <= a_dy[7:0];
            4'h8: rdata <= pad1[7:0];
            4'h9: rdata <= pad1[15:8];
            4'hA: rdata <= pad2[7:0];
            4'hB: rdata <= pad2[15:8];
            default: rdata <= 8'd0;
            endcase
        end
        if (we) begin
            case (addr)
            4'h4: begin m_btn <= wdata[2:0]; dirty <= 1'b1; end
            4'h5: m_dx <= $signed(wdata);
            4'h6: begin                                      // the pair: x as it is, y negated (PS/2: up is positive)
                a_dx <= sat12($signed({a_dx[11], a_dx}) + $signed({{5{m_dx[7]}}, m_dx}));
                a_dy <= sat12($signed({a_dy[11], a_dy}) - $signed({{5{wdata[7]}}, wdata}));
                dirty <= 1'b1;
            end
            4'h8: pad1[7:0] <= wdata;
            4'h9: pad1[15:8] <= wdata;
            4'hA: pad2[7:0] <= wdata;
            4'hB: pad2[15:8] <= wdata;
            default: ;
            endcase
        end
        if (dirty && idle && !we) begin                 // a write of this clock is in the next packet
            pkt <= {cy[7:0], cx[7:0], 2'b00, cy[8], cx[8], 1'b1, m_btn[2], m_btn[1], m_btn[0]};
            a_dx <= a_dx - $signed({{3{cx[8]}}, cx});
            a_dy <= a_dy - $signed({{3{cy[8]}}, cy});
            dirty <= 1'b0;
            go <= 2'd2;
        end
        if (cpu_rst) begin
            m_btn <= 3'd0; a_dx <= 12'sd0; a_dy <= 12'sd0; dirty <= 1'b0; go <= 2'd0;
            pad1 <= 16'd0; pad2 <= 16'd0;
        end
    end

    // ================================================================== clk: the machine's words
    (* ASYNC_REG = "TRUE" *) reg [2:0] t_s = 3'b000;
    reg  m_ack_r = 1'b0;
    assign m_ack = m_ack_r;
    (* ASYNC_REG = "TRUE" *) reg [4:0]  h1_a = 5'd0, h1_b = 5'd0, h2_a = 5'd0, h2_b = 5'd0;
    (* ASYNC_REG = "TRUE" *) reg [5:0]  p1_a = 6'd0, p1_b = 6'd0, p2_a = 6'd0, p2_b = 6'd0;
    always @(posedge clk) begin
        t_s <= {t_s[1:0], m_tgl};
        if (t_s[2] != t_s[1]) begin
            ps2_mouse <= {~ps2_mouse[24], pkt};
            m_ack_r <= ~m_ack_r;
        end
        h1_a <= c64_joy1; h1_b <= h1_a;
        h2_a <= c64_joy2; h2_b <= h2_a;
        p1_a <= pad1[5:0]; p1_b <= p1_a;
        p2_a <= pad2[5:0]; p2_b <= p2_a;
        // MiSTer's word: [0] right, [1] left, [2] down, [3] up, [4] trigger A, [5] trigger B
        joy_a <= {p1_b[5], h1_b[4] | p1_b[4], h1_b[0] | p1_b[0], h1_b[1] | p1_b[1], h1_b[2] | p1_b[2], h1_b[3] | p1_b[3]};
        joy_b <= {p2_b[5], h2_b[4] | p2_b[4], h2_b[0] | p2_b[0], h2_b[1] | p2_b[1], h2_b[2] | p2_b[2], h2_b[3] | p2_b[3]};
    end
endmodule
