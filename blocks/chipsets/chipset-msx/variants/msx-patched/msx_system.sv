// Modified 2026-12-18 for TRX64U-MC-MSX (GPL-3.0 section 5(a)): FDC_PKG users, nv_busy/upload_busy/nv_dirty ports, nvram and nvram_hps are msx_devram (R2: no block_device_NV, no hps_ext_*, the nv bus and the dev_win term instead); the floppy drives are msx_secbuf's (FDD_bus gets the timebase, the drives and the sector port through fdd_* ports; no fdd, no block_device_FDD; N_FDC = 1 only); msx_loader (the app's tables) in the place of memory_upload, which stays behind MSX_UPSTREAM_LOADER; the VRAM of MSX::VRAM_AW address bits (N7: 14 in MSX1, no vram_hi; 16: each 64K plane as two 32K banks, DRC REQP-1962); see msx_system.sv.diff
// msx_system
//
// Copyright (c) 2026 Molekula
//
// This program is free software: you can redistribute it and/or modify it under the terms of
// the GNU General Public License as published by the Free Software Foundation, either version 3
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
// without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
// See the GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with this program.
// If not, see <https://www.gnu.org/licenses/>.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// MSX system: computer, configuration upload, memories, cassette, floppy drives.
// emu (MSX.sv) only bridges it to the MiSTer framework: hps_io, PLL and clock
// enables, video output, SDRAM / DDR3 / SD card / ADC pins.
module msx_system (
    clock_bus_if.base_mp        clock_bus,
    input                       rst_core_async,         // RESET or PLL unlock, synchronized to clk_core
    output logic                reset,                  // core reset (registered)

    // hps_io
    input             [127:0]   status,
    output             [15:0]   status_menumask,
    output                      info_req,
    output              [7:0]   info,
    input              [10:0]   ps2_key,
    input              [24:0]   ps2_mouse,
    input               [5:0]   joy[2],
    input                       ioctl_download,
    input              [15:0]   ioctl_index,
    input              [26:0]   ioctl_addr,
    input              [64:0]   rtc,
    input              [15:0]   sdram_sz,
    input              [31:0]   uart_speed,
    input                       img_readonly,
    input              [63:0]   img_size,
    input                       sd_img_mounted,         // virtual SD card image (block_device_SD)
    input                       osd_status,             // OSD open (emu OSD_STATUS)
    // the sector side (msx_secbuf, in layer2_msx): the timebase of a spinning disk, the drives, the sector port of the floppy face of position 0 (N_FDC = 1)
    input                       fdd_t_ms,
    input                       fdd_t_byte,
    input                       fdd_t_rot0,
    input                       fdd_t_idxw,
    input               [1:0]   fdd_d_present,
    input               [1:0]   fdd_d_ds,
    input               [1:0]   fdd_d_spt8,
    input               [1:0]   fdd_d_ro,
    input               [1:0]   fdd_d_gen,
    output                      fdd_sp_req,
    output              [1:0]   fdd_sp_op,
    output                      fdd_sp_drv,
    output             [11:0]   fdd_sp_lba,
    input                       fdd_sp_ack,
    output              [8:0]   fdd_sp_ra,
    input               [7:0]   fdd_sp_rq,
    output                      fdd_sp_we,
    output              [8:0]   fdd_sp_wa,
    output              [7:0]   fdd_sp_wd,
    output MSX::msx_config_t    msx_config,

    // Peripherals
    output MSX::video_t         video_bus,
    output             [15:0]   audio_L,
    output             [15:0]   audio_R,
    output                      led_turbo,              // turbo R: R800 running (pause device bit 7)
    output                      led_pause,              // machine paused, or turbo R pause LED (A7h)
    output MSX::leds_t          leds,                   // status LEDs for led_overlay (FDD: motor)
    output                      pause,                  // CPU held by a pause: freeze the HDMI picture
    input                       uart_rxd,
    output                      uart_txd,
    input                       tape_adc,               // tape input from ADC
    ext_sd_card_if.device_mp    ext_SD_card_bus,

    // Memories
    memory_bus_if.device_mp     memory_bus_sdram_ch1,
    memory_bus_if.device_mp     memory_bus_sdram_ch2,
    memory_bus_if.device_mp     memory_bus_sdram_ch3,
    wave_bus_if.device_mp       wave_bus_sdram_ch4,     // OPL4 sample memory
    output                      cpu_phase,              // clk in which the CPU may start a bus access
    output                      cpu_phase_next,         // cpu_phase one clk ahead (SDRAM)
    output                      cpu_acc_start,          // R800: first clk of a read without a gap before it (SDRAM)
    output                      cpu_mem_free,           // R800: the CPU has taken the data of its read (SDRAM)
    output             [27:0]   ddr3_addr,
    output                      ddr3_rd,
    output                      ddr3_we,
    output              [7:0]   ddr3_din,
    input               [7:0]   ddr3_dout,
    input                       ddr3_ready,
    output                      nv_busy,                // nvram holds the machine in reset or the CPU: a load or a save runs
    output                      upload_busy,            // memory_upload rebuilds the machine
    output                      nv_dirty,               // an SRAM / RTC / flash image has changes to save

    // the loader page (rtl/own/msx_loader.sv): the app's tables, written on ld_clk (cpu_clk) under the load hold, which resets the machine
    input                       ld_clk,
    input                       ld_we,
    input              [11:0]   ld_addr,
    input               [7:0]   ld_wdata,
    input                       load_hold,

    // R2 (rtl/own/msx_devram.sv): the device RAMs and the dirty bits through the forwarded bus `nv` of msx_regs (cpu_clk) and the gate's term (msx_free)
    input                       nv_we,
    input                       nv_re,
    input                [12:0] nv_addr,
    input                 [7:0] nv_wdata,
    output               [7:0]  nv_rdata,
    input                       msx_free,
    output                      dev_win
);

