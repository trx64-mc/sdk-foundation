#!/usr/bin/env python3
"""T358 D13: the updater tells a MultiCore host package from every other package by the host gateware version field `TRXHSTAMP:` in the application
(vendor/gideon update_trx.cc package_manages_cores; tools/stamp_version.py: only host-app/ emits it, a core application has TRXVSTAMP alone).

  check_host_marker.py <hostapp.app>    red unless the host image holds the field (link_host_app in ci/lib.sh calls it on every host link)
  check_host_marker.py --selftest       the check on made-up images, including the one that must be red (ci/lint.sh)
Also red when the updater's key and this one differ."""
import os
import re
import sys

MARK = b"TRXHSTAMP:"


def holds(data):
    return data.count(MARK) >= 1


def updater_key():
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "vendor", "gideon", "software", "application", "update_u2p", "update_trx.cc")
    m = re.search(r'package_manages_cores\(void\)\s*\{(.*?)\n\}', open(src).read(), re.S)
    return re.findall(r'"(TRX[A-Z]STAMP:)"', m.group(1)) if m else []


def main(a):
    if a[:1] == ["--selftest"]:
        assert holds(b"x" * 100 + MARK + b"0.3.7\0"), "an image with the field must pass"
        assert not holds(b"x" * 100 + b"TRXVSTAMP:0.3.7\0"), "a core application (TRXVSTAMP alone) must be red"
        assert not holds(b"/Flash/boot.cfg"), "the old literal is not the marker"
        assert updater_key() == [MARK.decode()], "the updater's key is %r, this check has %r" % (updater_key(), MARK)
        print("ok   host marker check and the updater's key agree")
        return 0
    if len(a) != 1:
        print(__doc__)
        return 2
    if not holds(open(a[0], "rb").read()):
        print("check_host_marker: %s holds no %s: the updater would not take this package for a MultiCore host" % (a[0], MARK.decode()), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
