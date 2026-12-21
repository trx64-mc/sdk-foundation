// SPDX-License-Identifier: GPL-3.0-or-later
// Stub of dev_ocm for the MSX core (docs/specs/msx-architecture.md 1.3, 2.2): same module name and ports as the instance at devices.sv:248
// (the original is not vendored: Q2: no 1chipMSX / OCM boot device). Slot0Mode 1, jis2_en 1, volume psg/scc/opll 7 and master 0 are what upstream's ocm.sv gives
// without the OCM and what the consumers need (msx_slots.sv:63 `slot_expander[i].en && (i != 0 || ocm_slot0_mode)`: 0 would switch the expander of slot 0 off;
// kanji.sv:116 `ram_en <= in_font && (!level || jis2_en)`: 0 would shut the level 2 kanji of every machine; sound_mix.sv:61-109: gain 128 = unity).
// The other outputs are 0, which is NOT what upstream's ocm.sv gives (megaSD_enable 1, mapper_limit ~status[11], Slot1Mode status[22], Slot2Mode status[24:23]),
// and is the same for every machine in scope: megaSD_enable reaches only mapper_eseRam (a stub); Slot1Mode, Slot2Mode, xmr_ena reach only MAPPER_MEGARAM
// (megaram.sv:60,178), which only the 1chipMSX machine block uses (MegaSCC and MegaRAM carts have a fixed mapsel); mapper_limit acts only at 256 segments
// (msx2_ram.sv:92,96), the largest in-scope mapper is 1 MB. ipl_en, the reset lines and cpu_speed (en 0 = no override, devices.sv `cpu_speed`) are 0.
module dev_ocm (
    cpu_bus_if.device_mp     cpu_bus,
    clock_bus_if.base_mp     clock_bus,
    input  MSX::io_device_t  io_device[3],
    input              [7:0] ff_dip_req,
    input             [10:0] ps2_key,
    input                    mmc_on,
    output MSX::cpu_speed_t  cpu_speed,
    output             [7:0] data,
    output                   ipl_en,
    output                   jis2_en,
    output                   mapper_limit,
    output                   megaSD_enable,
    output                   Slot1Mode,
    output             [1:0] Slot2Mode,
    output                   xmr_ena,
    output                   rst_key_lock,
    output                   swio_reset,
    output                   Slot0Mode,
    output MSX::ocm_volume_t volume
);
    assign cpu_speed     = '0;
    assign data          = 8'hFF;
    assign ipl_en        = 1'b0;
    assign jis2_en       = 1'b1;
    assign mapper_limit  = 1'b0;
    assign megaSD_enable = 1'b0;
    assign Slot1Mode     = 1'b0;
    assign Slot2Mode     = 2'b00;
    assign xmr_ena       = 1'b0;
    assign rst_key_lock  = 1'b0;
    assign swio_reset    = 1'b0;
    assign Slot0Mode     = 1'b1;
    assign volume        = '{psg: 3'd7, scc: 3'd7, opll: 3'd7, mstr: 3'd0};
endmodule
