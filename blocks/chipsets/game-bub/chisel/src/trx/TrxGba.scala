// SPDX-License-Identifier: CERN-OHL-S-2.0
// The Game Boy Advance machine of Game Bub (../../gamebub/gba/, unchanged) with its emulated cartridge, as layer2_gba instantiates it.
// Wired as Game Bub's own SimGba.scala and HandheldGba.scala do.
package trx

import chisel3._
import chisel3.util.{Cat, log2Ceil}
import lib.audio.AudioFilterChain
import lib.mem.{MemoryInterface, PipelineMemoryInterface}
import gba._
import gba.cart.emu.EmulatedCartridge
import gba.ppu.PpuOutput

/**
 * The raw clock runs faster than the machine (layer2's gba_clk, `rawHz`); a pacing lets the machine take a clock only while it owes one:
 * every raw clock adds `paceA / paceB` of a machine clock to its credit, every machine clock takes one. A memory that is late holds the
 * whole machine (`stalled`: the cartridge (ROM, save) and EWRAM, as HandheldGba.scala does); the credit grows meanwhile and the machine
 * catches up at the raw clock's rate afterwards, so its time keeps step with real time within the credit (`maxCredits` at most: beyond
 * it a hold is lost time). Without it the machine fell behind by every hold, by 1 to 7 % in 50 ms windows on the board, and its sound
 * wavered with it (2026-12-11, spec docs/specs/gba.md G13). The machine advances while `run` is high, it owes a clock and no memory is
 * late; while `run` is low the credit is dropped (Freeze and the menu are no debt).
 *
 * The rate: the audio filter runs on the machine's clocks (`audioClock`, the raw clock gated to the clocks after the machine advanced) and
 * gives `outNum / outDen` samples per machine clock; the host takes one sample per frame of its I2S, `frameNum / frameDen` per raw clock
 * (both clocks from the board's one crystal, chisel/generate.sh). The machine's rate is set so the two match exactly: the samples never
 * pile up nor run out in layer2's FIFO. That rate is the Game Boy Advance's 16 x 1024 x 1024 Hz within 0.1 % (64 ppm above it: the host's
 * frames are 48,003 Hz).
 *
 *  - `biosRom`: a synchronous read, the word one clock after `read` (Bios.scala); the 16 KiB lie outside (layer2's block RAM).
 *  - `ewram`: Game Bub's MemoryInterface, 128 Ki halfwords; `enable` is held until `done`; `dataWrite` only valid while requested.
 *  - `rom`: the emulated cartridge's PipelineMemoryInterface, halfword address of up to 32 MiB.
 *  - `backup`: the save memory, byte address of 128 KiB; the read data must stay until the next request.
 *  - `audio`: the APU's output through Game Bub's own filter chain to 16 bit at 48 kHz of machine time, held between the `valid`
 *    pulses; in `audioClock`'s domain.
 */
object TrxGba {
  /** The Game Boy Advance's clock, 16 x 1024 x 1024 Hz: the audio filter is designed for it, the pacing keeps the machine at it */
  val machineHz: Int = 16 * 1024 * 1024
  /** The most machine clocks the pacing owes (about 1 ms): beyond it a hold is lost time */
  val maxCredits: Int = 16383
}

