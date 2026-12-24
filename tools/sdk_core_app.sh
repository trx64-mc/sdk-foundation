#!/usr/bin/env bash
# T239.3 V-4 (D28 point 3, D31, S11, S12): link the app of one core of this repository from the SDK package alone.
#
#   tools/sdk_core_app.sh <trx64-sdk-x.y.z.tar.gz> <core id> <out dir> [--no-link]     (core id host: the host app, T239.6)     RV_PREFIX (default riscv32-unknown-elf-) names the compiler
#
# The package is unpacked into a fresh temporary directory outside the repository. The core's menu record (cores/<id>/app/desc.toml) is compiled against the [sizes] of its TOML B
# (cores/<id>/app/sdk.toml), then tools/app_build.py of the package makes the driver table and the I/O fragment of the core's TOML A (with the base blocks its TOML B names), the library table
# of the libraries its TOML B names, and links the app: the package's base archives, the sources that depend on the core, those libraries (their sources are the package's, the core's own
# are cores/<id>/app/lib) and the core's descriptor. Results: <out dir>/<id>.app (the image, the name ci/trxapps.sh keeps; tools/pack_large_cor.sh takes it with --app-bin), <id>.map, <id>.elf (the symbols for the emulator), <id>.desc.bin.
# Then the proof of V-4: tools/libtab.py mapcheck on the link map - it holds the sources of the libraries the TOML B names, the core's own library and the base, and no source of a
# library the TOML B does not name and no code of another core. --no-link makes everything but the link (no compiler needed).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tgz="${1:?usage: tools/sdk_core_app.sh <trx64-sdk-x.y.z.tar.gz> <core id> <out dir> [--no-link]}"
core="${2:?core id}"
out="${3:?out dir}"
nolink=""; [ "${4:-}" != "--no-link" ] || nolink=1
tgz="$(cd "$(dirname "$tgz")" && pwd)/$(basename "$tgz")"
RV="${RV_PREFIX:-riscv32-unknown-elf-}"
app="$ROOT/cores/$core/app"
# T239.6: the host is a core too (D1): its TOML B is host/app/sdk.toml (D4), kind = "host": no desc.toml and no --record; its menu record is [app] record of the TOML B (S1), which the package's
# app_build.py compiles into the app (rec/apprec.c); its libraries are in host/app/lib; SDK_APP_SRC names more source directories (a blob such as the recovery slot image is built by the tree's own make)
host=""
if [ "$core" = host ]; then host=1; app="$ROOT/host/app"; [ -f "$app/sdk.toml" ] || { echo "sdk_core_app: host/app has no sdk.toml" >&2; exit 1; }
else [ -f "$app/sdk.toml" ] && [ -f "$app/desc.toml" ] || { echo "sdk_core_app: cores/$core/app has no sdk.toml and desc.toml" >&2; exit 1; }; fi
W="$(mktemp -d "${TMPDIR:-/tmp}/sdkcoreapp.XXXXXX")"
trap 'rm -rf "$W"' EXIT
fail() { echo "sdk_core_app: FAILED: $*" >&2; exit 1; }
case "$W" in "$ROOT"/*) fail "the work directory is inside the repository" ;; esac
mkdir -p "$out"; out="$(cd "$out" && pwd)"

tar -xzf "$tgz" -C "$W"
P="$(echo "$W"/trx64-sdk-*)"
[ -d "$P" ] || fail "no trx64-sdk-* folder in $tgz"
for f in tools/app_build.py tools/libtab.py tools/descrec.py mk/appbuild.mk mk/appflags.mk gateware/shared.toml gateware/host.toml base/SIZED.txt base/linker.x lib/libtrxbase.a; do
  [ -f "$P/$f" ] || fail "the package lacks $f"
done
# T239.6 S2: the archives this app links are the package's (one base for every app): their sha256 are written beside the app, and compared with the reference of the SDK lane when SDK_ARCHIVES_REF names it
( cd "$P/lib" && sha256sum ./*.a ) > "$out/$core.archives" || fail "the sha256 of the package's archives"
[ -s "$out/$core.archives" ] || fail "the package has no archive in lib/"
if [ -n "${SDK_ARCHIVES_REF:-}" ]; then
  [ -s "$SDK_ARCHIVES_REF" ] || fail "SDK_ARCHIVES_REF ($SDK_ARCHIVES_REF) is empty or missing"
  cmp -s "$SDK_ARCHIVES_REF" "$out/$core.archives" || { diff "$SDK_ARCHIVES_REF" "$out/$core.archives" >&2 || true; fail "S2: the archives $core links are not the ones of the SDK lane"; }
fi
# the record of the core against the sizes of its TOML B; the TOML A names its registers by block.property (descrec resolves them), the maps are the package's
args=(--sdk "$P" --toml-b "$app/sdk.toml" --out "$W/out" --src "$app/lib")
if [ -z "$host" ]; then
  python3 -I "$P/tools/descrec.py" compile "$app/desc.toml" "$W/desc.bin" --maps "$P/maps" --sizes "$app/sdk.toml" >/dev/null || fail "the description of $core does not compile from the package"
  cp "$W/desc.bin" "$out/$core.desc.bin"
  args+=(--record "$W/desc.bin")
else
  for d in ${SDK_APP_SRC:-}; do args+=(--src "$d"); done
fi
python3 -I "$P/tools/app_build.py" build "${args[@]}" --dry-run || fail "app_build.py build --dry-run"
# T239.6 S1: the host's record ([app] record of host/app/sdk.toml) compiled against its [sizes] by the package's app_build.py; a package whose app_build.py does not compile it
# (older than T239.6 S1) would link the host without the record its TOML B names
if [ -n "$host" ]; then
  names="$(python3 -I -c 'import sys; sys.path.insert(0, sys.argv[1]); import descrec; print("1" if descrec.toml_loads(open(sys.argv[2]).read()).get("app", {}).get("record") else "")' "$P/tools" "$app/sdk.toml")" || fail "host/app/sdk.toml is not read by the package's descrec.py"
  if [ -n "$names" ]; then
    [ -s "$W/out/rec/apprec.c" ] && grep -q '^APP_RECORD := 1$' "$W/out/build.mk" || fail "the package trx64-sdk-$(sed -n 's/^sdk //p' "$P/VERSION") did not compile the host's record ([app] record of host/app/sdk.toml): its tools/app_build.py is older than T239.6 S1"
  fi
fi
[ -s "$W/out/drv/drvtab.h" ] && [ -s "$W/out/lib/libtab_table.cc" ] && [ -s "$W/out/io.ld" ] || fail "the generated files of the app are missing"
if [ -n "$nolink" ]; then echo "sdk_core_app: $core: generated, not linked (--no-link)"; exit 0; fi
command -v "${RV}gcc" >/dev/null 2>&1 || fail "no ${RV}gcc: the app of $core is linked with the compiler of the build image"
env -i PATH="$PATH" HOME="$W" LANG=C ${APP_EXTRA:+APP_EXTRA="$APP_EXTRA"} python3 -I "$P/tools/app_build.py" build "${args[@]}" >"$W/link.log" 2>&1 || { tail -40 "$W/link.log" >&2; fail "the link of the app of $core"; }
[ -s "$W/out/app.bin" ] && [ -s "$W/out/app.map" ] || fail "app.bin or app.map missing"
# what the package gave and what the repository gave: the base came from the package alone (no dependency file names the repository's own base), only the core's sources are the repository's
if grep -l -F -e "$ROOT/coreapp/" -e "$ROOT/app/" -e "$ROOT/uicore/" "$W"/out/obj/*.d 2>/dev/null; then fail "the build of $core read a source or header of the repository's base: it was not made from the package alone"; fi
python3 -I "$P/tools/libtab.py" mapcheck "$app/sdk.toml" "$W/out/app.map" "$ROOT" || fail "the link map of $core holds more or less than its TOML B names"
# T239.6 S5 (D10): the raw flash, ESP32 and core-load operations are the host's libraries: inputs of the host's link, of no other app's
python3 -I "$P/tools/libtab.py" privcheck "$ROOT/host/app/sdk.toml" "$W/out/app.map" ${host:+--host} || fail "the privileged libraries of the host (flash, esp32, install) and the link map of $core"
if [ -n "$host" ]; then
  # the boot ROM starts the host from the flash slot in Gideon's format: the {dest, length, run} record of hex2bin over the ELF's Intel hex, as the tree's rules.mk makes it (hostapp.app)
  hex2bin="${HEX2BIN:-$ROOT/host-app/tools/hex2bin}"
  [ -x "$hex2bin" ] || fail "no hex2bin ($hex2bin; ci/trxapps.sh builds it): the host's .app record cannot be made"
  "${RV}objcopy" -O ihex "$W/out/app.elf" "$W/out/app.shex" && "$hex2bin" -r "$W/out/app.shex" "$out/$core.app" || fail "the .app record of the host"
else
  cp "$W/out/app.bin" "$out/$core.app"
fi
cp "$W/out/app.map" "$out/$core.map"
[ -n "$host" ] || [ ! -f "$W/out/sdkblocks.txt" ] || cp "$W/out/sdkblocks.txt" "$out/$core.blocks"   # the blocks the build chose: libtab.py mapcheck reads them beside the map
# T239.5 (the emulator step of a core lane): the ELF of the link, whose symbols ue2emu reads for the app (tests/coreapp/emu/core_round.sh)
[ -s "$W/out/app.elf" ] || fail "app.elf missing"
cp "$W/out/app.elf" "$out/$core.elf"
if [ -n "$host" ]; then
  # T239.6 (T221): the version fields. The package's gitinfo.c is the base's, whose own component is coreapp; the host app's is hostapp (host-app/version.toml), as the old build compiled it in. The field TRXVSTAMP of the
  # image and of its ELF takes it here (ci/package.sh patches it again with the run's version, as it does the host gateware (TRXHSTAMP) and bundle (TRXBSTAMP) fields, which must be in the image too)
  for m in TRXVSTAMP TRXHSTAMP TRXBSTAMP; do [ -n "$(python3 -I "$ROOT/tools/stamp_version.py" read "$out/$core.app" --marker "$m")" ] || fail "no $m field in the host image: ci/package.sh could not stamp it"; done
  python3 -I "$ROOT/tools/stamp_version.py" stamp "$out/$core.app" "$out/$core.elf" --marker TRXVSTAMP --version "$("$ROOT/ci/version.sh" hostapp)" >/dev/null || fail "the TRXVSTAMP field of the host image"
fi
blocks="$({ tr '\n' ' ' < "$W/out/blocks.txt"; } 2>/dev/null || true)"
echo "sdk_core_app: ok: $core: $(wc -c < "$out/$core.app" | tr -d ' ') bytes from trx64-sdk-$(sed -n 's/^sdk //p' "$P/VERSION"), blocks: ${blocks:-the TOML A}, link map checked"
