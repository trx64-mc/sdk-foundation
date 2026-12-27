#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The SDK's cor_pack.py for a .cor of the XC7A100T (MultiCore T53): tools/cor_part.py <the SDK's tools/cor_pack.py> pack-large ... | check FILE

An SDK whose cor_pack knows both parts (cor_pack.PARTS) gets `--fpga xc7a100t`. SDK 0.8.3 and older compare every bitstream with the constant IDCODE_XC7A50T and
write "xc7a50t" into the manifest: there the constant is set to the 100T's IDCODE and pack_large's argument fpga to its name, for this process only. The
50T never runs through here (tools/pack_core.sh)."""
import inspect
import os
import sys

FPGA, IDCODE = "xc7a100t", 0x03631093


def main(argv):
    if len(argv) < 2:
        raise SystemExit(__doc__)
    sys.path.insert(0, os.path.dirname(os.path.abspath(argv[0])))
    import cor_pack
    args = argv[1:]
    if hasattr(cor_pack, "PARTS"):
        return cor_pack.main(args + (["--fpga", FPGA] if args[0] == "pack-large" else []))
    cor_pack.IDCODE_XC7A50T = IDCODE
    pack = cor_pack.pack_large
    sig = inspect.signature(pack)

    def pack_100t(*a, **k):
        b = sig.bind(*a, **k)
        b.arguments["fpga"] = FPGA
        return pack(*b.args, **b.kwargs)
    cor_pack.pack_large = pack_100t
    return cor_pack.main(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