/** `frameNum / frameDen`: the host's audio frames per raw clock; `rawHz`: the raw clock (the cartridge clock counts its seconds) */
class TrxGba(frameNum: Long, frameDen: Long, rawHz: Int) extends Module {
  override def desiredName = "TrxGba"
  val io = IO(new Bundle {
    /** The machine runs (0: held, e.g. Freeze or the menu; the cartridge clock keeps counting) */
    val run = Input(Bool())
    /** The audio filter's clock: the raw clock passing only the clocks after the machine advanced (layer2: a BUFGCE on `enable` delayed
     *  by one raw clock), so the filter sees the machine's time */
    val audioClock = Input(Clock())
    /** Bench control only: the machine takes every clock it can, as before the pacing (0 on the board) */
    val paceOff = Input(Bool())
    /** The pacing granted a machine clock this raw clock (the benches count them) */
    val paceTick = Output(Bool())
    /** The most machine clocks the pacing owed since the reset (the board's measure of the catching up) */
    val lagMax = Output(UInt(log2Ceil(TrxGba.maxCredits + 1).W))
    val cartConfig = Input(new EmulatedCartridge.Config)
    /** The image's size in bytes - 1, as Game Bub's firmware writes it (b24: an image over 16 MiB, for the EEPROM's address decode) */
    val romSize = Input(UInt(25.W))
    /** Buttons, 1 = pressed */
    val keypad = Input(new Keypad.State)
    val ppu = Output(new PpuOutput)
    val audio = Output(new Bundle {
      val left = SInt(16.W)
      val right = SInt(16.W)
      val valid = Bool()
    })
    val biosRom = new BiosRomAccess
    val ewram = Flipped(new MemoryInterface(addressWidth = 17, dataWidth = 16))
    val rom = Flipped(new PipelineMemoryInterface(addressWidth = 24, dataWidth = 16))
    val backup = Flipped(new MemoryInterface(addressWidth = 17, dataWidth = 8))
    /** The cartridge clock (S-3511A): select 0 date, 1 status and time; BCD as Rtc.scala lays them out */
    val rtcDataSelect = Input(UInt(1.W))
    val rtcDataIn = Input(UInt(32.W))
    val rtcDataOut = Output(UInt(32.W))
    val rtcDataWrite = Input(Bool())
    /** An EEPROM or no save turns SRAM at the game's first SRAM access (below) while high; else `cartConfig` as given */
    val saveDetect = Input(Bool())
    /** b7 the game switched to SRAM, b6-5 the type in use (BackupType), b4 its size, b3 the EEPROM's size autodetect, b2 the game wrote
     *  the EEPROM first (no switch any more) */
    val saveFound = Output(UInt(8.W))
    /** A memory was late this clock: the machine is held */
    val stalled = Output(Bool())
    /** The machine's clock enable this clock */
    val enable = Output(Bool())
  })

  val gba = Module(new GBA)
  val cart = Module(new EmulatedCartridge(rawHz))

  // as HandheldGba.scala: the 10-bit APU output shifted to 16 bit, CIC to ~4 x 48 kHz, FIR, interpolated to 48 kHz, DC blocker; here on
  // the machine's clocks (audioClock), so it is designed for the machine's rate
  val audioFilter = withClockAndReset(io.audioClock, reset) {
    Module(new AudioFilterChain(
      inputRateHz = TrxGba.machineHz,
      cicR = (TrxGba.machineHz.toFloat / (4 * 48000)).ceil.toInt,
      dataBits = 16,
      outputRateHz = 48000,
    ))
  }
  val audioShift = audioFilter.dataBits - 10
  audioFilter.io.in(0) := gba.io.apu.left << audioShift
  audioFilter.io.in(1) := gba.io.apu.right << audioShift
  io.audio.left := audioFilter.io.out(0)
  io.audio.right := audioFilter.io.out(1)
  io.audio.valid := audioFilter.io.valid

  // The pacing's rate: machine clocks per raw clock = (host frames per raw clock) / (filter samples per machine clock); the filter's
  // output strobe (AudioFilterChain) gives strobeStep samples per strobeModulo clocks.
  val outNum = BigInt(audioFilter.strobeStep)
  val outDen = BigInt(audioFilter.strobeModulo)
  val paceNum = BigInt(frameNum) * outDen
  val paceDen = BigInt(frameDen) * outNum
  val paceA = paceNum / paceNum.gcd(paceDen)
  val paceB = paceDen / paceNum.gcd(paceDen)
  val machineReal = rawHz.toDouble * paceA.toDouble / paceB.toDouble
  require(paceA < paceB, s"TrxGba: the machine ($paceA / $paceB of the raw clock) cannot be faster than its raw clock")
  require(math.abs(machineReal / TrxGba.machineHz - 1) < 1e-3,
    f"TrxGba: the paced machine runs at $machineReal%.1f Hz, not within 0.1 %% of ${TrxGba.machineHz} Hz")
  println(f"TrxGba: raw clock $rawHz Hz, machine $paceA / $paceB of it = $machineReal%.1f Hz, sound $outNum / $outDen per machine clock")

  val paceAcc = withReset(false.B) { RegInit(0.U(log2Ceil(paceA + paceB + 1).W)) }
  val accNext = paceAcc +& paceA.U
  val tick = accNext >= paceB.U
  paceAcc := Mux(tick, accNext - paceB.U, accNext)
  io.paceTick := tick
  val credits = withReset(false.B) { RegInit(0.U(log2Ceil(TrxGba.maxCredits + 1).W)) }
  val owed = credits =/= 0.U

