// T269: the VC-20 core's own copy of cores/c64u/pot_port.v (T164 3a: copies, not links; its key covers cores/vc20 only).
// T269 D3, D5, D6: the POT lines of the joystick ports for the 8-bit C= cores (c128, c64scpu, vc20). Two modules:
//
//   pot_port   in the machine's clock: which comparator a pot input of the machine sees (the port CIA 1 selects), the USB mouse's
//              generator in place of port 1's comparators (SID cores), or the VC-20's own 512-cycle measurement (the 6561 model has none)
//   pot_pins   in the clock of the POT_PINS register: PADDLE_DIS and PADDLE_ADJ, driven per phase as POT_PINS says
//
// The board (host/pins.xdc, T175): four comparator inputs PADDLE_CMP[3:0] = X1, Y1, X2, Y2 (idle 1, a line pulled to ground 0) and the two
// outputs PADDLE_DIS and PADDLE_ADJ, shared by both ports. The only measured setting that pulled the pot lines low is DIS low + ADJ high
// (T175, docs/todo/T175.md 2026-11-15), so POT_PINS holds a level and an enable for each pin and each phase, and a .cor re-pack (the core's
// TOML reset_write) changes them without a Vivado run.

// pot_port: VC20 = 0, a SID core. The SID counts and loads its POT registers itself (sid_pot.sv); this module gives it the pot inputs.
//   charged[0] (POT X) = btn[0] | sel1 & (mode ? generator X : cmp[0]) | sel2 & cmp[2], charged[1] (POT Y) the same with btn[1], cmp[1], cmp[3].
//   The generator (POT_MODE b0, the USB mouse as a 1351 on port 1): g = 0 while dis_i (the SID's discharge phase), then +1 at every cyc;
//   charged = g > value. sid_pot.sv takes the strobe two clocks after cyc (sid_api start, voice_cycle 1) and loads its 8-bit count P when
//   charged: g is P + 1 then, so the SID loads exactly `value` (P = value is the first count with P + 1 > value); value 0xFF never charges
//   and the SID's own count end loads 0xFF. POT_X1 / POT_Y1 come from another clock: they are taken during the discharge phase only, so a
//   value never changes while the SID counts.
// pot_port: VC20 = 1. The same phases with a counter of its own: c[8:0] +1 at every cyc, discharge while c[8], in the count phase the value
//   register of an input loads c[7:0] at the first cyc whose comparator says charged (sel1 & cmp), or 0xFF at the count's end (as sid_pot.sv
//   does). potx / poty are the 6561's $9008 / $9009 inputs. No generator (no 1351 software on the VIC-20, D5).
module pot_port #(
    parameter VC20 = 0
) (
    input  wire       clk,
    input  wire       cyc,          // one clk per machine cycle (the SID's phi2_n strobe; the VC-20's phi2 edge)
    input  wire       dis_i,        // VC20 = 0: the SID's discharge phase (c64_redip_sid_pot pot_dis), in clk
    input  wire       sel1,         // port 1 is switched to the pot inputs (CIA 1 PA6, or the line is an input)
    input  wire       sel2,         // port 2 (CIA 1 PA7)
    input  wire [3:0] cmp,          // the comparators X1 Y1 X2 Y2, synchronised to clk; 1 = the line is above the threshold
    input  wire [1:0] btn,          // {Y, X}: a source that pulls the line itself (a USB pad's second and third button), 1 = charged
    input  wire       mode,         // POT_MODE b0, other clock (quasi-static)
    input  wire [7:0] x1,           // POT_X1, other clock
    input  wire [7:0] y1,           // POT_Y1, other clock
    output wire [1:0] charged,      // {Y, X} to the SID's pot inputs (VC20 = 0)
    output wire       dis,          // the discharge phase, for pot_pins
    output reg  [7:0] potx = 8'hFF, // VC20 = 1: the measured values
    output reg  [7:0] poty = 8'hFF
);
generate if (VC20 == 0) begin : sid
    (* ASYNC_REG = "TRUE" *) reg [16:0] ov_s1 = 17'd0;
    (* ASYNC_REG = "TRUE" *) reg        mode_s = 1'b0;
    reg  [7:0] vx = 8'hFF, vy = 8'hFF;
    reg  [7:0] g = 8'd0;
    always @(posedge clk) begin
        ov_s1  <= {mode, y1, x1};
        mode_s <= ov_s1[16];
        if (dis_i) begin
            vx <= ov_s1[7:0];
            vy <= ov_s1[15:8];
        end
        if (cyc)
            g <= dis_i ? 8'd0 : (g == 8'hFF ? g : g + 8'd1);
    end
    wire gx = g > vx;
    wire gy = g > vy;
    assign charged[0] = btn[0] || (sel1 && (mode_s ? gx : cmp[0])) || (sel2 && cmp[2]);
    assign charged[1] = btn[1] || (sel1 && (mode_s ? gy : cmp[1])) || (sel2 && cmp[3]);
    assign dis = dis_i;
    always @(posedge clk) begin
        potx <= 8'hFF;
        poty <= 8'hFF;
    end
end else begin : vic
    reg [8:0] c = 9'd0;
    reg [1:0] det = 2'b00;
    always @(posedge clk) begin
        if (cyc) begin
            c <= c + 9'd1;
            if (c[8]) begin
                det <= 2'b00;
            end else begin
                if (!det[0] && ((sel1 && cmp[0]) || btn[0] || c[7:0] == 8'hFF)) begin
                    det[0] <= 1'b1;
                    potx   <= c[7:0];
                end
                if (!det[1] && ((sel1 && cmp[1]) || btn[1] || c[7:0] == 8'hFF)) begin
                    det[1] <= 1'b1;
                    poty   <= c[7:0];
                end
            end
        end
    end
    assign charged = 2'b00;
    assign dis = c[8];
end endgenerate
endmodule

// pot_pins: POT_PINS = b0 DIS driven, b1 DIS level, b2 ADJ driven, b3 ADJ level in the discharge phase; b4-b7 the same in the count phase.
// Reset 0: both pins released in both phases (as before T269). The phase comes from the machine's clock through two flip-flops.
module pot_pins (
    input  wire       clk,          // the clock of `pins`
    input  wire       dis,          // the discharge phase (pot_port dis, another clock)
    input  wire [7:0] pins,         // POT_PINS
    output reg        dis_o = 1'b0,
    output reg        dis_en = 1'b0,
    output reg        adj_o = 1'b0,
    output reg        adj_en = 1'b0
);
    (* ASYNC_REG = "TRUE" *) reg [1:0] d_s = 2'b00;
    always @(posedge clk) begin
        d_s <= {d_s[0], dis};
        {adj_o, adj_en, dis_o, dis_en} <= d_s[1] ? pins[3:0] : pins[7:4];
    end
endmodule
