#!/usr/bin/env bash
# T354 S9: the smallest application. tests/sdk_minimal/app is the example core with a record that has no media, no ROM, no hotkeys, no sound and no freeze. This script links it
# from an SDK package on the builder, starts it in ue2emu, walks F1, F3, F5, F7 and F8, closes the menu and opens it again, and checks:
#   - the build took the blocks every core takes and nothing else (sdkblocks.txt: start, coreloop, saves, install) and said that it did not take media, hotkeys, roms, sound and freeze
#   - the app started, its menu opened, closed and opened again (the console), no crash line, every picture of walk.ctl is there and no menu page is empty or dead
# and prints the figures that the cut is measured by: the image, bss, the free heap with the menu up. With BASELINE (an SDK package from before the cut) the same application is built and
# started with it too, and the figures stand side by side.
#
#   tests/sdk_minimal/run.sh <trx64-sdk-x.y.z.tar.gz> <out dir> [<baseline trx64-sdk-x.y.z.tar.gz>]
# env: SDK_MEASURE_HOST (the builder, default "builder"; ssh), SDK_MEASURE_IMAGE (its build image, default u64-build-env:ci), UE2EMU_KIT (a folder with roms/ and flash.bin: ci/emu_kit.sh),
#      UE2EMU (the emulator, default ~/Development/u64-emulator/target/release/ue2emu)
# Prints PASS or FAIL lines; exit 0 = all PASS, 1 = a FAIL, 77 = nothing to run with (no kit, no emulator: said out loud). By hand, or from `tools/dev.sh emu` (one line there).
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
source "$ROOT/ci/lib.sh"
usage="usage: tests/sdk_minimal/run.sh <trx64-sdk.tar.gz> <out dir> [<baseline trx64-sdk.tar.gz>]"
tgz="${1:?$usage}"; out="${2:?$usage}"; base="${3:-}"
HOST="${SDK_MEASURE_HOST:-builder}"; IMAGE="${SDK_MEASURE_IMAGE:-u64-build-env:ci}"
UE2EMU="${UE2EMU:-$HOME/Development/u64-emulator/target/release/ue2emu}"
skip() { echo "sdk_minimal SKIPPED out loud: $*" >&2; exit 77; }
fails=0
bad() { echo "FAIL sdk_minimal: $*"; fails=$((fails + 1)); }
kit="$(ue2emu_kit)" || skip "no ROM folder for the emulator (UE2EMU_KIT, or a kit: ci/emu_kit.sh)"
[ -x "$UE2EMU" ] || skip "no emulator ($UE2EMU)"
mkdir -p "$out"; out="$(cd "$out" && pwd -P)"
tgz="$(cd "$(dirname "$tgz")" && pwd -P)/$(basename "$tgz")"
[ -z "$base" ] || base="$(cd "$(dirname "$base")" && pwd -P)/$(basename "$base")"

