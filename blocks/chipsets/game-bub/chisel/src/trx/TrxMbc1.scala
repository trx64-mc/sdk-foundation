// SPDX-License-Identifier: CERN-OHL-S-2.0
// Derived from Game Bub's gameboy/cart/emu/Mbc1.scala (commit db5a26e9, ../../gamebub/FROM).
// Change: the RAM bank is BANK2 only in mode 1; in mode 0 every RAM access goes to bank 0 (gb-ctr; Mooneye emulator-only/mbc1/ram_256kb
// and bits_mode, which Game Bub's Mbc1 fails: it always used BANK2).
package trx

import chisel3._
import chisel3.util._
import gameboy.cart.emu.MbcIo

/** MBC1 */
class TrxMbc1 extends Module {
  val io = IO(new MbcIo())

  val ramEnable = RegInit(false.B)
  val bank1 = RegInit(1.U(5.W))
  val bank2 = RegInit(0.U(2.W))
  val mode = RegInit(false.B)

  when (io.memEnable && io.memWrite && io.selectRom) {
    switch (io.memAddress(14, 13)) {
      is (0.U) { ramEnable := io.memDataWrite(3, 0) === "b1010".U }
      is (1.U) {
        val bank = io.memDataWrite(4, 0)
        bank1 := Mux(bank === 0.U, 1.U, bank)
      }
      is (2.U) { bank2 := io.memDataWrite(1, 0) }
      is (3.U) { mode := io.memDataWrite(0) }
    }
  }

  io.bankRom1 := Mux(mode, bank2 << 5, 0.U)
  io.bankRom2 := Cat(bank2, bank1)
  io.bankRam := Mux(mode, bank2, 0.U)

  // If RAM is disabled, just read 0xFF
  io.memDataRead := 0xFF.U
  io.ramReadMbc := !ramEnable
}