localparam int sysCLK = MSX::CLK_CORE_HZ;

flash_bus_if    flash_bus();
vram_bus_if     vram_bus();
FDD_if          FDD_bus[MSX::N_FDC]();
memory_bus_if   memory_bus_msx();
memory_bus_if   memory_bus_upload();
memory_bus_if   memory_bus_flash();
memory_bus_if   memory_bus_backup();
wave_bus_if     wave_bus();

MSX::user_config_t       msx_user_config;
MSX::config_cart_t       cart_conf[2];
wire               [5:0] layout_id;       // msx_slots -> memory_upload tables
wire                     fw_switch;       // memory_upload: a block behind the firmware switch
MSX::block_t             active_block;
MSX::lookup_RAM_t        active_RAM, main_RAM;
MSX::lookup_SRAM_t       lookup_SRAM[4];
MSX::main_ram_t          main_ram;
MSX::io_device_t         io_device[32][3];
MSX::io_device_mem_ref_t io_memory[8];
MSX::slot_expander_t     slot_expander[4];
MSX::kb_memory_t         kb_upload_memory;
error_t                  error;

logic        hard_reset = 1'b1;
logic        sram_init  = 1'b0;     // pack load: the SRAMs of the devices to FFh
wire         reload, ROM_A_load_hide, ROM_B_load_hide;
wire         upload, upload_reset, load_sram;
wire   [7:0] uart_rx_data;
wire         uart_rx;
wire         motor, CAS_dout;
wire  [27:0] ddr3_addr_download, ddr3_addr_cas, ddr3_addr_report;
wire         ddr3_rd_download, ddr3_rd_cas, ddr3_request_download;
wire         ddr3_request_report, ddr3_we_report, upload_done;
MSX::cart_report_t cart_report[2];
wire  [26:0] flash_addr;
wire   [7:0] flash_dout;
wire         flash_req, flash_ready, flash_done;
MSX::nvram_dev_t nvram_dev;
wire   [7:0] nvram_q;
wire         nvram_wr;
wire         nv_busy_w;
wire   [2:0] nv_dirty_w;
wire         nv_pause;                   // msx_devram's hold of the CPU (system_memory cpu_held)
wire         nv_wait;                    // nv_pause as /WAIT for the CPU (system_memory)
wire         cpu_bus_phase, cpu_bus_phase_next, mem_phase_next;
wire   [3:0] sram_wr;
wire [255:0] machine_id;
wire  [31:0] rom_crc[2];
MSX::flash_area_t flash_area[4];
wire         upload_pending;
assign nv_busy   = nv_busy_w;
assign nv_dirty  = |nv_dirty_w;