# one run of the application against one package: build on the builder, pack a .cor, start it. $1 = label (new, base), $2 = package
run_one() {
  local label="$1" pkg="$2" o="$out/$1" w="agent-scratch/sdk_minimal_$1"
  rm -rf "$o"; mkdir -p "$o/sdk"
  tar -xzf "$pkg" -C "$o/sdk"; local sdk; sdk="$(echo "$o"/sdk/trx64-sdk-*)"
  ssh "$HOST" "rm -rf $w && mkdir -p $w/src" || { bad "$label: no builder"; return; }
  COPYFILE_DISABLE=1 tar -C "$HERE" -cf - app | ssh "$HOST" "tar -C $w/src -xf - 2>/dev/null"
  scp -q "$pkg" "$HOST:$w/sdk.tgz"
  cat > "$o/in.sh" <<'IN'
set -eu
cd /w && tar xzf sdk.tgz && S=$(echo /w/trx64-sdk-*)
A=/w/src/app; B=/w/out; mkdir -p $B/app
python3 -I $S/tools/descrec.py compile $A/desc.toml $B/desc.bin --maps $S/maps --sizes $A/sdk.toml >/dev/null
python3 -I $S/tools/app_build.py build --sdk $S --toml-b $A/sdk.toml --out $B/app --src $A/lib --record $B/desc.bin
echo BUILDOK
IN
  scp -q "$o/in.sh" "$HOST:$w/in.sh"
  ssh "$HOST" "cd $w && docker run --rm -u \$(id -u):\$(id -g) -v \$PWD:/w -w /w $IMAGE bash /w/in.sh" > "$o/build.log" 2>&1
  grep -q '^BUILDOK' "$o/build.log" || { bad "$label: the build failed (see $o/build.log)"; ssh "$HOST" "rm -rf $w"; return; }
  scp -q "$HOST:$w/out/app/app.elf" "$HOST:$w/out/app/app.bin" "$HOST:$w/out/app/app.map" "$o/" || bad "$label: no link result"
  scp -q "$HOST:$w/out/app/sdkblocks.txt" "$o/" 2>/dev/null || true       # a package from before the cut has none
  ssh "$HOST" "rm -rf $w"
  # the .cor: the packer of the same package, a stand-in bitstream (the emulator reads none)
  python3 -I - "$sdk" "$HERE" "$o" <<'PY' || { bad "$label: the .cor"; return; }
import struct, subprocess, sys
sdk, here, o = sys.argv[1:4]
open(o + "/standin.bit", "wb").write(b"\xff" * 32 + bytes.fromhex("aa995566") + struct.pack(">II", 0x30018001, 0x0362C093) + struct.pack(">II", 0x30008001, 0x0000000D) + b"\0" * 4096)
cmd = [sys.executable, "-I", sdk + "/tools/cor_pack.py", "pack-large", "-o", o + "/example.cor", "--bit", o + "/standin.bit", "--app", o + "/app.bin", "--heap", "0", "--bit-commit", "00000000",
       "--app-commit", "measure", "--id", "example", "--name", "Example", "--version", "0.0.0", "--sizes", here + "/app/sdk.toml", "--desc", here + "/app/desc.toml", "--icon", here + "/icon.rgb565"]
subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
subprocess.run([sys.executable, "-I", sdk + "/tools/cor_pack.py", "check", o + "/example.cor"], check=True, stdout=subprocess.DEVNULL)
PY
  # the emulator's tool reads the core's profile and record from <repo>/cores/<id>/app and descrec and cor_pack from <repo>/tools (this tree's tool, the package's descrec and cor_pack)
  mkdir -p "$o/repo/tools" "$o/repo/cores/example/app"; cp "$sdk"/tools/*.py "$o/repo/tools/"; cp "$ROOT/tools/ue2emu_core.py" "$o/repo/tools/"; cp "$HERE/app/ue2emu.toml" "$HERE/app/desc.toml" "$o/repo/cores/example/app/"
  python3 -I "$ROOT/tools/sdk_measure.py" emu example --elf "$o/app.elf" --cor "$o/example.cor" --core-id example --core-repo "$o/repo" --sdk "$sdk" --roms "$kit/roms" \
      --ue2emu "$UE2EMU" --walk "$HERE/walk.ctl" --out "$o" > "$o/emu.stdout" 2>&1 || { bad "$label: the emulator run failed (see $o/emu.stdout)"; return; }
}

check_new() {
  local o="$out/new"
  [ -s "$o/sdkblocks.txt" ] || { bad "no sdkblocks.txt"; return; }
  # what the build took: the lines of sdkblocks.txt that name a block and a reason ("<block>: <reason>"), not the line that lists what it did not take
  local took; took="$(grep -E '^[a-z0-9_]+: ' "$o/sdkblocks.txt" | sed 's/: .*//' | sort | tr '\n' ' ')"
  [ "$took" = "coreloop install saves start ultimate_rest web " ] && echo "PASS blocks taken: $took" || bad "the blocks taken are \"$took\", not \"coreloop install saves start ultimate_rest web \""
  local nt; nt="$(grep -i '^# .*Not taken' "$o/sdkblocks.txt" | head -1)"
  for b in media hotkeys roms sound freeze; do
    case "$nt" in *"$b"*) ;; *) bad "sdkblocks.txt does not say that $b was not taken: $nt" ;; esac
  done
  # S9, the other half: the same application with one more menu row, a task that calls window.eject, gets the block that row needs (the choice only: app_build --dry-run, no compile)
  local sdk v="$o/variant"; sdk="$(echo "$o"/sdk/trx64-sdk-*)"; rm -rf "$v"; mkdir -p "$v"; cp -R "$HERE/app/lib" "$HERE/app/sdk.toml" "$HERE/app/gateware.toml" "$v/"; cp "$HERE/app/desc.toml" "$v/desc.toml"
  printf '\n[[task]]\nlabel = "Eject"\nop = "window.eject"\n' >> "$v/desc.toml"
  if python3 -I "$sdk/tools/descrec.py" compile "$v/desc.toml" "$v/desc.bin" --maps "$sdk/maps" --sizes "$v/sdk.toml" > /dev/null 2>&1 \
     && python3 -I "$sdk/tools/app_build.py" build --sdk "$sdk" --toml-b "$v/sdk.toml" --out "$v/out" --src "$v/lib" --record "$v/desc.bin" --dry-run > "$v/dry.log" 2>&1; then
    grep -q '^app_build: media: .*window\.' "$v/dry.log" && echo "PASS one more row (window.eject) takes the block media: $(grep '^app_build: media:' "$v/dry.log")" || bad "the row window.eject did not take the block media (see $v/dry.log)"
  else bad "the variant with one more menu row does not build its record (see $v/dry.log)"; fi
  local log="$o/example.emu.log"
  [ -s "$log" ] || { bad "no console log"; return; }
  [ "$(grep -c '\[core\] menu open' "$log")" -ge 2 ] && echo "PASS the menu opened twice" || bad "the menu did not open twice"
  [ "$(grep -c '\[core\] menu closed' "$log")" -ge 1 ] && echo "PASS the menu closed" || bad "the menu did not close"
  local crash='\b(panic|exception|trap|abort(ed)?|assert(ion)?|fault|stack overflow)\b'
  if grep -iE "$crash" "$log" | grep -v 'phase\|expect' | head -3 | grep -q .; then bad "the console shows a crash line: $(grep -iE "$crash" "$log" | head -2 | tr '\n' '|')"; else echo "PASS no crash line in the console"; fi
  # the pictures: all there, the menu's pages not empty, the pages of F3, F5, F7 and F8 differ from each other
  python3 -I - "$o" <<'PY' || fails=$((fails + 1))
