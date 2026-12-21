// Modified 2026-12-18 for TRX64U-MC-MSX (GPL-3.0 section 5(a)): the WD2793 chain (dev_WD2793, wd279x, fdd, fdd_if_mux) is replaced by msx_wdface (rtl/own/msx_wdface.sv), which takes the drive, the timebase and the sector port from FDD_if (msx_secbuf), and at position 0 of the msx2 build msx_tcface the TC8566AF's; see fdc.sv.diff
// virtual FDC device
//
// Copyright (c) 2025-2026 Molekula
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
//

// One floppy controller per FDC position (MSX::N_FDC; 0 internal, 1 cartridge in slot A),
// position i drives FDD unit i. The TC8566AF (MSX::N_TC8566AF) sits at position 0 and takes
// the unit over when enabled.
// The WD279x face (msx_wdface) is the controller and the drive: it reads the sector side of FDD_bus[i] (timebase t_*, drives d_*, sector port sp_*, msx_secbuf's), and reports MOTORn and BUSY
// on it. The TC8566AF chain (MSX::N_TC8566AF > 0, the msx2 build) has no drive behind it until its face replaces it: its drive inputs are tied idle.
module dev_FDC #(parameter sysCLK)
(
   cpu_bus_if.device_mp    cpu_bus,
   input  MSX::device_bus_t device_bus,
   input  MSX::block_info_t block_info,
   input MSX::io_device_t  io_device[32][3],
   FDD_if.FDC_mp           FDD_bus[MSX::N_FDC],
   output            [7:0] data,
   output                  data_oe_rq
);

   logic [7:0] fdc_data[MSX::N_FDC];
   logic       fdc_oe_rq[MSX::N_FDC];

   // N_FDC is 1 or 2
   assign data       = fdc_data[0] & fdc_data[MSX::N_FDC-1];
   assign data_oe_rq = fdc_oe_rq[0] | fdc_oe_rq[MSX::N_FDC-1];

   genvar i;
   generate
      for (i = 0; i < MSX::N_FDC; i++) begin : FDC_INSTANCES
         wire [7:0] wd_data, tc_data;
         wire       wd_oe_rq, tc_oe_rq, tc_enable;
         wire       wd_busy, wd_motor, tc_busy, tc_motor;
         // the sector port of each face; FDD_bus gets the one in use
         wire        wd_sp_req, wd_sp_drv, wd_sp_we, tc_sp_req, tc_sp_drv, tc_sp_we;
         wire  [1:0] wd_sp_op, tc_sp_op;
         wire [11:0] wd_sp_lba, tc_sp_lba;
         wire  [8:0] wd_sp_ra, wd_sp_wa, tc_sp_ra, tc_sp_wa;
         wire  [7:0] wd_sp_wd, tc_sp_wd;
         wire        sp_ack_wd = FDD_bus[i].sp_ack & ~tc_enable;

         begin : wd
            wire cs_dev = (io_device[DEV_WD2793][i].device_ref == device_bus.device_ref && io_device[DEV_WD2793][i].enable);
            msx_wdface wdface (
               .clk(cpu_bus.clk),
               .reset(cpu_bus.reset),
               .mreq(cpu_bus.mreq),
               .req(cpu_bus.req),
               .rd(cpu_bus.rd),
               .wr(cpu_bus.wr),
               .addr(cpu_bus.addr),
               .din(cpu_bus.data),
               .cs(cs_dev),
               .param(io_device[DEV_WD2793][i].param),
               .data(wd_data),
               .data_oe_rq(wd_oe_rq),
               .busy(wd_busy),
               .motor_on(wd_motor),
               .t_ms(FDD_bus[i].t_ms),
               .t_byte(FDD_bus[i].t_byte),
               .t_rot0(FDD_bus[i].t_rot0),
               .t_idxw(FDD_bus[i].t_idxw),
               .d_present(FDD_bus[i].d_present),
               .d_ds(FDD_bus[i].d_ds),
               .d_spt8(FDD_bus[i].d_spt8),
               .d_ro(FDD_bus[i].d_ro),
               .d_gen(FDD_bus[i].d_gen),
               .sp_req(wd_sp_req),
               .sp_op(wd_sp_op),
               .sp_drv(wd_sp_drv),
               .sp_lba(wd_sp_lba),
               .sp_ack(sp_ack_wd),
               .sp_ra(wd_sp_ra),
               .sp_rq(FDD_bus[i].sp_rq),
               .sp_we(wd_sp_we),
               .sp_wa(wd_sp_wa),
               .sp_wd(wd_sp_wd)
            );
         end

         if (i == 0 && MSX::N_TC8566AF > 0) begin : tc
            wire cs_dev = (io_device[DEV_TC8566AF][i].device_ref == device_bus.device_ref && io_device[DEV_TC8566AF][i].enable);
            msx_tcface #(.sysCLK(sysCLK)) TC8566AF (
               .cpu_bus(cpu_bus),
               .block_info(block_info),
               .model(io_device[DEV_TC8566AF][i].param[1:0]),
               .twoside(!io_device[DEV_TC8566AF][i].param[4]),
               .cs(cs_dev),
               .data(tc_data),
               .data_oe_rq(tc_oe_rq),
               .t_ms(FDD_bus[i].t_ms),
               .t_byte(FDD_bus[i].t_byte),
               .t_rot0(FDD_bus[i].t_rot0),
               .t_idxw(FDD_bus[i].t_idxw),
               .d_present(FDD_bus[i].d_present),
               .d_ds(FDD_bus[i].d_ds),
               .d_spt8(FDD_bus[i].d_spt8),
               .d_ro(FDD_bus[i].d_ro),
               .d_gen(FDD_bus[i].d_gen),
               .f_req(tc_sp_req),
               .f_op(tc_sp_op),
               .f_drv(tc_sp_drv),
               .f_lba(tc_sp_lba),
               .f_ack(FDD_bus[i].sp_ack & tc_enable),
               .f_ra(tc_sp_ra),
               .f_rq(FDD_bus[i].sp_rq),
               .f_we(tc_sp_we),
               .f_wa(tc_sp_wa),
               .f_wd(tc_sp_wd),
               .busy(tc_busy),
               .motor_led(tc_motor)
            );
            assign tc_enable = io_device[DEV_TC8566AF][i].enable;
         end else begin : no_tc
            assign tc_data   = 8'hFF;
            assign tc_oe_rq  = 1'b0;
            assign tc_enable = 1'b0;
            assign tc_busy   = 1'b0;
            assign tc_motor  = 1'b0;
            assign tc_sp_req = 1'b0;  assign tc_sp_op = 2'd0;  assign tc_sp_drv = 1'b0;  assign tc_sp_lba = 12'd0;
            assign tc_sp_ra  = 9'd0;  assign tc_sp_we = 1'b0;  assign tc_sp_wa = 9'd0;  assign tc_sp_wd = 8'd0;
         end

         assign FDD_bus[i].sp_req = tc_enable ? tc_sp_req : wd_sp_req;
         assign FDD_bus[i].sp_op  = tc_enable ? tc_sp_op  : wd_sp_op;
         assign FDD_bus[i].sp_drv = tc_enable ? tc_sp_drv : wd_sp_drv;
         assign FDD_bus[i].sp_lba = tc_enable ? tc_sp_lba : wd_sp_lba;
         assign FDD_bus[i].sp_ra  = tc_enable ? tc_sp_ra  : wd_sp_ra;
         assign FDD_bus[i].sp_we  = tc_enable ? tc_sp_we  : wd_sp_we;
         assign FDD_bus[i].sp_wa  = tc_enable ? tc_sp_wa  : wd_sp_wa;
         assign FDD_bus[i].sp_wd  = tc_enable ? tc_sp_wd  : wd_sp_wd;

         // the drive's report to msx_system (fdd_motor, fdc_busy): the controller in use
         assign FDD_bus[i].USEL        = 1'b0;
         assign FDD_bus[i].MOTORn      = ~(tc_enable ? tc_motor : wd_motor);
         assign FDD_bus[i].STEPn       = 1'b1;
         assign FDD_bus[i].SDIRn       = 1'b1;
         assign FDD_bus[i].SIDEn       = 1'b1;
         assign FDD_bus[i].WRITE_GATEn = 1'b1;
         assign FDD_bus[i].WRITE_DATAn = 1'b1;
         assign FDD_bus[i].MFM         = 1'b1;
         assign FDD_bus[i].DSKCHG_ACK  = 2'b00;
         assign FDD_bus[i].BUSY        = tc_enable ? tc_busy : wd_busy;
         assign fdc_data[i]  = wd_data & tc_data;
         assign fdc_oe_rq[i] = wd_oe_rq | tc_oe_rq;
      end
   endgenerate

endmodule
