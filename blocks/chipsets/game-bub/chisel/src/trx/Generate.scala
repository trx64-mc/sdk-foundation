// SPDX-License-Identifier: CERN-OHL-S-2.0
package trx

import _root_.circt.stage.ChiselStage

/** `Generate <top> <clocks> <ChiselStage args...>`: the Verilog of one top (../generate.sh runs it). <clocks>: gameboy the clock rate in
 *  Hz; gba `<num>/<den>@<raw Hz>`, the host's audio frames per raw clock and the raw clock's rate (generate.sh reads them from the MMCMs). */
object Generate extends App {
  val top = args(0)
  val gen = top match {
    case "gameboy" => val rate = args(1).toInt; () => new TrxGameboy(rate)
    case "gba" =>
      val Array(frac, hz) = args(1).split("@")
      val Array(num, den) = frac.split("/").map(_.toLong)
      () => new TrxGba(num, den, hz.toInt)
    case other => sys.error(s"Generate: no top $other")
  }
  ChiselStage.emitSystemVerilogFile(
    gen(),
    args.drop(2),
    firtoolOpts = Array(
      // plain Verilog that Vivado, Verilator, Icarus and yosys all read
      "--lowering-options=disallowLocalVariables,disallowPackedArrays,locationInfoStyle=none",
      "--disable-all-randomization",
    )
  )
}