/////////////////   OSD   /////////////////
assign status_menumask[0]     = io_device[DEV_OCM_BOOT][0].enable || cart_conf[0].typ == CART_TYP_MFRSD;
assign status_menumask[1]     = ROM_A_load_hide || io_device[DEV_OCM_BOOT][0].enable;
assign status_menumask[2]     = ROM_B_load_hide || io_device[DEV_OCM_BOOT][0].enable;
assign status_menumask[3]     = io_device[DEV_OCM_BOOT][0].enable;
assign status_menumask[9:4]   = msx_config.fdd[5:0];
assign status_menumask[10]    = 1'b1;                                     // "Save SRAM" is the app's (R2)
assign status_menumask[11]    = msx_user_config.cas_audio_src == CAS_AUDIO_ADC || io_device[DEV_OCM_BOOT][0].enable;   // no CAS file (OCM: no tape)
assign status_menumask[12]    = io_device[DEV_S1990][0].enable || io_device[DEV_MATSUSHITA][0].enable || fw_switch;   // firmware switch
assign status_menumask[14:13] = '0;
assign status_menumask[15]    = io_device[DEV_RENSHA_TURBO][0].enable;    // Ren-Sha Turbo of the machine

// a machine error first; "SRAM saved" (CONF_STR info 25) after SRAM Save
assign info_req = error != ERR_NONE;
assign info     = error != ERR_NONE ? 8'(error) : 8'd25;

