#!/usr/bin/env bash
# The core application switches the keyboard board's LED chain on (MultiCore spec T290 D4): the large-core host block keeps the chain dark until the application
# writes 0xB1 to IO 0x101009FF. Runs a real core application in the emulator and looks for that write in its register log.
#   tests/ui/led_chain.sh <app>        UE2EMU: the emulator command (default ci/ue2emu.sh)
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
app="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
[ -s "$app" ] || { echo "led_chain: no application $app" >&2; exit 2; }
w="$(mktemp -d)"; trap 'rm -rf "$w"' EXIT
printf 'wait 1000\nquit\n' > "$w/script.txt"
cd "$w"
"${UE2EMU:-$root/ci/ue2emu.sh}" run --board c64u --caps 25E40202 --trx-io on --firmware "$app" --c64 none --core "$root/cores/vc20/app/ue2emu.toml" \
  --handover video=720p --flash "$w/flash.bin" --headless --speed max --log io --script "$w/script.txt" > "$w/io.log" 2>&1 || { tail -20 "$w/io.log" >&2; echo "led_chain: the emulator failed" >&2; exit 1; }
grep -q '^io W ' "$w/io.log" || { echo "led_chain: the log holds no register write, so it proves nothing" >&2; exit 1; }
last="$(grep -E '^io W 0x101009ff ' "$w/io.log" | tail -1 || true)"
case "$last" in
  "io W 0x101009ff 0xb1 "*) echo "led_chain: ok, the application switched the LED chain on" ;;
  "") echo "led_chain: FAIL, the application never wrote 0x101009FF: every LED of the keyboard board stays dark in a core with the gate" >&2; exit 1 ;;
  *) echo "led_chain: FAIL, the last write is: $last" >&2; exit 1 ;;
esac
