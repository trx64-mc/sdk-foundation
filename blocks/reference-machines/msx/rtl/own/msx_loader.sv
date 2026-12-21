// SPDX-License-Identifier: GPL-3.0-or-later
// Replaces vendor rtl/memory_upload.sv (stays vendored unchanged, not compiled: only the benches and MSX_UPSTREAM_LOADER build it)
// msx_loader: the tables of the machine, written by the app (docs/specs/msx-architecture.md 6.5.3 R1, 9.5). It replaces MSX_MiSTer's memory_upload (vendor/msx_mister/rtl/memory_upload.sv,
// GPL-3.0-or-later, Copyright (c) 2023-2026 Molekula), which stays vendored unchanged and is built only behind MSX_UPSTREAM_LOADER. memory_upload walked the machine pack, the firmware pack and
// vampier.db in DDR3 at load time and held the result in these tables; the app (app/lib/msxload.cc) does that walk now and writes the result through the loader page. This file holds the
// tables, the live part of the firmware switch and the reset, and nothing else. Written from the interface of memory_upload (its ports, MSX_package types), GPL-3.0-or-later.
//
// The loader page (page 1 of the register window, msx_regs forwards a write as ld_we / ld_addr / ld_wdata on cpu_clk, only while CTRL b2 (the load hold) is set); write only; every offset is
// an offset inside the 4 KiB page; app/lib/msxload.h names the same offsets:
//   0x000-0x0FF  lay    64 entries, 4 bytes each (byte 0..2 used):  {ref_ram[3:0], ref_sram[1:0], offset_ram[1:0], device_ref[2:0], mapper[5:0], mapper_param[1:0], cart_num}, 20 bits
//   0x100-0x17F  ram    16 entries, 8 bytes each (byte 0..5 used):  {addr[26:0], size[16:0], ro}, 45 bits
//   0x180-0x187  fw_block   64 bits: bit n = the block layout_id n is behind the firmware switch (memory_upload fw_block)
//   0x190-0x191  config     msx_config: byte 0 {cpu_clock_sel[2:0], wait_count[2:0], cpu[1:0]}, byte 1 {fdd[5:0], vdp_io_wait, cmos_z80}
//   0x1A0-0x1BF  sram   4 entries, 8 bytes each:  bytes 0..3 addr[26:0], bytes 4..5 size[15:0]
//   0x1C0-0x1FF  iomem  8 entries, 8 bytes each:  bytes 0..3 memory[26:0], byte 4 memory_size
//   0x200-0x20F  expander  4 entries, 4 bytes each:  byte 0 {wo, en}, byte 1 init
//   0x400-0x5FF  io_device 32 types x 4 copies (copy 3 unused), 4 bytes each:  byte 0 port, 1 mask, 2 param, 3 {0, enable, device_ref[2:0], mem_ref[2:0]}
// Every table is written whole at every load: the app does not rely on a reset value (the entries memory_upload leaves from an earlier load are what the app writes again).
//
// Two clocks. The tables are written on cpu_clk (the write side) and read, asynchronously, by logic on msx_clk (layout_id is combinational from the CPU address, and the result is used in
// the same clock, as memory_upload's lookups were: a block RAM's extra clock would break every slot access). That is safe because the tables are quasi-static: they change only under the
// load hold, while the machine is in reset (upload_reset = load_hold). msx.xdc names them as no timed path.
//
// What stays live: the firmware switch (a mapper of a block behind the switch is MAPPER_NONE while firmware_sw is off) and upload_reset. Everything else of memory_upload's ports
// (upload, ddr3_*, load_sram, upload_busy, ..., error, flash_area, machine_id, rom_crc, main_RAM) is tied off in msx_system.sv (patched copy): the app owns it.
module msx_loader (
    input                       wclk,                   // cpu_clk: the write side
    input                       ld_we,
    input                [11:0] ld_addr,
    input                 [7:0] ld_wdata,
    input                       load_hold,              // CTRL b2, on msx_clk
    output                      reset,                  // memory_upload's reset: the load hold
    input                 [5:0] layout_id,
    input                       firmware_sw,
    output MSX::block_t         active_block,
    output MSX::lookup_RAM_t    active_RAM,
    output MSX::slot_expander_t slot_expander[4],
    output MSX::lookup_SRAM_t   lookup_SRAM[4],
    output MSX::io_device_t     io_device[32][3],
    output MSX::io_device_mem_ref_t io_memory[8],
    output MSX::msx_config_t    msx_config
);
    assign reset = load_hold;

    // ---- slot layout: 64 x 20 bits, three byte lanes, asynchronous read
    (* ram_style = "distributed" *) logic [7:0] lay0 [64];
    (* ram_style = "distributed" *) logic [7:0] lay1 [64];
    (* ram_style = "distributed" *) logic [3:0] lay2 [64];
    wire [5:0] lay_idx = ld_addr[7:2];
    always @(posedge wclk) if (ld_we && ld_addr[11:8] == 4'h0) begin
        case (ld_addr[1:0])
            2'd0: lay0[lay_idx] <= ld_wdata;
            2'd1: lay1[lay_idx] <= ld_wdata;
            2'd2: lay2[lay_idx] <= ld_wdata[3:0];
            default: ;
        endcase
    end
    wire [19:0] lay_q = {lay2[layout_id], lay1[layout_id], lay0[layout_id]};

    // ---- RAM lookup: 16 x 45 bits, six byte lanes
    (* ram_style = "distributed" *) logic [7:0] ram0 [16];
    (* ram_style = "distributed" *) logic [7:0] ram1 [16];
    (* ram_style = "distributed" *) logic [7:0] ram2 [16];
    (* ram_style = "distributed" *) logic [7:0] ram3 [16];
    (* ram_style = "distributed" *) logic [7:0] ram4 [16];
    (* ram_style = "distributed" *) logic [4:0] ram5 [16];
    wire [3:0] ram_idx = ld_addr[6:3];
    wire       ram_sel = ld_we && ld_addr[11:7] == 5'b0_0010;
    always @(posedge wclk) if (ram_sel) begin
        case (ld_addr[2:0])
            3'd0: ram0[ram_idx] <= ld_wdata;
            3'd1: ram1[ram_idx] <= ld_wdata;
            3'd2: ram2[ram_idx] <= ld_wdata;
            3'd3: ram3[ram_idx] <= ld_wdata;
            3'd4: ram4[ram_idx] <= ld_wdata;
            3'd5: ram5[ram_idx] <= ld_wdata[4:0];
            default: ;
        endcase
    end
    wire  [3:0] lay_ref_ram = lay_q[19:16];
    wire [44:0] ram_q = {ram5[lay_ref_ram], ram4[lay_ref_ram], ram3[lay_ref_ram], ram2[lay_ref_ram], ram1[lay_ref_ram], ram0[lay_ref_ram]};

    // ---- the firmware switch bits
    logic [63:0] fw_block = '0;
    always @(posedge wclk) if (ld_we && ld_addr[11:3] == 9'h030) fw_block[8*ld_addr[2:0] +: 8] <= ld_wdata;

    // ---- msx_config
    logic [15:0] cfg = '0;
    always @(posedge wclk) if (ld_we && ld_addr[11:1] == 11'h0C8) begin
        if (!ld_addr[0]) cfg[7:0] <= ld_wdata; else cfg[15:8] <= ld_wdata;
    end
    assign msx_config.cpu           = MSX_TYPES::cpu_t'(cfg[1:0]);
    assign msx_config.wait_count    = cfg[4:2];
    assign msx_config.cpu_clock_sel = cfg[7:5];
    assign msx_config.cmos_z80      = cfg[8];
    assign msx_config.vdp_io_wait   = cfg[9];
    assign msx_config.fdd           = cfg[15:10];

    // ---- what msx_slots reads
    assign active_block.ref_ram      = lay_q[19:16];
    assign active_block.ref_sram     = lay_q[15:14];
    assign active_block.offset_ram   = lay_q[13:12];
    assign active_block.device_ref   = lay_q[11:9];
    assign active_block.mapper       = fw_block[layout_id] && !firmware_sw ? MAPPER_NONE : mapper_typ_t'(lay_q[8:3]);
    assign active_block.mapper_param = lay_q[2:1];
    assign active_block.cart_num     = lay_q[0];
    assign active_block.external     = 1'b0;
    assign active_RAM.addr = ram_q[44:18];
    assign active_RAM.size = ram_q[17:1];
    assign active_RAM.ro   = ram_q[0];

    // ---- SRAM lookup, I/O memory windows, slot expanders
    genvar gi, gt, gk;
    generate
        for (gi = 0; gi < 4; gi++) begin : g_sram
            always @(posedge wclk) if (ld_we && ld_addr[11:5] == 7'h0D && ld_addr[4:3] == gi[1:0]) begin
                case (ld_addr[2:0])
                    3'd0: lookup_SRAM[gi].addr[7:0]   <= ld_wdata;
                    3'd1: lookup_SRAM[gi].addr[15:8]  <= ld_wdata;
                    3'd2: lookup_SRAM[gi].addr[23:16] <= ld_wdata;
                    3'd3: lookup_SRAM[gi].addr[26:24] <= ld_wdata[2:0];
                    3'd4: lookup_SRAM[gi].size[7:0]   <= ld_wdata;
                    3'd5: lookup_SRAM[gi].size[15:8]  <= ld_wdata;
                    default: ;
                endcase
            end
        end
        for (gi = 0; gi < 8; gi++) begin : g_iomem
            always @(posedge wclk) if (ld_we && ld_addr[11:6] == 6'h07 && ld_addr[5:3] == gi[2:0]) begin
                case (ld_addr[2:0])
                    3'd0: io_memory[gi].memory[7:0]   <= ld_wdata;
                    3'd1: io_memory[gi].memory[15:8]  <= ld_wdata;
                    3'd2: io_memory[gi].memory[23:16] <= ld_wdata;
                    3'd3: io_memory[gi].memory[26:24] <= ld_wdata[2:0];
                    3'd4: io_memory[gi].memory_size   <= ld_wdata;
                    default: ;
                endcase
            end
        end
        for (gi = 0; gi < 4; gi++) begin : g_exp
            always @(posedge wclk) if (ld_we && ld_addr[11:4] == 8'h20 && ld_addr[3:2] == gi[1:0]) begin
                case (ld_addr[1:0])
                    2'd0: begin slot_expander[gi].en <= ld_wdata[0]; slot_expander[gi].wo <= ld_wdata[1]; end
                    2'd1: slot_expander[gi].init <= ld_wdata;
                    default: ;
                endcase
            end
        end
        // ---- io_device: the registers are written per field and only their enable bits are read back by the devices that exist, so the synthesis keeps the fields that are used
        for (gt = 0; gt < 32; gt++) begin : g_dev
            for (gk = 0; gk < 3; gk++) begin : g_copy
                wire sel = ld_we && ld_addr[11:9] == 3'b010 && ld_addr[8:4] == gt[4:0] && ld_addr[3:2] == gk[1:0];
                always @(posedge wclk) if (sel) begin
                    case (ld_addr[1:0])
                        2'd0: io_device[gt][gk].port   <= ld_wdata;
                        2'd1: io_device[gt][gk].mask   <= ld_wdata;
                        2'd2: io_device[gt][gk].param  <= ld_wdata;
                        2'd3: begin
                            io_device[gt][gk].mem_ref    <= ld_wdata[2:0];
                            io_device[gt][gk].device_ref <= ld_wdata[5:3];
                            io_device[gt][gk].enable     <= ld_wdata[6];
                        end
                    endcase
                end
            end
        end
    endgenerate
endmodule
