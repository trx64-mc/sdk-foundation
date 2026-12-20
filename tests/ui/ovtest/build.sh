#!/bin/bash
# The test app of the overlay features (T256 S3, S5, S10; T239.5 D19: the overlay service is the base's, so the test library runs only in the SDK lane). It is linked into the SDK's own example app
# (app/sdkpkg/example in the package), not into a core's app: the example's TOML B with tests/ui/ovtest/library.toml appended (base 4.0 loads no library file, T239.3 D58), linked from the SDK
# package as `make app` of the example links it (its TOML A gateware/example.toml, its record app/desc.toml, its sources example/ and this folder).
# Result: tests/ui/build/example_ovtest.app, the image tests/ui/emu.py runs for a feature with `# core: vc20+ovtest` (OVTEST_APP= names another); tests/ui/fixtures.py make_ovtest_cor packs the UI
# TOML of the test element (ovtest.toml) into the .cor beside it. The machine is the emulator profile vc20 (cores/vc20/app/ue2emu.toml): the example has no profile of its own and no picture, so the build adds the picture and freeze sections of video_desc.toml to a copy of its
# description and the machine and video blocks of video_gateware.toml to a copy of its TOML A (the two registers the layer-core scenarios S5 read; the profile's registers sit at the same offsets). The RISC-V
# compiler is the build image's, so run it where the SDK lane runs, or with RV_PREFIX=<your riscv32 toolchain>-.
#   tests/ui/ovtest/build.sh <trx64-sdk-x.y.z.tar.gz> [out file]     (default tests/ui/build/example_ovtest.app)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
tgz="${1:?usage: tests/ui/ovtest/build.sh <trx64-sdk-x.y.z.tar.gz>}"
tgz="$(cd "$(dirname "$tgz")" && pwd)/$(basename "$tgz")"
RV="${RV_PREFIX:-riscv32-unknown-elf-}"
fail() { echo "ovtest build: FAILED: $*" >&2; exit 1; }
command -v "${RV}gcc" >/dev/null 2>&1 || fail "no ${RV}gcc: the test app is linked with the compiler of the build image"
W="$(mktemp -d "${TMPDIR:-/tmp}/ovtest.XXXXXX")"
trap 'rm -rf "$W"' EXIT
tar -xzf "$tgz" -C "$W"
P="$(echo "$W"/trx64-sdk-*)"
[ -d "$P/example/app" ] || fail "no example/app in $tgz"
# the example's TOML B with the test library appended, and the menu record file it names (menu = "../menu.toml" is relative to the TOML B)
mkdir -p "$W/app" "$W/gateware"
cp "$P/example/gateware/"* "$W/gateware/"
{ echo; cat "$HERE/video_gateware.toml"; } >> "$W/gateware/example.toml"
{ echo 'toml_a = "../gateware/example.toml"'; cat "$P/example/app/desc.toml"; echo; cat "$HERE/video_desc.toml"; } > "$W/app/desc.toml"
# T335: the .cor of the emulator profile (vc20, ID VC20) carries this very description, so the app starts the core it is given: the example's identity becomes the profile's, and the test element is in it
sed -i.bak -e 's/^id = "EXMP"/id = "VC20"/' -e 's/^name = "Example"/name = "VIC-20"/' -e 's/^title = "Example core"/title = "VIC-20"/' -e 's/^short_title = "EXMP"/short_title = "VC20"/' -e 's/^folder = "example"/folder = "vc20"/' "$W/app/desc.toml" && rm -f "$W/app/desc.toml.bak"
grep -q '^id = "VC20"' "$W/app/desc.toml" || fail "the example's description has no identity line to change"
{ echo; cat "$HERE/ovtest.toml"; } >> "$W/app/desc.toml"
cp "$P/example/app/toml_b.toml" "$W/app/toml_b.toml"
cp "$P/example/menu.toml" "$W/menu.toml"
{ echo; cat "$HERE/library.toml"; } >> "$W/app/toml_b.toml"
# T335: the hooks of the test core are counted by ovtest.hooks (freeze_start, menu_closed). A core has one hooks table (the export corehooks of its hooks library, api.md 9.7), so the example's library
# takes ovtest's table in place of its own: a copy of example.cc whose table is ovtest.cc's `ovtest_hooks`, found first through --src
mkdir -p "$W/over"
grep -q '^static const CoreHooks hooks = ' "$P/example/example.cc" && grep -q 'offsetof(CoreHooks, start) } };$' "$P/example/example.cc" || fail "the example's library has no hooks table of the form build.sh replaces"
sed -e 's|^static const CoreHooks hooks = .*|extern "C" const CoreHooks ovtest_hooks;|' -e 's|&hooks, (uint32_t)offsetof(CoreHooks, start) } };$|\&ovtest_hooks, (uint32_t)sizeof(CoreHooks) } };|' "$P/example/example.cc" > "$W/over/example.cc"
cp "$P/example/greet.h" "$W/over/"
grep -q 'ovtest_hooks, (uint32_t)sizeof(CoreHooks)' "$W/over/example.cc" || fail "the copy of the example's library has no table of ovtest"
cd "$P/example"
python3 -I "$P/tools/descrec.py" compile "$W/app/desc.toml" "$W/desc.bin" --maps "$P/maps" --maps "$W/gateware" --sizes "$W/app/toml_b.toml" >/dev/null || fail "the description of the example does not compile from the package"
env -i PATH="$PATH" HOME="$W" LANG=C RV_PREFIX="$RV" nice -n 15 python3 -I "$P/tools/app_build.py" build --sdk "$P" --toml-a "$W/gateware/example.toml" --maps "$W/gateware" --toml-b "$W/app/toml_b.toml" \
  --out "$W/out" --src "$W/over" --src app --src . --src "$HERE" --record "$W/desc.bin" > "$W/link.log" 2>&1 || { tail -40 "$W/link.log" >&2; fail "the link of the example with ovtest"; }
[ -s "$W/out/app.bin" ] || fail "app.bin missing"
grep -q 'ovtest\.o' "$W/out/app.map" || fail "the link map holds no ovtest.o"
dst="${2:-$HERE/../build/example_ovtest.app}"
mkdir -p "$(dirname "$dst")"
cp "$W/desc.bin" "${dst%.app}.desc"                # the compiled description: tests/ui/fixtures.py packs it into the .cor of the test core
# the emulator loads an ELF or an .app record file (dest, length, start; ue2emu loader.rs), not the raw image app_build.py makes (linked to 0x30000, crt0 first): one record, started at its first byte
python3 -I - "$W/out/app.bin" "$dst" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
d += b"\0" * (-len(d) % 4)
open(sys.argv[2], "wb").write(struct.pack("<III", 0x30000, len(d), 0x30000) + d)
PY
# T335 S4: the test application that takes the picture and returns without giving it back (screenapp/): built against the same package, beside the image; fixtures.py puts it into the core's apps folder
mkdir -p "$W/sa" && cp "$HERE/screenapp/screenapp.cc" "$HERE/screenapp/Makefile" "$W/sa/"
make -C "$W/sa" SDK="$P" RV_PREFIX="$RV" > "$W/sa.log" 2>&1 || { tail -30 "$W/sa.log" >&2; fail "the build of the test application screenapp"; }
cp "$W/sa/screenapp.u2a" "$(dirname "$dst")/screenapp.u2a"
ls -l "$dst" "$(dirname "$dst")/screenapp.u2a"