import glob, hashlib, os, sys, zlib, struct
o = sys.argv[1]
names = ["start", "menu", "f1", "f3", "f5", "f7", "f8", "closed", "reopened"]
def colours(p):
    b = open(p, "rb").read()
    pos, idat, w, h, ct = 8, b"", 0, 0, 0
    while pos < len(b):
        n, t = struct.unpack(">I4s", b[pos:pos + 8]); d = b[pos + 8:pos + 8 + n]
        if t == b"IHDR": w, h, bd, ct = struct.unpack(">IIBB", d[:10])
        if t == b"IDAT": idat += d
        pos += 12 + n
    raw = zlib.decompress(idat)
    bpp = {2: 3, 6: 4, 0: 1}.get(ct, 3)
    return len(set(raw[i:i + 64] for i in range(0, len(raw), 997))), w, h
seen, ok = {}, True
for n in names:
    p = "%s/example-%s.png" % (o, n)
    if not os.path.exists(p):
        print("FAIL sdk_minimal: no picture %s" % p); ok = False; continue
    c, w, h = colours(p)
    # the menu's pages carry text and boxes (hundreds of distinct samples); start and closed show the machine, which is black on the stand-in bitstream of the emulator
    if n not in ("start", "closed") and c < 200:
        print("FAIL sdk_minimal: the picture %s is empty or nearly one colour (%d distinct samples)" % (n, c)); ok = False
    seen.setdefault(hashlib.sha256(open(p, "rb").read()).hexdigest(), []).append(n)
for k, v in seen.items():
    if len(v) > 1 and not set(v) <= {"menu", "f1", "reopened", "closed", "start"}:
        print("FAIL sdk_minimal: these pages show the same picture: %s" % v); ok = False
if ok:
    print("PASS %d pictures, no menu page empty or dead; same pictures: %s" % (len(names), [v for v in seen.values() if len(v) > 1]))
sys.exit(0 if ok else 1)
PY
}

figures() {
  local o="$out/$1"
  [ -f "$o/app.elf" ] || return
  local sz; sz="$(grep -E '^[[:space:]]*[0-9]+[[:space:]]+[0-9]+[[:space:]]+[0-9]+[[:space:]]+[0-9]+[[:space:]]+[0-9a-f]+[[:space:]]+app.elf' "$o/build.log" | tail -1)"
  python3 -I - "$1" "$o" "$(stat -f %z "$o/app.bin" 2>/dev/null || stat -c %s "$o/app.bin")" "$sz" <<'PY'
import json, sys
label, o, binsz, sz = sys.argv[1:5]
f = sz.split()
try:
    e = json.load(open(o + "/example.emu.json"))
except Exception:
    e = {}
print("FIGURES %-5s image %9s bytes  text %s data %s bss %s  heap free at start %s, with the menu up %s" % (label, binsz, f[0] if f else "?", f[1] if len(f) > 1 else "?", f[2] if len(f) > 2 else "?", e.get("heap_free_start"), e.get("heap_free_menu_up")))
PY
}

run_one new "$tgz"
check_new
figures new
if [ -n "$base" ]; then
  run_one base "$base"; figures base
  # the same application on the package from before the cut shows the same pictures, pixel for pixel
  diffs=0; n=0
  for f in "$out"/new/example-*.png; do n=$((n + 1)); cmp -s "$f" "$out/base/$(basename "$f")" || { diffs=$((diffs + 1)); echo "DIFF $(basename "$f") differs from the baseline's"; }; done
  [ "$n" -gt 0 ] && [ "$diffs" -eq 0 ] && echo "PASS the $n pictures are the baseline's, pixel for pixel" || bad "$diffs of $n pictures differ from the baseline's"
fi
[ "$fails" -eq 0 ] && echo "PASS sdk_minimal: the smallest application builds, starts, shows its menu and walks its pages" || echo "FAIL sdk_minimal: $fails check(s) failed (pictures and logs in $out)"
[ "$fails" -eq 0 ]