  val stall = cart.io.stall || gba.io.ewramStall
  val enable = io.run && (owed || io.paceOff) && !stall
  val creditsNext = credits +& tick.asUInt - (enable && owed).asUInt
  credits := Mux(!io.run, 0.U, Mux(creditsNext > TrxGba.maxCredits.U, TrxGba.maxCredits.U, creditsNext))
  val lagMax = RegInit(0.U(log2Ceil(TrxGba.maxCredits + 1).W))
  when (credits > lagMax) { lagMax := credits }
  io.lagMax := lagMax
  gba.io.enable := enable
  gba.io.configGBPlayer := false.B
  gba.io.keypad := io.keypad
  io.ppu := gba.io.ppu
  io.biosRom <> gba.io.biosRom
  io.ewram <> gba.io.ewram
  // no link cable (spec D3): the lines idle as SimGba.scala ties them
  gba.io.link.in.si := false.B
  gba.io.link.in.so := true.B
  gba.io.link.in.sc := true.B
  gba.io.link.in.sd := true.B

  // The save type the game shows, as mGBA's autodetect (src/gba/memory.c: the first access to the SRAM window makes SRAM unless the
  // type is fixed): an image whose library string says EEPROM (or that has none) but whose code was changed to use SRAM (the usual
  // patch of flash-cartridge collections; Minish Cap, 2026-12-11) selects the SRAM window, which a real EEPROM cartridge never answers.
  // Its first selection switches the cartridge to SRAM in that very clock; a write into the EEPROM's window first (every EEPROM
  // transfer starts with one; the BIOS only reads there at boot) keeps the EEPROM instead. Either holds until the machine's reset
  // (the app's load). The select nCS2 comes from a register of the cartridge controller; the other lines of the cartridge bus depend
  // on the clock enable, which depends on the type through the cartridge's stall, so only nCS2 may switch the type in the same clock
  // (the EEPROM's write only sets a register). Therefore a Flash image patched to SRAM, whose first write would have to be told from a
  // Flash command by its address, is not switched, and an image without a save that selects 0x0E005555 first gets SRAM, not Flash.
  import EmulatedCartridge.BackupType
  val cfg = io.cartConfig
  val bus = gba.io.cartridge
  val eepromWindow = Mux(io.romSize(24), bus.reqAddress(23, 7).andR, bus.reqAddress(23))   // as EmulatedCartridge's `addressed`
  val eepromWrite = bus.reqStart && bus.reqRom && bus.reqWrite && eepromWindow
  val sramFound = RegInit(false.B)
  val eepromFound = RegInit(false.B)
  val toSram = io.saveDetect && !sramFound && !eepromFound && !bus.nCS2 &&
    (cfg.backupType === BackupType.Eeprom || cfg.backupType === BackupType.None)
  when (toSram) { sramFound := true.B }
  when (io.saveDetect && !sramFound && eepromWrite) { eepromFound := true.B }
  val useSram = sramFound || toSram
  val useType = Mux(useSram, BackupType.Sram, cfg.backupType)
  val useSize = Mux(useSram, 0.U, cfg.backupSize)
  val cartConfig = WireDefault(cfg)
  cartConfig.backupType := useType
  cartConfig.backupSize := useSize
  io.saveFound := Cat(sramFound, useType.asUInt, useSize, cfg.backupAutodetect, eepromFound, 0.U(2.W))

  cart.io.config := cartConfig
  cart.io.romSize := io.romSize
  cart.io.interfaceEnable := enable
  // no sensors (spec D3): the accelerometer at rest as SimGba.scala, the gyroscope 0 as HandheldGba.scala resets it
  cart.io.imuAccelX := 0x3A0.U
  cart.io.imuAccelY := 0x3A0.U
  cart.io.imuGyroZ := 0.U
  cart.io.rtcDataSelect := io.rtcDataSelect
  cart.io.rtcDataIn := io.rtcDataIn
  cart.io.rtcDataWrite := io.rtcDataWrite
  io.rtcDataOut := cart.io.rtcDataOut
  gba.io.cartridge <> cart.io.interface
  io.rom <> cart.io.rom
  io.backup <> cart.io.backup

  io.stalled := stall
  io.enable := enable
}
