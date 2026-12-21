// SPDX-License-Identifier: CERN-OHL-S-2.0
// The Game Boy / Game Boy Color machine of Game Bub (../../gamebub/, unchanged) as the block layer2_gameboy instantiates.
package trx

import chisel3._
import lib.audio.AudioFilterChain
import gameboy._
import gameboy.apu.ApuOutput
import gameboy.cart.emu._
import gameboy.cpu.Cpu
import gameboy.ppu.PpuOutput

/**
 * One clock: the machine's 8 MHz clock (8.388608 MHz nominal; `clockRate` in Hz calibrates the MBC3 clock, which counts this clock).
 * The machine advances while `run` is high and no cartridge request is late (`stalled`). The boot ROM and the cartridge's memory are
 * outside: `bootRom` is a synchronous read (data one clock after `read`), `dataAccess` the request/answer of TrxCartridge.
 * `audio` is the APU's output through Game Bub's own filter chain (lib/audio, as its HandheldGameboy.scala uses it): 16 bit at 48 kHz
 * of this clock, held between the `valid` pulses, so the receiving clock domain can take it on a toggle.
 */
class TrxGameboy(clockRate: Int) extends Module {
  override def desiredName = "TrxGameboy"
  val io = IO(new Bundle {
    /** The machine runs (0: held, e.g. Freeze or the menu; the MBC3 clock keeps counting) */
    val run = Input(Bool())
    /** Game Boy Color mode; hold it steady while the machine is out of reset */
    val isCgb = Input(Bool())
    val cartConfig = Input(new EmuCartConfig)
    /** Buttons, 1 = pressed */
    val joypad = Input(new JoypadState)
    val ppu = new PpuOutput
    val apu = new ApuOutput
    val audio = Output(new Bundle {
      val left = SInt(16.W)
      val right = SInt(16.W)
      val valid = Bool()
    })
    val bootRom = new BootRomAccess
    val dataAccess = new EmuCartridgeDataAccess
    val rtcAccess = new Mbc3RtcAccess
    /** A cartridge request was late this clock: the machine is held */
    val stalled = Output(Bool())
    /** The machine's clock enable this clock */
    val enable = Output(Bool())
    /** The CPU's registers (the benches read them; unused on the board, synthesis removes them) */
    val cpuDebug = Output(new Cpu.DebugState)
  })

  val gb = Module(new Gameboy(Gameboy.Configuration(skipBootrom = false)))
  val cart = Module(new TrxCartridge(clockRate))

  val enable = io.run && !cart.io.stall
  gb.io.clockConfig.enable := enable
  gb.io.clockConfig.provide8Mhz := true.B
  gb.io.isCgb := io.isCgb
  gb.io.joypad := io.joypad
  io.ppu <> gb.io.ppu
  io.apu <> gb.io.apu
  io.bootRom <> gb.io.bootRom
  // no link cable (spec: later): the input idles high, no external clock
  gb.io.serial.in := true.B
  gb.io.serial.clockIn := true.B

  cart.io.config := io.cartConfig
  cart.io.cartridge <> gb.io.cartridge
  io.dataAccess <> cart.io.dataAccess
  io.rtcAccess <> cart.io.rtcAccess

  // as HandheldGameboy.scala: the 10-bit APU output shifted to 16 bit, CIC to ~4 x 48 kHz, FIR, interpolated to 48 kHz, DC blocker
  val audioFilter = Module(new AudioFilterChain(
    inputRateHz = clockRate,
    cicR = (clockRate.toFloat / (4 * 48000)).ceil.toInt,
    dataBits = 16,
    outputRateHz = 48000,
  ))
  val audioShift = audioFilter.dataBits - 10
  audioFilter.io.in(0) := gb.io.apu.left << audioShift
  audioFilter.io.in(1) := gb.io.apu.right << audioShift
  io.audio.left := audioFilter.io.out(0)
  io.audio.right := audioFilter.io.out(1)
  io.audio.valid := audioFilter.io.valid

  io.stalled := cart.io.stall
  io.enable := enable
  io.cpuDebug := gb.io.cpuDebug
}