user_config user_config
(
   .clk(clock_bus.clk),
   .reset(reset),
   .HPS_status(status),
   .osd_status(osd_status),
   .sdram_size(sdram_sz[15] ? sdram_sz[1:0] : 2'b00),
   .cart_conf(cart_conf),
   .reload(reload),
   .ROM_A_load_hide(ROM_A_load_hide),
   .ROM_B_load_hide(ROM_B_load_hide),
   .msx_user_config(msx_user_config),
   .ocmMode(io_device[DEV_OCM_BOOT][0].enable)
);

/////////////////   RESET   /////////////////
initial reset = 1'b1;
always_ff @(posedge clock_bus.clk) begin
   hard_reset <= rst_core_async || status[0] || upload_reset;
   sram_init  <= upload_reset;
   reset      <= rst_core_async || status[0] || upload_reset || status[10] || status[21]
              || (status[12] && sd_img_mounted && io_device[DEV_OCM_BOOT][0].enable);   // OCM: reset after VHD mount
end

/////////////////   COMPUTER   /////////////////
msx #(.sysCLK(sysCLK)) MSX
(
   .core_reset(reset),
   .core_hard_reset(hard_reset),
   .core_sram_init(sram_init),
   .clock_bus(clock_bus),
   .video_bus(video_bus),
   .vram_bus(vram_bus),
   .ext_SD_card_bus(ext_SD_card_bus),
   .flash_bus(flash_bus),
   .memory_bus(memory_bus_msx),
   .wave_bus(wave_bus),
   .cpu_phase(cpu_bus_phase),
   .cpu_phase_next(cpu_bus_phase_next),
   .cpu_acc_start(cpu_acc_start),
   .cpu_mem_free(cpu_mem_free),
   .audio_L(audio_L),
   .audio_R(audio_R),
   .ps2_key(ps2_key),
   .ps2_mouse(ps2_mouse),
   .joy(joy),
   .uart_rx_data(uart_rx_data),
   .uart_rx(uart_rx),
   .uart_tx(uart_txd),
   .tape_motor_on(motor),
   .tape_in(msx_user_config.cas_audio_src == CAS_AUDIO_FILE ? CAS_dout : tape_adc),
   .rtc_time(rtc),
   .msx_user_config(msx_user_config),
   .nv_pause(nv_wait),
   .sram_wr(sram_wr),
   .led_turbo(led_turbo),
   .led_pause(led_pause),
   .led_caps(leds.caps),
   .led_kana(leds.kana),
   .led_r800(leds.r800),
   .pause(pause),
   .ioctl_download(ioctl_download),
   .ioctl_index(ioctl_index),
   .ioctl_addr(ioctl_addr),
   .slot_expander(slot_expander),
   .layout_id(layout_id),
   .active_block(active_block),
   .active_RAM(active_RAM),
   .main_RAM(main_RAM),
   .lookup_SRAM(lookup_SRAM),
   .main_ram(main_ram),
   .io_device(io_device),
   .io_memory(io_memory),
   .msx_config(msx_config),
   .nvram_dev(nvram_dev),
   .nvram_q(nvram_q),
   .nvram_wr(nvram_wr),
   .kb_upload_memory(kb_upload_memory),
   .FDD_bus(FDD_bus)
);

/////////////////   UART   /////////////////
uart_rx #(.sysCLK(sysCLK)) uart_rx_i
(
   .clk(clock_bus.clk),
   .reset(reset),
   .rx(uart_rxd),
   .uart_speed(uart_speed),
   .data_rx(uart_rx),
   .data(uart_rx_data)
);

/////////////////   CONFIGURATION UPLOAD   /////////////////
`ifdef MSX_UPSTREAM_LOADER
memory_upload memory_upload(
   .clk(clock_bus.clk),
   .upload(upload),
   .ioctl_download(ioctl_download),
   .ioctl_index(ioctl_index),
   .ioctl_addr(ioctl_addr),
   .rom_eject(status[10]),
   .reload(reload),
   .ddr3_addr(ddr3_addr_download),
   .ddr3_rd(ddr3_rd_download),
   .ddr3_dout(ddr3_dout),
   .ddr3_ready(ddr3_ready),
   .ddr3_request(ddr3_request_download),
   .memory_bus(memory_bus_upload),
   .kb_upload_memory(kb_upload_memory),
   .slot_expander(slot_expander),
   .layout_id(layout_id),
   .active_block(active_block),
   .active_RAM(active_RAM),
   .main_RAM(main_RAM),
   .lookup_SRAM(lookup_SRAM),
   .main_ram(main_ram),
   .cart_conf(cart_conf),
   .sdram_sz(sdram_sz),
   .firmware_sw(msx_user_config.firmware_sw),
   .fw_switch(fw_switch),
   .load_sram(load_sram),
   .nv_wait(1'b0),
   .upload_pending(upload_pending),
   .upload_busy(upload_busy),
   .machine_id(machine_id),
   .rom_crc(rom_crc),
   .flash_area(flash_area),
   .io_device(io_device),
   .io_memory(io_memory),
   .msx_config(msx_config),
   .error(error),
   .reset(upload_reset),
   .done(upload_done),
   .cart_report(cart_report)
);

`else
// R1: the app walks the packs and writes the tables (msx_loader); what memory_upload drove beyond the tables is tied off (the app owns it, 9.5 of the architecture)
msx_loader msx_loader(
   .wclk(ld_clk),
   .ld_we(ld_we),
   .ld_addr(ld_addr),
   .ld_wdata(ld_wdata),
   .load_hold(load_hold),
   .reset(upload_reset),
   .layout_id(layout_id),
   .firmware_sw(msx_user_config.firmware_sw),
   .active_block(active_block),
   .active_RAM(active_RAM),
   .slot_expander(slot_expander),
   .lookup_SRAM(lookup_SRAM),
   .io_device(io_device),
   .io_memory(io_memory),
   .msx_config(msx_config)
);
assign upload                = 1'b0;
assign upload_done           = 1'b1;
assign upload_busy           = 1'b0;
assign upload_pending        = 1'b0;
assign load_sram             = 1'b0;
assign fw_switch             = 1'b0;
assign error                 = ERR_NONE;
assign machine_id            = '0;
assign rom_crc[0]            = '0;
assign rom_crc[1]            = '0;
assign main_RAM.addr         = '0;
assign main_RAM.size         = '0;
assign main_RAM.ro           = 1'b0;
assign main_ram              = '0;
assign ddr3_addr_download    = '0;
assign ddr3_rd_download      = 1'b0;
assign ddr3_request_download = 1'b0;
assign flash_area[0]         = '0;
assign flash_area[1]         = '0;
assign flash_area[2]         = '0;
assign flash_area[3]         = '0;
assign cart_report[0]        = '0;
assign cart_report[1]        = '0;
assign kb_upload_memory.addr        = '0;
assign kb_upload_memory.data        = '0;
assign kb_upload_memory.we          = 1'b0;
assign kb_upload_memory.rq          = 1'b0;
assign kb_upload_memory.chars       = 1'b0;
assign kb_upload_memory.chars_valid = 1'b0;
assign memory_bus_upload.addr       = '0;
assign memory_bus_upload.data       = '0;
assign memory_bus_upload.rnw        = 1'b0;
assign memory_bus_upload.ram_cs     = 1'b0;
assign memory_bus_upload.sram_cs    = 1'b0;
`endif

// Result of each configuration run for the HPS (DDR3 at MSX::DDR3_INFO). Developer build only
// (MSX.qsf: MSX_CFG_REPORT); without it the captures in memory_upload are unused and removed.
`ifdef MSX_CFG_REPORT
cfg_report cfg_report
(
   .clk(clock_bus.clk),
   .done(upload_done),
   .mu_rd(ddr3_rd_download),
   .error(error),
   .cart(cart_report),
   .ddr3_ready(ddr3_ready),
   .ddr3_request(ddr3_request_report),
   .ddr3_addr(ddr3_addr_report),
   .ddr3_din(ddr3_din),
   .ddr3_we(ddr3_we_report)
);
`else
assign ddr3_request_report = 1'b0;
assign ddr3_we_report      = 1'b0;
assign ddr3_addr_report    = '0;
assign ddr3_din            = '0;
`endif

// DDR3: the report (only while the upload is idle) before the configuration upload, both
// before the cassette player
assign ddr3_addr = ddr3_request_report   ? ddr3_addr_report   :
                   ddr3_request_download ? ddr3_addr_download : ddr3_addr_cas;
assign ddr3_rd   = ddr3_request_report   ? 1'b0               :
                   ddr3_request_download ? ddr3_rd_download   : ddr3_rd_cas;
assign ddr3_we   = ddr3_request_report && ddr3_we_report;

/////////////////   MEMORY   /////////////////
flash flash (
   .clk(clock_bus.clk),
   .clk_sdram(clock_bus.clk_mem),
   .reset(reset),
   .flash_bus(flash_bus),
   .sdram_ready(flash_ready),
   .sdram_done(flash_done),
   .sdram_addr(flash_addr),
   .sdram_din(flash_dout),
   .sdram_req(flash_req)
);

// flash and NVRAM backup use system addresses: map them through system_memory like CPU
assign memory_bus_flash.addr     = flash_addr;
assign memory_bus_flash.data     = flash_dout;
assign memory_bus_flash.rnw      = 1'b0;
assign memory_bus_flash.ram_cs   = flash_req;
assign memory_bus_flash.sram_cs  = 1'b0;
assign flash_ready               = memory_bus_flash.sdram_ready;
assign flash_done                = memory_bus_flash.sdram_done;

assign memory_bus_backup.addr    = '0;                       // nvram's channel: idle (the app reaches the SRAM itself, R2)
assign memory_bus_backup.data    = '0;
assign memory_bus_backup.rnw     = 1'b1;
assign memory_bus_backup.ram_cs  = 1'b0;
assign memory_bus_backup.sram_cs = 1'b0;

system_memory #(.BRAM_WIDTH(MSX::BRAM_WIDTH)) system_memory(
   .clk(clock_bus.clk),
   .memory_bus_msx(memory_bus_msx),
   .memory_bus_upload(memory_bus_upload),
   .memory_bus_flash(memory_bus_flash),
   .memory_bus_backup(memory_bus_backup),
   .memory_bus_sdram_ch1(memory_bus_sdram_ch1),
   .memory_bus_sdram_ch2(memory_bus_sdram_ch2),
   .memory_bus_sdram_ch3(memory_bus_sdram_ch3),
   .wave_bus(wave_bus),
   .wave_bus_sdram_ch4(wave_bus_sdram_ch4),
   .upload(upload),
   .cpu_held(nv_pause),
   .cpu_wait(nv_wait),
   .cpu_phase_next(mem_phase_next)
);

