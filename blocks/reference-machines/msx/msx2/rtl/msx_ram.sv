// SPDX-License-Identifier: GPL-3.0-or-later
// The RAM modules of MSX_MiSTer's rtl/peripheral/bram.vhd (an Altera altsyncram wrapper, not vendored), written to be inferred as block RAM.
// Names, generics and ports are those of the instances in the vendored tree (nvram.sv:156, system_memory.sv:214, keyboard.sv:73-92,
// msx_system.sv:385-400, track_buffer.sv:143). `mem_name` names a RAM for Altera's in-system editor and has no use here.
//
// Read, spram: the address is registered at the clock edge and the memory is read behind that register (altsyncram without an output register);
// dpram: the output register of each port is written in the same clock, which is the same one-clock latency.
// A read after a write of the same address gives the new data (WRITE_FIRST); a read of the other port at the same address during a write is
// not defined, as in altsyncram. spram has one write port, dpram two (one per port, each its own data, enable and process), which is true
// dual port, so at most 36 bits a port at any depth (docs/upstream skill c64u-gateware, section 3).
//
// Initial contents: zero, or the file of `mem_init_file`. Upstream names Altera .mif files; the build reads $readmemh files made from them by
// app/tools/mif2mem.py (rtl/gen/kbd.mem, kbd_pc.mem, regenerated and compared by sim/lint.sh). The path is relative to the working directory of
// Vivado (stage/host, where `../cores/msx2/` is this core) and of the l2 bench; MSX_KBD_MEM and MSX_KBD_PC_MEM override it. A file name that is
// not in the list below instantiates a module that does not exist, so a new `mem_init_file` stops the build instead of reading nothing.
`ifndef MSX_KBD_MEM
`define MSX_KBD_MEM "../cores/msx2/rtl/gen/kbd.mem"
`endif
`ifndef MSX_KBD_PC_MEM
`define MSX_KBD_PC_MEM "../cores/msx2/rtl/gen/kbd_pc.mem"
`endif

module spram #(
    parameter int    addr_width    = 8,
    parameter int    data_width    = 8,
    parameter string mem_name      = "NONE",
    parameter string mem_init_file = ""
) (
    input                          clock,
    input      [addr_width-1:0]    address,
    input      [data_width-1:0]    data,
    input                          wren,
    output     [data_width-1:0]    q
);
    logic [data_width-1:0] mem [0:(1 << addr_width) - 1];
    logic [addr_width-1:0] raddr;

    generate
        if (mem_init_file == "kbd.mif") begin : g_init
            initial $readmemh(`MSX_KBD_MEM, mem);
        end else if (mem_init_file == "kbd_pc.mif") begin : g_init
            initial $readmemh(`MSX_KBD_PC_MEM, mem);
        end else if (mem_init_file == "") begin : g_init
            initial for (int k = 0; k < (1 << addr_width); k++) mem[k] = '0;
        end else begin : g_init
            msx_ram_unknown_mem_init_file unknown_mem_init_file ();
        end
    endgenerate

    always_ff @(posedge clock) begin
        if (wren) mem[address] <= data;
        raddr <= address;
    end
    assign q = mem[raddr];
endmodule

module dpram #(
    parameter int    addr_width    = 8,
    parameter int    data_width    = 8,
    parameter string mem_name      = "NONE",
    parameter string mem_init_file = ""
) (
    input                          clock,
    input      [addr_width-1:0]    address_a,
    input      [data_width-1:0]    data_a,
    input                          wren_a,
    output reg [data_width-1:0]    q_a,
    input      [addr_width-1:0]    address_b,
    input      [data_width-1:0]    data_b,
    input                          wren_b,
    output reg [data_width-1:0]    q_b
);
    logic [data_width-1:0] mem [0:(1 << addr_width) - 1];

    generate
        if (mem_init_file == "") begin : g_init
            initial for (int k = 0; k < (1 << addr_width); k++) mem[k] = '0;
        end else begin : g_init
            msx_ram_unknown_mem_init_file unknown_mem_init_file ();
        end
    endgenerate

    // one process a port, the output register written with the write data in a write cycle (WRITE_FIRST): the form Vivado reads as a true dual port
    // RAM template (the vendored matsushita.sv:117-130 and rtc.sv ram_v are recognised in the run log). Both ports in one process, with the read
    // behind a registered address, was not: Vivado dissolved it into registers (run 50212652166: track_dpram 190k LUT, nvram buffer 8.9k LUT).
    always @(posedge clock) begin
        if (wren_a) begin
            mem[address_a] <= data_a;
            q_a            <= data_a;
        end else q_a <= mem[address_a];
    end
    always @(posedge clock) begin
        if (wren_b) begin
            mem[address_b] <= data_b;
            q_b            <= data_b;
        end else q_b <= mem[address_b];
    end
endmodule
