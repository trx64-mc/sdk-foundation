#!/usr/bin/env python3
"""T104.2 S12: does an application image fit the flash slot the TRX64 Ultimate's boot ROM starts it from?

The boot ROM (host/bootrom/bootrom.c, APPL_SLOT_50T / APPL_SLOT_100T) copies the record at the application's address - {dest, length, run}, little
endian, 12 bytes, then `length` bytes of data - and refuses a length above the slot less the record: 0x1E0000 - 12 on a 50T (application at 0x220000),
0x1C0000 - 12 on a 100T (0x3C0000). An `.app` is that record and its data, so the file is 12 + length bytes. Checked here: the header and the file agree,
and the length fits the limit (default: the 50T slot; the host application is one image for both parts and is checked against the 100T slot, `0x1BFFF4`).
The line always says what is left in each part's slot.

    tools/check_app_size.py coreapp.app [limit]      exit 0 and a line "... N bytes of data, M left in the slot" / exit 1

T355: a packed host application (tools/hostpack.py) is checked for both numbers: the packed image against the slot (as above) and the unpacked application against the RAM
below the stub and the application's RAM region; the whole of it unpacked and compared with its check words.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hostpack  # noqa: E402

SLOT = 0x1E0000                  # the 50T application slot (flashregion.h)
SLOT_100T = 0x1C0000             # the 100T application slot
HEADER = 12
LIMIT = SLOT - HEADER
LIMIT_100T = SLOT_100T - HEADER


def check(data, limit=LIMIT):
    """(ok, message)."""
    if hostpack.is_packed(data):
        try:
            d = hostpack.check_image(data, limit + HEADER)
        except hostpack.PackError as e:
            return False, "packed host application: %s" % e
        room = d["dest"] - hostpack.STUB_STACK - hostpack.OVERSHOOT - d["out_addr"] - d["out_len"]
        return True, ("packed host application: %d bytes of data in the slot's %d, %d left; unpacks to %d bytes at 0x%X (%d bytes below the stub, RAM ends 0x%X)" % (
            d["length"], limit, limit - d["length"], d["out_len"], d["out_addr"], room, hostpack.APP_RAM_END))
    if len(data) < HEADER:
        return False, "%d bytes: not even the %d byte record" % (len(data), HEADER)
    dest, length, run = struct.unpack("<III", data[:HEADER])
    if len(data) != HEADER + length:
        return False, "the record says %d bytes of data but the file holds %d" % (length, len(data) - HEADER)
    if length > limit:
        return False, "%d bytes of data, %d over the slot's %d" % (length, length - limit, limit)
    return True, "%d bytes of data (dest 0x%X, run 0x%X); the slot takes %d, %d of it unused in this image; left in the 50T slot %d, in the 100T slot %d" % (
        length, dest, run, limit, limit - length, LIMIT - length, LIMIT_100T - length)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    limit = int(argv[2], 0) if len(argv) > 2 else LIMIT
    with open(argv[1], "rb") as f:
        ok, msg = check(f.read(), limit)
    print("%s: %s" % (argv[1], msg), file=sys.stdout if ok else sys.stderr)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