// SDRAM ch1 requests begin in a bus phase of the CPU or when a held request comes back
logic mem_phase = 1'b0;
always_ff @(posedge clock_bus.clk) mem_phase <= mem_phase_next;
assign cpu_phase      = cpu_bus_phase || mem_phase;
assign cpu_phase_next = cpu_bus_phase_next || mem_phase_next;

// VDP video RAM: MSX::VRAM_AW bits of address, 16 (planes lo and hi: the V99xx) or 14 (vram_lo alone: the TMS99xx, which writes we_lo and reads q_lo only).
// A 64K plane is two 32K banks chosen by address bit 15: one 64K x 8 spram maps to cascaded RAMB36E1 pairs (64K x 1) whose ADDR15 pins the placer's DRC REQP-1962
// rejects (run 50374832426, msx2: every pair of vram_lo and vram_hi); a 32K x 8 bank is eight RAMB36 of 32K x 1, no cascade, the same 16 tiles a plane. The bank select is
// registered with the address, as spram registers it, so q is the byte of the address of the last clock (a write of that clock included) as before.
generate
if (MSX::VRAM_AW == 16) begin : g_vram64
   wire        a15 = vram_bus.addr[15];
   logic       a15_q = 1'b0;
   wire  [7:0] q_lo0, q_lo1, q_hi0, q_hi1;
   always_ff @(posedge clock_bus.clk) a15_q <= a15;
   spram #(.addr_width(15),.mem_name("VRA2")) vram_lo0 (.clock(clock_bus.clk), .address(vram_bus.addr[14:0]), .wren(vram_bus.we_lo && !a15), .data(vram_bus.data), .q(q_lo0));
   spram #(.addr_width(15),.mem_name("VRA2")) vram_lo1 (.clock(clock_bus.clk), .address(vram_bus.addr[14:0]), .wren(vram_bus.we_lo &&  a15), .data(vram_bus.data), .q(q_lo1));
   spram #(.addr_width(15),.mem_name("VRA3")) vram_hi0 (.clock(clock_bus.clk), .address(vram_bus.addr[14:0]), .wren(vram_bus.we_hi && !a15), .data(vram_bus.data), .q(q_hi0));
   spram #(.addr_width(15),.mem_name("VRA3")) vram_hi1 (.clock(clock_bus.clk), .address(vram_bus.addr[14:0]), .wren(vram_bus.we_hi &&  a15), .data(vram_bus.data), .q(q_hi1));
   assign vram_bus.q_lo = a15_q ? q_lo1 : q_lo0;
   assign vram_bus.q_hi = a15_q ? q_hi1 : q_hi0;
