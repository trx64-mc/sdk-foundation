# Licensing of MSX

This repository is licensed under the GNU General Public License version 3 ([LICENSE](LICENSE)), as TRX64U MultiCore and
[trx64-mc/core-example](https://github.com/trx64-mc/core-example) are.

Files copied from elsewhere keep their own notices:

| Files | Licence |
|---|---|
| `blocks/gideon/` | Gideon Zweijtzer's 1541ultimate: GPL-3.0 |
| `blocks/host/hdmi_enc/`, `blocks/icepi/` | hdl-util/hdmi: MIT or Apache-2.0 (the licence files beside them) |
| the other files of `blocks/`, `ci/`, `tools/`, `tests/` | TRX64U MultiCore and [trx64-mc/core-example](https://github.com/trx64-mc/core-example): GPL-3.0 |
| `cores/msx/` | GPL-3.0 unless a file says otherwise |

The MSX core's own files are under the GNU General Public License version 3. Its vendored parts keep their own terms
(`cores/msx/app/data/NOTICE` has the full texts, `PROVENANCE.md` the table):

The 19 changed copies of vendored files (`cores/msx/rtl/msx_package.sv`, `cores/msx/rtl/patched/*.sv`, `*.v`) keep the licence of the file they come from, and each has a first line stating that it was modified, by whom and when
(GPL-3.0 section 5(a), 2026-12-18; for the three tv80 files and `IKAOPLL_op.v` the modification notice of their own licence); the list and the diffs are in `cores/msx/app/data/NOTICE` ("Changed copies"). `tc8566af.sv` is among them (GPL-3.0-only), `tv80.sv`, `tv80_mcode.sv` and `tv80_reg.sv` carry Wallner's licence, `IKAOPLL_op.v` the BSD-2-Clause licence of IKAOPLL.

| Files | Terms |
|---|---|
| the Floppy controller `TC8566AF/` and `modem/` files of `cores/msx/vendor/msx_mister/rtl/peripheral/FDC/` | GPL-3.0-only |
| `rtl/peripheral/tape.sv` | GPL-2.0-or-later (combines under GPL-3.0) |
| the 17 ESE files (`rtl/peripheral/VIDEO/VDP/` 14 files, `megaram.sv`, `scc_wave.sv`, `rtc.sv`) | **No sale and no commercial use without the copyright holder's written permission**, and the notice with every binary: `cores/msx/app/data/ESE-NOTICE`. A `.cor` of this core holds them: it may not be sold or used commercially without that permission. |
| `peripheral/CPU/tv80*.sv` | Daniel Wallner's T80 licence: the notice must be reproduced with every synthesized (bitstream) redistribution: `NOTICE` |
| `peripheral/VIDEO/VDP18/` | Arnim Laeuger's licence (same clause): `NOTICE` |
| `peripheral/SOUND/ikaopll/` | BSD-2-Clause (Raki) |
| `peripheral/jt8255.v` | MIT (Jose Tejada Gomez) |
| the C-BIOS ROMs | BSD-2-clause style, `cores/msx/app/data/CBIOS-LICENSE`; a `.cor` installs the ROMs of its bitstream with that file beside them (record 8) |
| `tools/CreateCRC/vampier.db` | no licence found; removed on the author's request; a `.cor` installs it (record 8) |
| `vdp_access_slots.sv` | no header; Molekula's file, read as GPL-3.0-or-later; its slot tables come from measurements listed in openMSX (GPL-2.0-only); a header is asked of upstream (open), see `NOTICE` |
| `ps2mouse.sv` | no header; a modified copy of Sorgelig's `ps2mouse.v`; read as GPL-2.0-or-later (his MSX-old_MiSTer `MSX.sv`), see `NOTICE` |

**Decided 2026-12-18.** The combination of these files in one bitstream is MSX_MiSTer's own. The ESE terms forbid commercial
use; GPL-3.0 section 10 forbids further restrictions and section 12 says a work that cannot meet the GPL and another obligation at once may not be
conveyed. The conflict is real and is named here. This core is distributed as upstream (MiSTer) distributes it: free and non-commercial, the conflict stated openly in `NOTICE`. No author is contacted; a part is removed if its author objects (D4).
This is a statement of what the headers say, not legal advice.

A `.cor` holds a bitstream made with AMD Vivado from these sources, an app linked from the SDK of TRX64U MultiCore, and in record 8 the C-BIOS ROMs of its
bitstream, `vampier.db`, `NOTICE`, `ESE-NOTICE` and `CBIOS-LICENSE` (`PROVENANCE.md`).
