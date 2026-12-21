// SPDX-License-Identifier: GPL-3.0-or-later
// Replaces vendor rtl/peripheral/keyboard.sv (stays vendored unchanged, not compiled)
// The MSX keyboard matrix, set and cleared by the app. Replaces MSX_MiSTer's rtl/peripheral/keyboard.sv (GPL-3.0-or-later, Copyright (c) 2024 Molekula:
// PS/2 events -> matrix, by position or by character, with the PC layout ROM and the machine's character table, 521 LUT and four block RAMs); this
// module has the same ports, so ppi.sv and msx_system.sv are unchanged. What decides which cell goes down is app/lib/msxkbd.cc (the C64 keyboard,
// typing by character) and the base's [rawkeys] record of app/desc.toml (the USB keyboard); the gateware keeps the 16 x 8 matrix.
//
// ps2_key is the KEY register of the register window (docs/specs/msx-architecture.md 9.5): bit 10 is the event (it toggles, as hps_io's), and with the
// toggle the bits [9:0] hold
//   [9]    1 key down, 0 key up
//   [8:7]  0 (reserved: an event with another value is ignored)
//   [6:0]  {row[3:0], col[2:0]} of the cell; 7'h7F is no cell: a key down on it toggles `pause` (the PC's Pause key)
// RAWKEY's {release, code} becomes {~release, 2'b00, code}.
// `reset` clears only `pause`, as MiSTer's does; the matrix is the app's (it releases its keys at a menu and at a new machine). `layout`, `upload_memory`
// and `kana` are unused: the app owns the layout, the tables and the KANA LED (STATUS b5).
module keyboard
(
   input                  clk,
   input                  reset,
   input           [10:0] ps2_key,
   input            [3:0] layout,
   input            [3:0] kb_row,
   output logic     [7:0] kb_data,
   input MSX::kb_memory_t upload_memory,
   output logic           pause = 1'b0,
   input                  kana
);

logic [10:0] old_key = 11'd0;
logic  [7:0] row_q [16] = '{default:8'hFF};   // a clear bit is a key down, as the PPI reads it

wire ev       = old_key[10] != ps2_key[10];
wire reserved = ps2_key[8:7] != 2'b00;
wire is_pause = ps2_key[6:0] == 7'h7F;

always_ff @(posedge clk) begin
   old_key <= ps2_key;
   if (reset)
      pause <= 1'b0;
   else if (ev && !reserved && is_pause && ps2_key[9])
      pause <= ~pause;
   if (ev && !reserved && !is_pause)
      row_q[ps2_key[6:3]][ps2_key[2:0]] <= ~ps2_key[9];
end

assign kb_data = row_q[kb_row];

endmodule
