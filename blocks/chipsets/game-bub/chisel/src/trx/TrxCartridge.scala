// SPDX-License-Identifier: CERN-OHL-S-2.0
// Derived from Game Bub's gameboy/cart/emu/EmuCartridge.scala and EmuMbc.scala (commit db5a26e9, ../../gamebub/FROM).
// Changes: MBC1 is TrxMbc1 (the RAM bank in mode 0); MBC7 (its EEPROM access to the RAM and its motion sensor) and the rumble output are left out (spec D2: MBC1, MBC2, MBC3 with
// its clock, MBC5); an MBC type other than None, MBC1, MBC2, MBC3 or MBC5 selects no mapper (bank 0/1, no RAM).
package trx

import chisel3._
import chisel3.util._
import gameboy.cart.CartridgeInterface
import gameboy.cart.emu._

/**
 * The emulated cartridge: the mapper and the memory requests for ROM and cartridge RAM.
 *
 * The machine starts a request with `cartridge.reqStart` and needs its data at `cartridge.reqEnd`. `dataAccess.enable` pulses once per
 * request that needs memory; the memory answers with a `dataAccess.valid` pulse and holds `dataAccess.dataRead` until the next request.
 * If `reqEnd` comes while the request is still open, `stall` is high: the machine must be held (its clock enable low) until `valid`.
 */
class TrxCartridge(clockRate: Int) extends Module {
  val io = IO(new Bundle {
    val config = Input(new EmuCartConfig())
    val dataAccess = new EmuCartridgeDataAccess()
    val cartridge = Flipped(new CartridgeInterface())
    val stall = Output(Bool())
    val rtcAccess = new Mbc3RtcAccess
  })

  // ---- the mappers (EmuMbc without MBC7)
  val mbcNone = Module(new MbcNone())
  val mbc1 = Module(new TrxMbc1())       // Game Bub's Mbc1 with the mode-0 RAM bank fixed (TrxMbc1.scala)
  val mbc2 = Module(new Mbc2())
  val mbc3 = Module(new Mbc3(clockRate))
  mbc3.io.hasRtc := io.config.hasRtc
  io.rtcAccess <> mbc3.io.rtcAccess
  val mbc5 = Module(new Mbc5())
  mbc5.io.hasRumble := false.B

  val mbcs = Seq(
    MbcType.Mbc1 -> mbc1.io,
    MbcType.Mbc2 -> mbc2.io,
    MbcType.Mbc3 -> mbc3.io,
    MbcType.Mbc5 -> mbc5.io,
  )
  val sel = Wire(new MbcIo())
  sel.memEnable := DontCare
  sel.memWrite := DontCare
  sel.memAddress := DontCare
  sel.memDataWrite := DontCare
  sel.selectRom := DontCare
  sel.memDataRead := mbcNone.io.memDataRead
  sel.bankRom1 := mbcNone.io.bankRom1
  sel.bankRom2 := mbcNone.io.bankRom2
  sel.bankRam := mbcNone.io.bankRam
  sel.ramReadMbc := mbcNone.io.ramReadMbc
  for (m <- Seq(mbcNone.io) ++ mbcs.map(_._2)) {
    m.memEnable := io.cartridge.reqStart
    m.memWrite := io.cartridge.reqWrite
    m.memAddress := io.cartridge.reqAddress
    m.memDataWrite := io.cartridge.reqDataWrite
    m.selectRom := io.cartridge.reqRom
  }
  for ((id, m) <- mbcs) {
    when (id === io.config.mbcType) {
      sel.memDataRead := m.memDataRead
      sel.bankRom1 := m.bankRom1
      sel.bankRom2 := m.bankRom2
      sel.bankRam := m.bankRam
      sel.ramReadMbc := m.ramReadMbc
    }
  }

  // ---- the memory requests (EmuCartridge without the MBC7 direct RAM access)
  io.dataAccess.enable := false.B
  io.dataAccess.write := io.cartridge.reqWrite
  io.dataAccess.selectRom := io.cartridge.reqRom
  io.dataAccess.dataWrite := io.cartridge.reqDataWrite
  io.cartridge.dataIn := io.dataAccess.dataRead

  io.stall := false.B
  val regBusy = RegInit(false.B)
  when (io.dataAccess.valid) {
    regBusy := false.B
  } .elsewhen (io.cartridge.reqEnd && regBusy) {
    io.stall := true.B
  }
  when (io.cartridge.reqStart) {
    regBusy := true.B
    io.dataAccess.enable := true.B
  }

  when (io.cartridge.reqRom) {
    io.dataAccess.address := Cat(Mux(io.cartridge.reqAddress(14), sel.bankRom2, sel.bankRom1), io.cartridge.reqAddress(13, 0))
    io.dataAccess.write := false.B
  } .otherwise {
    io.dataAccess.address := Cat(0.U(6.W), sel.bankRam, io.cartridge.reqAddress(12, 0))
    // no memory access when the mapper answers (RAM disabled, the clock registers) or the cartridge has no RAM
    when (sel.ramReadMbc || !io.config.hasRam) {
      io.dataAccess.enable := false.B
      regBusy := false.B
    }
    when (sel.ramReadMbc) {
      io.cartridge.dataIn := sel.memDataRead
    } .elsewhen (io.config.mbcType === MbcType.Mbc2) {
      // MBC2: 512 x 4 bit, the upper nibble reads as 1s
      io.cartridge.dataIn := Cat(0xF.U(4.W), io.dataAccess.dataRead(3, 0))
    }
  }
}