end else begin : g_vram16
   spram #(.addr_width(MSX::VRAM_AW),.mem_name("VRA2")) vram_lo
   (
      .clock(clock_bus.clk),
      .address(vram_bus.addr[MSX::VRAM_AW-1:0]),
      .wren(vram_bus.we_lo),
      .data(vram_bus.data),
      .q(vram_bus.q_lo)
   );
   assign vram_bus.q_hi = 8'h00;
end
endgenerate

/////////////////   SRAM SAVE   /////////////////
// R2: the app saves and loads the images (the SRAM sits in system memory); what stays in the machine is the device RAMs' window, the dirty bits and the flash marks
wire [MSX::N_FDC-1:0] fdc_busy;                    // a floppy controller runs a command

msx_devram msx_devram
(
   .cpu_clk(ld_clk), .nv_we(nv_we), .nv_re(nv_re), .nv_addr(nv_addr), .nv_wdata(nv_wdata), .nv_rdata(nv_rdata),
   .msx_free(msx_free), .dev_win(dev_win),
   .clk(clock_bus.clk), .sram_init(sram_init), .sram_wr(sram_wr), .dev_wr(nvram_wr), .fl_we(flash_req), .fl_addr(flash_addr),
   .nvram_dev(nvram_dev), .nvram_q(nvram_q), .pause(nv_pause), .busy(nv_busy_w), .dirty_o(nv_dirty_w)
);

/////////////////   CASSETTE   /////////////////
wire  ioctl_isCAS = ioctl_download & (ioctl_index[5:0] == 6'd5);
logic cas_load    = 0;
always_ff @(posedge clock_bus.clk) begin
   logic ioctl_download_last;
   if (~ioctl_isCAS & ioctl_download_last )  begin
      cas_load <= 1'b1;
   end
   ioctl_download_last <= ioctl_isCAS;
end

// File size: sent by HPS at the start of a download straight into DDR3, held in ioctl_addr
logic [26:0] cas_size = '0;
always_ff @(posedge clock_bus.clk) if (ioctl_isCAS) cas_size <= ioctl_addr;

tape cass
(
   .clk(clock_bus.clk),
   .ce_5m3(clock_bus.ce_5m39_p),
   .cas_out(CAS_dout),
   .ram_a(ddr3_addr_cas),
   .ram_di(ddr3_dout),
   .ram_rd(ddr3_rd_cas),
   .buff_mem_ready(ddr3_ready),
   .play(~motor & cas_load),
   .rewind(status[9] | ioctl_isCAS | reset),
   .enable(cas_load),
   .size(cas_size)
);

/////////////////   FLOPPY DRIVES   /////////////////
// status LEDs (led_overlay); FDD: a motor of the drives runs
assign leds.pause = led_pause;
assign leds.turbo = led_turbo;

wire [MSX::N_FDC-1:0] fdd_motor;
assign leds.fdd = |fdd_motor;

// One floppy face per FDC position (MSX::N_FDC): msx_wdface (WD279x) or, at position 0, the TC8566AF's, which report their motor and command on FDD_bus (dev_FDC).
// The drive and the medium are msx_secbuf's (layer2_msx): the timebase, the drives' state and the sector port come in through the ports above, one FDD unit (2 drives) per position.
// Only N_FDC = 1 is built (the ports are those of position 0); another N_FDC instantiates a module that does not exist, and both tools (Verilator, Vivado) refuse a missing module.
genvar fi;
generate
   if (MSX::N_FDC != 1) begin : g_need_one_fdc
      msx_requires_n_fdc_1 msx_system_is_patched_for_one_fdc ();
   end
   for (fi = 0; fi < MSX::N_FDC; fi++) begin : g_fdd
      assign fdd_motor[fi] = ~FDD_bus[fi].MOTORn;
      wire       tc_enable  = fi == 0 && MSX::N_TC8566AF > 0 && io_device[DEV_TC8566AF][fi].enable;
      wire       fdc_enable = tc_enable || io_device[DEV_WD2793][fi].enable;
      assign fdc_busy[fi] = fdc_enable && FDD_bus[fi].BUSY;
      assign FDD_bus[fi].t_ms      = fdd_t_ms;
      assign FDD_bus[fi].t_byte    = fdd_t_byte;
      assign FDD_bus[fi].t_rot0    = fdd_t_rot0;
      assign FDD_bus[fi].t_idxw    = fdd_t_idxw;
      assign FDD_bus[fi].d_present = fdd_d_present;
      assign FDD_bus[fi].d_ds      = fdd_d_ds;
      assign FDD_bus[fi].d_spt8    = fdd_d_spt8;
      assign FDD_bus[fi].d_ro      = fdd_d_ro;
      assign FDD_bus[fi].d_gen     = fdd_d_gen;
      assign fdd_sp_req = FDD_bus[fi].sp_req;
      assign fdd_sp_op  = FDD_bus[fi].sp_op;
      assign fdd_sp_drv = FDD_bus[fi].sp_drv;
      assign fdd_sp_lba = FDD_bus[fi].sp_lba;
      assign FDD_bus[fi].sp_ack = fdd_sp_ack;
      assign fdd_sp_ra  = FDD_bus[fi].sp_ra;
      assign FDD_bus[fi].sp_rq = fdd_sp_rq;
      assign fdd_sp_we  = FDD_bus[fi].sp_we;
      assign fdd_sp_wa  = FDD_bus[fi].sp_wa;
      assign fdd_sp_wd  = FDD_bus[fi].sp_wd;
   end
endgenerate

endmodule
