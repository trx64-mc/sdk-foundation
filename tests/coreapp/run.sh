#!/usr/bin/env bash
# Native tests of the core-application blueprint (T93), after the pattern of tests/hostapp/run.sh (T101): the logic of
# coreapp/src is compiled on the Mac against stubs, no board. Negative controls (T174 D5.4, Alex 2026-11-08) exist only for the tests of flash
# operations and of persistence (settings, saves, mounts, write-back; ci/controls.allow.d/coreapp.allow): the product source is copied, one
# expression is broken on purpose with sed, the same test is built against the broken copy and must FAIL. The product tree is never touched.
#
#   tests/coreapp/run.sh            all tests and the controls of flash and persistence
#   CA_GROUP=<core>|cross|shared tests/coreapp/run.sh    one group of units (T174 D3, cores.txt; ci/apptests.sh runs one suite per group)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="$ROOT/coreapp/src"
CORES="$ROOT/coreapp/cores"
HA="$ROOT/host/app/lib"; HAB="$ROOT/coreapp/src"
TST="$ROOT/tests/coreapp"
T="$(mktemp -d)"
source "$ROOT/tests/parallel.sh"
source "$ROOT/tests/hostgen.sh"     # T239.3 V-3b: the I/O bases and the table of the base blocks from the TOML A of the host, on CPATH (no default in iomap.h, u2p.h, descrec.cc)
source "$ROOT/tests/ctlcache.sh"   # T100 D13, D14: every test program and control is a unit, served from the cache when what it reads is unchanged
source "$ROOT/tests/keepgoing.sh"; kg_wrap cc_block   # run is wrapped where it is defined
CC_SUITE=coreapp
# T174 D3: groups. CA_GROUP=all (default) runs every unit; CA_GROUP=<core>|cross|shared runs only the units of that group (ci/apptests.sh suites
# coreapp:<core>, coreapp:cross, coreapp). A unit is in the group of the one core whose files (tests/coreapp/cores.txt) its sources name, `cross` when it
# names several cores or reads the cores at run time (RUNTIME_CROSS), `shared` when it names none. Every dependency the compiler lists for a unit is
# checked against its group (ca_check, called from the key functions of run and control_job): a unit that includes a file of another core fails the suite.
CA_GROUP="${CA_GROUP:-all}"
RUNTIME_CROSS=" test_noflash.cc "   # reads coreapp/cores at run time (tests/ctlcache.py RUNTIME_READS)
eval "ca_owner() { CA_O=''; case \"\$1\" in $(awk -F'[: ]+' '/^[a-z0-9_]+:/ { printf "%s", ""; for (i = 2; i <= NF; i++) printf "%s%s", (i > 2 ? "|" : ""), $i; printf ") CA_O=%s;; ", $1 }' "$TST/cores.txt") esac; }"
ca_dephook() { ca_check "$CA_CUR_GROUP" "$CA_CUR_NAME" || : > "$T/ca_bad"; }   # tests/ctlcache.sh calls it with the unit's -MM listing on stdin
CC_DEPS_HOOK=ca_dephook
ca_in() { [ "$CA_GROUP" = all ] || [ "$CA_GROUP" = "$1" ]; }
# T239.5 D4: CA_UNITS="<unit> ..." runs only the named units (the tests a core's TOML B names for one step of its lane: tools/libtab.py tests); a control is a unit of its own
# and runs only when it is named too. Every named unit must be one this harness runs in the group, else the run fails (a TOML B that names a test nobody wrote). Empty: every unit.
CA_UNITS="${CA_UNITS:-}"
ca_unit() { [ -z "$CA_UNITS" ] && return 0; case " $CA_UNITS " in *" $1 "*) echo "$1" >> "$T/ca_units_done"; return 0 ;; esac; return 1; }
ca_group() {   # ca_group TESTFILE SRC... : prints the group
  local f g="" o
  # T239.5: a unit built as a core's own app (vc20app sets CA_APP) is in that core's group: its lane runs it (CA_GROUP=<core>), the shared suite does not
  [ -z "${CA_APP:-}" ] || { echo "$CA_APP"; return; }
  case "$RUNTIME_CROSS" in *" $1 "*) echo cross; return ;; esac
  shift
  for f in "$@"; do
    ca_owner "${f##*/}"; o="$CA_O"; [ -n "$o" ] || continue
    if [ -z "$g" ]; then g="$o"; elif [ "$g" != "$o" ]; then echo cross; return; fi
  done
  echo "${g:-shared}"
}
ca_check() {   # ca_check GROUP NAME : the -MM listing on stdin; refuses a dependency owned by another core than the group's
  local g="$1" f
  while IFS= read -r f; do
    ca_owner "${f##*/}"; [ -n "$CA_O" ] || continue
    case "$f" in */coreapp/cores/*) ;; *) continue ;; esac
    [ "$g" = cross ] || [ "$CA_O" = "$g" ] || { echo "coreapp: unit $2 is in group $g but lists $f of core $CA_O (tests/coreapp/cores.txt)" >&2; return 1; }
  done < <(tr ' ' '\n' | grep '/coreapp/cores/' || true)
}
trap 'pjob_kill; cc_summary; rm -rf "$T"' EXIT
CXX="${CXX:-c++}"
FLAGS="-std=gnu++11 -Wall -Wno-unused-function -fno-exceptions -pthread"
PASS=0
# the shared base every core application links, and the one descriptor each blueprint core adds to it
BASEL="configlist.cc appops.cc board_stubs.cc libfiles.cc appindex_stub.cc t64.cc boot.cc cor.cc sha256_cc.cc contrib.cc bindcheck.cc settings_ops.cc memops.cc romfind.cc roms_block.cc romsx.cc corefolder.cc settings.cc cfgfile.cc video.cc videomode.cc edid.cc picture.cc picmodes.cc volume.cc tone.cc sound_block.cc baseset.cc hookhost.cc hotkeys.cc hotkeys_block.cc keysin.cc home.cc ops.cc ops_glue.cc exec.cc video_stub.cc regset.cc engines.cc ledload.cc winslot.cc sectors.cc mediamounts.cc media_block.cc mediax.cc configstart.cc amiga_ffs.cc folderhd.cc folderhd_fold.cc folderhd_exports.cc romset.cc mousesink.cc mouse_exports.cc rawkeys.cc pad.cc hidpad.cc pad_ops.cc padwiz.cc pad_exports.cc padkeys.cc padkeys_exports.cc libtab_native.cc libtab_blocks.cc fbwin.cc kickstart.cc newfile.cc textcopy.cc newdisk.cc writeback.cc writeback_crt.cc save_block.cc menubuild.cc menutree.cc coretour.cc tour.cc instfiles.cc instcore.cc power.cc"
# the cbm1541 library (T104.1 D15): the drive logic (app/lib/cbm1541) and its contributor; every descriptor with a drive links them
DRV="cbm1541.cc d1541_drive.cc d1541_gcr.cc d1541_wd.cc d1541_fs.cc"
C64="c64_go.cc c64_cart.cc cbm_prg.cc board.cc $DRV"

# build NAME TEST.cc SRC... : the product sources are looked up in $SRC, then $CORES, then $HA
LOADERS="$ROOT/app/loaders"
VIDEO="$ROOT/app/video"
LIB1541="$ROOT/app/lib/cbm1541"
source "$TST/own_drv.sh"
EDIT="$ROOT/app/edit"
MZ_APP="$ROOT/apps/miniz"   # T197: the zip code, one source for the board image of unzip.u2a (T239.3 D60) and for this test
UZ_APP="$ROOT/apps/unzip"   # T180 D9: the application's own C files are compiled for the Mac by test_unzip (build: .c files go through cc)
find_src() { for d in "${MUTDIR:-/nonexistent}" "${CORE_TESTS:-/nonexistent}" "${APPLIB:-/nonexistent}" "$SRC" "$CORES" "$LOADERS" "$VIDEO" "$LIB1541" "$EDIT" "$HA" "$UZ_APP/src" "$MZ_APP/src" "$MZ_APP" "$UZ_APP" "$ROOT/app/sdk" "$ROOT/uicore" "$TST"; do [ -f "$d/$1" ] && { echo "$d/$1"; return; }; done; echo "missing source $1" >&2; exit 2; }
# T239 D17: a core's tests live in its folder (cores/<id>/app/tests, moved there by tools/tests_to_core.py): its app's wrapper sets CORE_TESTS, and a test program or a
# source found there wins over the shared one of the same name (find_src above, tpath here) for the units of that app
tpath() { if [ -n "${CORE_TESTS:-}" ] && [ -f "$CORE_TESTS/$1" ]; then echo "$CORE_TESTS/$1"; else echo "$TST/$1"; fi; }
# the driver table the shared app is linked with (T239.3 D31): the drive library (d1541_drive.cc) and the SID library (resid8.cc) name their registers through it
# T239.5 D13: the shared units use no core that moved to its own app (each runs in its app's group), so their table is the shared app's TOML A alone, its base blocks with it
python3 "$ROOT/tools/descrec.py" drivers "$ROOT/coreapp/gateware/shared.toml" "$T/drv" --maps "$ROOT/app/sdkpkg/maps" > /dev/null || { echo "coreapp: the driver table of the shared units was not generated" >&2; exit 1; }
python3 "$ROOT/tools/descrec.py" basetab "$ROOT/coreapp/gateware/shared.toml" "$T/drv" > /dev/null || { echo "coreapp: the base table of the shared units was not generated" >&2; exit 1; }
INC=(-idirafter "$ROOT/host-app/software/system" -DGOLDEN_DIR=\"$TST/golden\" -DCOREAPP_DIR=\"$ROOT/coreapp\" -I"$ROOT/host-app/software/io/c64" -DVIDEOMODE_NO_BOARD=1 -I"$SRC" -I"$ROOT/uicore" -I"$CORES" -I"$T/drv" -I"$LOADERS" -I"$VIDEO" -I"$ROOT/app/view" -I"$LIB1541" -I"$EDIT" -I"$HA" -I"$HAB" -I"$TST" -I"$TST/ftpstub" -I"$TST/hidstub" -I"$ROOT/host-app/software/io/usb")
# a core's own unit (its wrapper sets CORE_TESTS, CA_APP): compat07.h in front of it, in the key too
core_flags() { if [ -n "${CORE_TESTS:-}${CA_APP:-}" ]; then echo "-include $TST/compat07.h"; fi; }
build() {
  local out="$1" test="$2"; shift 2
  local files=()
  local more=() f o
  set -- $(printf '%s\n' "$@" | awk '!seen[$0]++')   # a source named by the base and by the unit is linked once
  case "$test" in *test_unzip.cc) more=(-I"$ROOT/app/sdk" -I"$UZ_APP/src" -I"$MZ_APP/src" -I"$MZ_APP");; esac
  for s in "$@"; do
    f="$(find_src "$s")"
    case "$f" in
      *.c) o="$(mktemp -d "${TMPDIR:-/tmp}/uzc.XXXXXX")/$(basename "$f").o"
           cc -std=gnu99 -w -c ${MUTDIR:+-I"$MUTDIR"} "${INC[@]}" ${more[@]+"${more[@]}"} "$f" -o "$o"
           files+=("$o");;
      *) files+=("$f");;
    esac
  done
  $CXX $FLAGS $(core_flags) ${MUTDIR:+-I"$MUTDIR"} "${INC[@]}" ${more[@]+"${more[@]}"} -o "$out" "$test" ${files[@]+"${files[@]}"}
}
run() {   # run NAME TEST.cc SRC...
  local name="$1" test="$2"; shift 2
  # T100 D14: the test program is a unit as well - the key is its dependency list (test, sources, every header) and its run arguments,
  # the manifest what the run opened (tests/ctlcache.sh); an unchanged key with unchanged reads is "cached PASS" and is neither built nor run
  set -- $(printf '%s\n' "$@" | awk '!seen[$0]++')
  local key srcs=() s t0=$SECONDS grp; for s in "$@"; do srcs+=("$(find_src "$s")"); done
  grp="$(ca_group "$test" "$@")"; ca_in "$grp" || return 0
  ca_unit "$name" || return 0
  CA_CUR_GROUP="$grp" CA_CUR_NAME="$name"
  key="$(cc_key coreapp "test $name $test $* ${RARGS:-}" --runargs "${RARGS:-}" -- $FLAGS $(core_flags) "${INC[@]}" -- "$(tpath "$test")" ${srcs[@]+"${srcs[@]}"})"
  [ -z "${UPDATE_GOLDEN:-}${FH_ONLY:-}" ] || key=""   # a run that writes goldens or runs a part of a test proves nothing for the next one
  if cc_cached "$name" "$key" test; then PASS=$((PASS + 1)); return 0; fi
  build "$T/$name" "$(tpath "$test")" "$@"
  cc_exec "$T/rl_$name" "$T/$name" ${RARGS:-}
  echo "test $name: PASS $((SECONDS - t0))s"
  cc_store "$name" "$key" "$T/rl_$name" test
  PASS=$((PASS + 1))
}
kg_wrap run
# control NAME FILE 'sed-expr' TEST.cc SRC... : breaks FILE, builds the test against the copy, expects a failing run.
# T100 D12: controls run JOBS at a time (tests/parallel.sh); each in its own $JOBDIR, nothing shared between them.
control_job() {
  local name="$1" file="$2" expr="$3" test="$4"; shift 4
  set -- $(printf '%s\n' "$@" | awk '!seen[$0]++')
  # T100 D13: the key is made of the unmutated tree's dependency list (the mutated file is in it) and the sed itself
  local key srcs=() s; for s in "$@"; do srcs+=("$(find_src "$s")"); done
  CA_CUR_GROUP="$(ca_group "$test" "$@")" CA_CUR_NAME="$name"
  key="$(cc_key coreapp "control $name $file $expr $test $* ${CARGS:-}" --runargs "${CARGS:-}" -- $FLAGS $(core_flags) "${INC[@]}" -- "$(tpath "$test")" ${srcs[@]+"${srcs[@]}"})"
  if cc_cached "$name" "$key"; then return 0; fi
  local d="$JOBDIR/mut"; mkdir -p "$d"
  cp "$SRC"/* "$d"/ 2>/dev/null || true
  cp -R "$CORES"/* "$d"/ 2>/dev/null || true
  # T239.5 D15: the moved cores' libraries are their apps' APPLIB (below); no shared unit compiles one
  [ -z "${APPLIB:-}" ] || cp -R "$APPLIB"/* "$d"/   # a core of its own app: its library over the shared sources of the same name (-R: the Atari's holds the folder 6502)
  cp "$LOADERS"/* "$d"/ 2>/dev/null || true
  cp "$VIDEO"/* "$d"/ 2>/dev/null || true
  cp "$LIB1541"/* "$d"/ 2>/dev/null || true
  cp "$EDIT"/* "$d"/ 2>/dev/null || true
  cp "$UZ_APP"/src/*.c "$UZ_APP"/glue.cc "$d"/ 2>/dev/null || true
  cp "$HAB"/handover.* "$HAB"/wifinet.h "$d"/
  # portable in-place edit: GNU sed has no backup-suffix operand and BSD sed demands one, and the
  # difference only showed when this suite started running in CI (run 54)
  sed -e "$expr" "$d/$file" > "$d/$file.sed" && mv "$d/$file.sed" "$d/$file"
  if cmp -s "$d/$file" "$(find_src "$file")"; then echo "CONTROL $name: the sed expression changed nothing - the control is vacuous" >&2; exit 1; fi
  MUTDIR="$d" build "$JOBDIR/x" "$(tpath "$test")" "$@" || { echo "CONTROL $name: the mutant does not build" >&2; exit 1; }
  # A control writes no golden file. Without this, UPDATE_GOLDEN=1 on a full run lets the broken build
  # overwrite the golden with its own output and the next run is green against a wrong file. The
  # variable has to be removed, not emptied: the test asks getenv(), and an empty value is still a
  # pointer and still true.
  if cc_exec "$JOBDIR/rl" env -u UPDATE_GOLDEN timeout 30 "$JOBDIR/x" ${CARGS:-} > "$JOBDIR/x.log" 2>&1; then
    echo "CONTROL $name: the test PASSED against the broken source - it cannot see this defect" >&2; cat "$JOBDIR/x.log" >&2; exit 1
  fi
  local red; red=$(grep -c '^FAIL' "$JOBDIR/x.log" || true)
  if [ "$red" -lt 1 ]; then echo "CONTROL $name: the run failed without a red check (a crash?) - that is not the test seeing the defect" >&2; cat "$JOBDIR/x.log" >&2; exit 1; fi
  echo "control $name: fails as it must ($red check(s) red)"
  cc_store "$name" "$key" "$JOBDIR/rl"
}
control() { cc_no_controls && return 0; ca_in "$(ca_group "$4" "${@:5}")" || return 0; ca_unit "$1" || return 0; pjob_spawn control_job "$@"; }

if ca_in shared; then   # T174 D3: the table of cores is sound, and the group check can fail
  python3 -I - "$TST/cores.txt" "$CORES" <<'PY'
import fnmatch, os, sys
own = {}
for ln in open(sys.argv[1]):
    if ln.startswith("#") or ":" not in ln:
        continue
    core, pats = ln.split(":", 1)
    for pat in pats.split():
        hits = [f for f in os.listdir(sys.argv[2]) if fnmatch.fnmatchcase(f, pat)]
        if not hits:
            sys.exit("cores.txt: '%s' of core %s matches no file in coreapp/cores" % (pat, core.strip()))
        for f in hits:
            if own.setdefault(f, core.strip()) != core.strip():
                sys.exit("cores.txt: %s belongs to %s and %s" % (f, own[f], core.strip()))
PY
fi
run handover test_handover.cc handover.cc
control handover_cfgext handover.cc 's/strcasecmp(cor_path + l - 4, ".cor") != 0 || //' test_handover.cc handover.cc

run start test_start.cc start.cc handover.cc $BASEL
run startfile test_startfile.cc start.cc handover.cc $BASEL     # T230 P-2: the start file on the monolith
# the host key from the host's BUILD register through the hand-over page to the check of the core (board 2026-11-04): a .cor of the running host passes, one of another host is refused with both keys named
# T115 7 H2: the pick by id (I1-I5)



ROMF="romfind.cc corefolder.cc sha256_cc.cc"
run romfind test_romfind.cc $ROMF


run video test_video.cc $BASEL cbm_run.cc cbm_prg.cc freeze.cc $DRV


# T104 5.6 item 1: the CBM BASIC loader, library code the VC-20 and the C16 will share
run cbm_prg test_cbm_prg.cc cbm_prg.cc






run freeze test_freeze.cc freeze.cc
run menuclose test_menuclose.cc

python3 "$TST/gen_bundle.py" "$T/bundles"       # the bundles and menu records the units libscan and desc open (a clean tree has none yet); the later gen_bundle call renews them
# T239.3 P2-6 (D58): the linked libraries registered at the start with the menu records of record 7 (version 2), against a fake link step; lib_cor_menus on good and damaged records
LIBSRC="overlay.cc screensvc.cc libload.cc libmenu.cc descrec.cc libscan.cc desc_check.cc menutree.cc $BASEL board.cc"
RARGS="$T/bundles" run libscan test_libscan.cc $LIBSRC
GUARDSRC="libguard.cc bootcfg.cc"
run libguard test_libguard.cc $GUARDSRC
control guard_noset libguard.cc 's/    if (!write(1)) {/    if (false) {/' test_libguard.cc $GUARDSRC
control guard_noclear libguard.cc 's/    return write(0);/    return true;/' test_libguard.cc $GUARDSRC
control guard_nokey libguard.cc 's/    if (held) {/    if (false) {/' test_libguard.cc $GUARDSRC
control guard_nocounter libguard.cc 's/    if (known_ \&\& v > 0) {/    if (false) {/' test_libguard.cc $GUARDSRC
control guard_always_write libguard.cc 's/    if (!known_ || stored_ == 0) {/    if (!known_) {/' test_libguard.cc $GUARDSRC
control guard_overwrite libguard.cc 's/    if (!known_) {                       \/\/ unreadable, or not there without certainty/    if (false) {                       \/\/ unreadable, or not there without certainty/' test_libguard.cc $GUARDSRC
control guard_unmounted libguard.cc 's/        return false;                    \/\/ "\/x": a volume root, never certain/        return true;/' test_libguard.cc $GUARDSRC
control guard_listed_statfail libguard.cc 's/            return false;                \/\/ listed but not statable: not absent/            return true;/' test_libguard.cc $GUARDSRC
control guard_write_in_begin libguard.cc 's/    out->armed = false;                  \/\/ armed by arm(), just before the first library loads/    out->armed = write(1);/' test_libguard.cc $GUARDSRC
WAITSRC="libscan.cc overlay.cc screensvc.cc libload.cc libmenu.cc descrec.cc ops.cc libtab_native.cc"   # libtab_native.cc: the slot table libload.cc reads (base 4.0)
run libwait test_libwait.cc $WAITSRC

RARGS="$T/bundles/desc_own.bin" run desc test_desc.cc desc_check.cc menutree.cc $BASEL xinput.cc cbm_run.cc $C64 overlay.cc descrec.cc
# T104.1 D14: the checker refuses by name what the registry cannot serve
# T157: the "Joystick ports" setting of every core that has the swap: there once, applied to the core's register, kept in the .cfg
# T181: the hotkeys while a core runs (hotkeys.h): the mask registers, S1 within 100 ms, S2 a non-hotkey changes nothing, S3 held = once (volume repeats), the USB keyboard's filter,
# S5 the default of every core is no key use of that core
run hkabsent test_hkabsent.cc keysin.cc libtab_native.cc   # T354: no hotkeys block, the zero set into the mask registers
run hotkeys test_hotkeys.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL xinput.cc cbm_run.cc $C64 overlay.cc descrec.cc
# T181 D4: a hotkey action while the menu is closed draws nothing (no ui_show, no toast, no layer)
ca_in shared && python3 "$ROOT/tools/check_hotkey_nooverlay.py"
ca_in shared && python3 "$ROOT/tools/check_hotkey_nooverlay.py" --selftest
# T160: the A1200's Volume setting and the menu's SHIFT+ / SHIFT- (C64 '{' '}', USB '+' '_' '-')
run volume test_volume.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T296: + and - page every list by default (the key table's stages), the core's own table and the apps above override
run listpage test_listpage.cc menukeytab.cc
# T192.4: the search overlay's matcher, window and keys (find.h) and the key table that owns the keys for it
run find test_find.cc menukeytab.cc
# T239.3 base 3.3: the application's own settings (look, keyboard joystick, USB mouse) and the core hooks of a library's table "corehooks"
run baseset test_baseset.cc $BASEL
# T294 D7, D8: the host layer over host.cfg (the settings the host shares with the cores, hostshare.h) and the fallback start (host defaults, no medium, nothing written)
run hostlayer test_hostlayer.cc $BASEL
control set_fallback_wipe settings.cc 's/    if (ok \&\& keep_ \&\& shadow_ \&\& !all) {/    if (false) {/' test_hostlayer.cc $BASEL   # review B1: without the shadow a save in the fallback start loses the saved values
control fallback_pic_override picture.cc 's/        if (pidx >= 0 \&\& c->settings \&\& g_cf.restore) {/        if (false) {/' test_hostlayer.cc $BASEL   # review SF1: a Picture nobody confirmed writes the start's override over the saved row
control fallback_pic_label settings.cc 's/        keep = s->core_\[i\] < 0;/        keep = s->core_[i] < 0 \&\& s->label_index(i, value) >= 0;/' test_hostlayer.cc $BASEL   # review SF2: a saved Picture row this screen does not offer is dropped by a write
# T239.3 D32, P2-4 QC: the rows of the seven extend functions are rows of the base UI TOML (coreapp/base_ui.toml): whole, placed, and the code's own tables agree with them
run baserows test_baserows.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T324 D8, S10: an application's text screen takes every key, RUN/STOP included; F10, Scroll Lock and Menu close it
run apptext test_apptext.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T239.3 base 3.3, a core whose code is a library (core_hooks.h): the record names it (hooks), the base takes its table of that library through the slot table (a native register function linked by LibLoader::link), calls the descriptor's hooks
# (init, release, warm_reset, cold_start, media_flush, media_pending) and serves the [mount] slots through it; the records are made by the real tool
CL="$T/corelib_fx"
python3 -I "$TST/gen_corelib.py" "$CL" "$ROOT"
RARGS="$CL" CC_EXTRA="$CL/desc.rec $CL/desc_nohooks.rec $CL/desc_upper.rec $CL/desc_empty.rec $CL/desc_long.rec $CL/desc_norest.rec" \
  run corelib test_corelib.cc overlay.cc screensvc.cc libload.cc libmenu.cc descrec.cc libsvc.cc hooklib.cc $BASEL
# T312 (section 5 of test_corelib): the controls of the persistence of a stepped load (T174 D5.4: the stepping itself is control flow and has none; final review B4:
# a control stays only where the check it breaks is a stored .cfg or key state): a restore cancelled at the start drops the library's mark of the slot, so the stored key
# stays (self-review S3); a config load cancelled in the menu stores nothing in the file the run is bound to (D7: its slot's key and the library's marks), nothing while it
# waits either (mounts_ready down from its first call), the run stores again after it (mounts_ready back); and no config is saved while a load waits (second review 4)
CL_SRC="test_corelib.cc overlay.cc screensvc.cc libload.cc libmenu.cc descrec.cc libsvc.cc hooklib.cc $BASEL"
CL_EXTRA="$CL/desc.rec $CL/desc_nohooks.rec $CL/desc_upper.rec $CL/desc_empty.rec $CL/desc_long.rec $CL/desc_norest.rec"
CARGS="$CL" CC_EXTRA="$CL_EXTRA" control mme_step_config_cancel mediamounts.cc 's/^    if (s_cl.cancel) {$/    if (false) {/' $CL_SRC
CARGS="$CL" CC_EXTRA="$CL_EXTRA" control mme_cfg_cancel_stores mediamounts.cc 's/^    for (int e = 0; e < 32; e++) {$/    store_all(c); for (int e = 0; e < 32; e++) {/' $CL_SRC
CARGS="$CL" CC_EXTRA="$CL_EXTRA" control mme_cfg_cancel_marks mediamounts.cc 's/^            c->mounts_dirty\[e\] = 0;  /            (void)e;  /' $CL_SRC
CARGS="$CL" CC_EXTRA="$CL_EXTRA" control mme_step_cancel_marks mediamounts.cc 's/^            c->mounts_dirty\[eng_slot\] = 0;$/            (void)eng_slot;/' $CL_SRC     # self-review S3
CARGS="$CL" CC_EXTRA="$CL_EXTRA" control mme_cfg_begin_ready mediamounts.cc 's/^    c->mounts_ready = false;  *\/\/ nothing is stored while the slots change/    \/\/ nothing is stored while the slots change/' $CL_SRC
CARGS="$CL" CC_EXTRA="$CL_EXTRA" control mme_cfg_cancel_ready mediamounts.cc 's/^    c->mounts_ready = s_cl.was_ready;  *\/\/ the run stores its mounts again/    \/\/ the run stores its mounts again/' $CL_SRC
CARGS="$CL" CC_EXTRA="$CL_EXTRA" control mme_cfg_save_waits mediamounts.cc 's/^    if (loading) {/    if (false) {/' $CL_SRC     # second review 4: config.save while a load waits stores nothing
# T164 WP11: the host's master volume for every core (the generic item, the register write, the toast on every page)
# T104.1 Q10: the capability list the loader asks
# a tab that silently drops the last of its entries: the golden would differ, and so must the count check
# T184 D3: the one WiFi row of every core (test_desc.cc): a core without it, and a core with a second row, are both seen
# T104.2 D10: tasks and media list by group like settings, an information tab names its lines


# T107: the Picture setting, the layout that follows a mode, and the start-up path that uses the same layout
PICSRC="desc_check.cc menutree.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc $BASEL $C64"
# T164 S10 (WP15): the EDID into the row mask, the best row (Q6), the list without an EDID (Q9); the row table against host/hdmi_modes.vh
run edid test_edid.cc edid.cc
run sid_decide test_sid_decide.cc
run picture test_picture.cc $PICSRC cbm_run.cc freeze.cc
run altfb test_altfb.cc $BASEL      # an alternative picture that is a frame buffer: its buffer and window, and back (Video::select_picture)
# T164 WP16 (G2, G14): the gateware is found by its magic and a requested mode is waited for by the status register
run gwstatus test_gwstatus.cc videomode.cc edid.cc

# T107 D7/D8: a core whose gateware owns the picture (the A1200): real frame per mode, Integer without the cap / Fit / Fill, the Scale item for that core only
SCSRC="desc_check.cc menutree.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc $BASEL"
run scale test_scale.cc $SCSRC
# T107 5.9: the menu laid out again with the mode: no relayout, the origin not centred, a fractional factor
# T164 D10a: the compact canvas below 960 wide: the old fixed 960 x 540 canvas at 800 x 600 / 576p, and a canvas the port is not told of

run noflash test_noflash.cc
control noflash_guard fsif.h 's/(path\[6\] == 0 || path\[6\] == .\/.)/true/' test_noflash.cc

# T104.3 D4: the dialogs an application asks for (appdlg.cc): the keys, the pickers, the bar, the cancel that answers as no screen would
run appdlg test_appdlg.cc appdlg.cc

# T104.1 D1, D2, D6: the registry of operations, state and events, the executor with the core lock, the contributor's poll
run ops test_ops.cc ops.cc exec.cc service.cc
run sidfile test_sidfile.cc sidfile.cc

run service test_service.cc service.cc ops.cc

# T104.1 D16: CoreFs / CoreFile carry 64 bit sizes and offsets; code with a 32 bit size takes it saturated (fs_size32)
run fs64 test_fs64.cc $ROMF

# T104.2 (the generic application on the TRX64 Ultimate monolith). Controls break one expression of the product; the bench has to go red.
# The C64 model (c64_model.h) is the bench's reading of ultimate_sys.vhd / trx_sys.v / trx_dbg.v, not the gateware: what the board does
# is the board steps of the spec.

# T115 7 H1: the held page (R1-R5)

# Run Cartridge (.crt of the Library, the library c64cart): the image, the type, the descriptor, the reset into the cartridge
run c64_cart test_c64_cart.cc c64_cart.cc $BASEL
control cart_flash_banks c64_cart.cc 's/    if (banks < k->flash_banks) {/    if (false) {/' test_c64_cart.cc c64_cart.cc $BASEL
# T154: what a game writes to its cartridge goes back to the .crt (the service, the .crt writer, the C64's flash path). S6 is the event path: without the marks of a program and an erase (the bench's fake gateware still raises them) S1 has to fail.
WBL="c64_cart.cc $BASEL"
run writeback test_writeback.cc $WBL
control wb_s6_program_not_marked c64_cart.cc 's/            wb_mark(off, 1);/            (void)off;/' test_writeback.cc $WBL
control wb_s6_erase_not_marked c64_cart.cc 's/        wb_mark(off, 0x2000);/        (void)off;/' test_writeback.cc $WBL
control wb_no_ack c64_cart.cc 's/^        io->wr(C64_CART_CMD, C64_CART_CMD_INVAL | C64_CART_CMD_ACK);/        (void)0;/' test_writeback.cc $WBL
control wb_program_sets_bits c64_cart.cc 's/            b \&= data;/            b = data;/' test_writeback.cc $WBL
control wb_sector_is_a_bank c64_cart.cc 's/                \*size = p->run\[r\].size;/                *size = 0x4000;/' test_writeback.cc $WBL
control wb_flash_off c64_cart.cc 's/    io->wr(C64_CART_FL_ENABLE, 1);/    (void)0;/' test_writeback.cc $WBL
control wb_irq_not_enabled c64_cart.cc 's/        port->irq_enable(C64_IRQ_FLASH | C64_IRQ_EEPROM, true);/        (void)port;/' test_writeback.cc $WBL
control wb_no_hold c64_cart.cc 's/        port->irq_enable(C64_IRQ_FLASH, !on);/        (void)port;/' test_writeback.cc $WBL
control wb_no_quiet writeback.h 's/#define WB_QUIET_MS    2000/#define WB_QUIET_MS    0/' test_writeback.cc $WBL
control wb_off_writes writeback.cc 's/^    if (g.mode != WB_AUTO || !wb_pending()) {$/    if (!wb_pending()) {/' test_writeback.cc $WBL
control wb_no_flush_before_reset boot.cc 's/^    if (media_writeback(c, why, msg, msglen)) {/    if (false) {/' test_writeback.cc $WBL
control wb_no_flush_before_eject c64_cart.cc 's/^    wb_flush(c, WB_WHY_EJECT, fm, sizeof(fm));                        \/\/ the file first, then the cartridge goes/    (void)fm;/' test_writeback.cc $WBL
control wb_no_bak writeback.cc 's/        ok = fs->rename(g.m.path, bak);/        ok = fs->remove(g.m.path);/' test_writeback.cc $WBL
control wb_image_not_read writeback_crt.cc 's/            m->io->ddr_read(m->img_base + (b << WB_BLOCK_SHIFT), m->copy + k \* BLOCK, BLOCK);/            memset(m->copy + k * BLOCK, 0, BLOCK);/' test_writeback.cc $WBL
control wb_blank_gets_packet writeback_crt.cc 's/            blank = buf\[i\] == 0xFF;/            blank = false;/' test_writeback.cc $WBL
control wb_no_new_packet writeback_crt.cc 's/        if (!dirty.test(b) || /        if (true || /' test_writeback.cc $WBL
control wb_unwritable_tried writeback.cc 's/^    if (!target_writable(c)) {$/    if (false) {/' test_writeback.cc $WBL
control wb_eeprom_ignored writeback_crt.cc 's/    bool ee_new = dirty.aux \&\& m->eeprom_read;/    bool ee_new = false;/' test_writeback.cc $WBL
control wb_eeprom_torn c64_cart.cc 's/        if (wr_count(io) == before) {/        if (true) {/' test_writeback.cc $WBL
control wb_eeprom_not_loaded c64_cart.cc 's/^        load_eeprom(io, f, fsize, hdr);/        (void)0;/' test_writeback.cc $WBL
# T239.3 D51: the write-back service for libraries through api->wb: register, report, write now, the safe write; the setting decides; the base's driver's medium is not taken; the operation; the end of the image
run wblib test_wblib.cc libload.cc libsvc.cc descrec.cc overlay.cc screensvc.cc libmenu.cc $BASEL
# T262, SDK 0.5.0: a library built against the table of base 3.4 loads and runs on base 3.5; the additions are told by the table's size
run libcompat test_libcompat.cc libload.cc libsvc.cc descrec.cc overlay.cc screensvc.cc libmenu.cc $BASEL
control wb_lib_mark_dropped libsvc.cc 's/            l->wb_svc_->mark(off, len);/            (void)off;/' test_wblib.cc libload.cc libsvc.cc descrec.cc overlay.cc screensvc.cc libmenu.cc $BASEL
control wb_ef3_order c64_cart.cc 's/(((a >> 13) \& 7) << 14)/(((a >> 13) \& 7) << 13)/' test_writeback.cc $WBL
control wb_ef3_window c64_cart.cc 's/^        g_image_max = IMAGE_MAX_EF3;/        g_image_max = IMAGE_MAX;/' test_writeback.cc $WBL
control wb_ef3_caps c64_cart.cc 's/(C64_XCAPS_8MB | C64_XCAPS_EF3)) != (C64_XCAPS_8MB | C64_XCAPS_EF3) ||/(C64_XCAPS_8MB | C64_XCAPS_EF3)) == 0x7F ||/' test_writeback.cc $WBL
control wb_ef3_evt_hi c64_cart.cc 's/ | (hi << 21)) \& (g_flash->chip_size - 1)/) \& (g_flash->chip_size - 1)/' test_writeback.cc $WBL
control wb_ef3_chip_erase c64_cart.cc 's/        size = p->chip_size;/        size = 0x10000;/' test_writeback.cc $WBL
control wb_failed_write_dropped writeback.cc 's/^        end(false);$/        end(true);/' test_writeback.cc $WBL
control wb_ask_no_forget writeback.cc 's/^        wb_forget();$/        (void)0;/' test_writeback.cc $WBL
# T154 D6 (persistence): the image read after the hold ends (no copy, the flash going on) puts a program made during the write into this file; a changed
# block taken from the old file loses the change
control wb_read_after_release writeback.cc 's/ \&\& g.m.snap(g.m.user, d) == 0;/;/' test_writeback.cc $WBL
control wb_changed_from_old writeback_crt.cc 's/        if (s != WB_CRT_NO_SLOT) {/        if (false) {/' test_writeback.cc $WBL
# a fallback (here after a restore) ends the hold before the write; a restore ignored copies the changed blocks and takes the rest from the old file
control wb_fallback_released writeback.cc 's/    if (g.m.hold \&\& snapped) {/    if (g.m.hold) {/' test_writeback.cc $WBL
control wb_restore_copied writeback.cc 's/    bool snapped = !whole \&\& /    bool snapped = /' test_writeback.cc $WBL


# D5, S5: w == 0 means the core draws its own picture

# T104.2 Q1: the flash stays closed to the application except for the one settings file
control noflash_exception fsif.h 's/        if (e.path\[i\]\[0\] \&\& !strcasecmp(path, e.path\[i\])) {/        if (fs_path_is_flash(path)) {/' test_noflash.cc
control noflash_exact fsif.h 's/e.path\[i\]\[0\] \&\& !strcasecmp(path, e.path\[i\])/e.path[i][0] \&\& !strncasecmp(path, e.path[i], 20)/' test_noflash.cc
control noflash_refuse fsif.h 's/return fs_path_is_flash(path) \&\& !fs_flash_rw() \&\& !fs_flash_exception(path);/return false;/' test_noflash.cc
control noflash_stale_kept fsif.h 's/        e.path\[i\]\[0\] = 0;//' test_noflash.cc
control noflash_mark_name fsif.h 's/strcasecmp(slash + 1, FS_FLASH_MARK_NAME) != 0/strncasecmp(slash + 1, FS_FLASH_MARK_NAME, 5) != 0/' test_noflash.cc
control noflash_deep_path fsif.h 's/ || strchr(slash + 1, .\/.))/)/' test_noflash.cc
control noflash_mark_missing fsif.h 's/if (fs_flash_mark(path)) {/if (false) {/' test_noflash.cc
control noflash_mark_dotdot fsif.h 's/ || (n == 2 \&\& p\[1\] == .\.. \&\& p\[2\] == .\..)//' test_noflash.cc







DESCL="test_desc.cc desc_check.cc menutree.cc $BASEL xinput.cc cbm_run.cc $C64 overlay.cc descrec.cc"

# T180 D2/D5 for every core (S2, S3, S8): the engines with a mount state of their own (Apple II, Atari, CPC, ZX tape, the drive library of the VC-20 / C128 / C264 / C64, the cartridge ports,
# the SNES / Neo Geo game) keep their mounts in the .cfg, restore them BEFORE the release, leave a missing medium empty with a note, and take a media set in and out with one reset.
# The descriptors are the real ones on models of their register blocks. Every engine tells the application (mount_notify) from its own mount and eject.
# The drive library's cases and the controls of its mount state run in the units of the apps with a drive (vc20_mounts, c128_mounts, c264_mounts), which are in the repositories trx64-mc/vc20 (and vc20-mega), trx64-mc/c128 and trx64-mc/c264 (cores/<id>/app/tests/units.sh): the shared app has no drive core left.
MMEL="${DESCL#test_desc.cc }"
MME="test_media_mounts_engines.cc $MMEL start.cc handover.cc"
run media_mounts_engines $MME
# T298: a hooks core that needs a program follows its program slot (S1-S8)
run needs_program_hooks test_needs_program_hooks.cc $MMEL start.cc handover.cc
# T311: the choice of a ROM file per role (S1-S9): the rows, the list, Auto, the fall back, the persistence, the put operation and the reset at once
run romchoice test_romchoice.cc $MMEL start.cc handover.cc
# T312 final review A1: the program slot synced after a call that answers `more` releases the held core and stores the slot half in (Persist medium mounts)
control mme_after_op_more ops.cc 's/^    if (c && c->after_op && !o.more) {$/    if (c \&\& c->after_op) {/' test_needs_program_hooks.cc $MMEL start.cc handover.cc
control mme_c64_cart c64_cart.cc 's/^    mount_notify_name(c, "Cartridge"); *\/\/ T180 D2$/    (void)0;/' $MME
control mme_c64_giveup c64_cart.cc 's/^    mount_notify_name(c, "Cartridge"); *\/\/ T180 D2: told by the name of the slot.*$/    (void)0;/' $MME
control mme_engine_spec mediamounts.cc 's/    return ms->spec(c, idx - nwin(c) - nsec(c));/    return 0;/' $MME
control mme_engine_mount mediamounts.cc 's/        return c->desc->mount_slots->mount(c, idx - nwin(c) - nsec(c), spec, msg, msglen);/        return 1;/' $MME
control mme_engine_changed mediamounts.cc 's/    changed_idx(c, nwin(c) + nsec(c) + n);/    (void)n;/' $MME
control mme_writeback mediamounts.cc 's/    if (media_writeback(c, WB_WHY_RESET, msg, msglen)) {/    if (false) {/' $MME
control mme_not_ready mediamounts.cc 's/^    c->mounts_ready = true;$/    (void)0;/' $MME

# T180: desc_check refuses a table of slots that cannot be keys of the .cfg



t_mousescale() {
  python3 -I "$TST/test_mousescale.py" > /dev/null
  return 0
}
ca_in shared && cc_block mousescale t_mousescale
PASS=$((PASS + 1))

t_mousenav() {
  python3 -I "$TST/test_mousenav.py" > /dev/null
  return 0   # a closing "cmd && {...}" that did not fire is no failure of the unit
}
ca_in shared && cc_block mousenav t_mousenav
PASS=$((PASS + 1))


# the descriptor checks of the new records
DESCS="desc_check.cc menutree.cc $BASEL xinput.cc cbm_run.cc $C64 overlay.cc descrec.cc"

# T191: the clock: the setting not bound to AM_RTC_EN, loaded again at every release, the nibbles written without the loader hold, the weekday dropped


# S12: the image has to fit the flash slot the boot ROM starts it from; the script ci/trxapps.sh runs on the built coreapp.app
t_appsize() {
  python3 -I "$TST/test_appsize.py"
  return 0   # a closing "cmd && {...}" that did not fire is no failure of the unit
}
ca_in shared && cc_block appsize t_appsize
PASS=$((PASS + 1))

# T184 D3 S3: the host's "WiFi settings" reach the core application read only (hostwifi.cc against the real ConfigManager, run_hostwifi.sh)
t_hostwifi() { bash "$TST/run_hostwifi.sh" "$T"; }
ca_in shared && cc_block hostwifi t_hostwifi
# T184 R6: the core's WiFi state words (netops.cc st_wifi / st_wifi_line use wifi_state_word) are Off / No module, never the driver's Disabled / No module detected
run wifistate test_wifistate.cc
# T358 D2, D4: the settings block (setloc.h): paths with no pointer = the old ones, the pointer, the states of the medium, the safe save
run setloc test_setloc.cc setloc_tu.cc
# T358 review F3: the list of volumes is made once per medium, shares no buffer between tasks, and keeps a medium the file manager mounts whatever its boot sector looks like (volist.h)
run volist test_volist.cc mediasniff.cc
# T358 D13: the updater marks the update occasion where the pointer says host.cfg lies (setloc_mark.h): no pointer, SD, stick, the old and the new layout, the medium missing
run setloc_mark test_setloc_mark.cc cfgfile.cc
control mark_nomedium setloc_mark.h 's/    if (setloc_medium() != SETM_FLASH \&\& setloc_state() != SETS_THERE) {/    if (false) {/' test_setloc_mark.cc cfgfile.cc
control mark_nofile setloc_mark.h 's/    if (n == -1) {/    if (false) {/' test_setloc_mark.cc cfgfile.cc
PASS=$((PASS + 1))

# T104.1 D15 (cbm1541): the disk in memory, then the drive library behind the service layer on the VIC-20 descriptor
IMG="d1541_gcr.cc"
run d1541_image test_d1541_image.cc $IMG

# T332 D3: the drive model (Auto, 1541, 1571, 1581), the machine's own drive and what a disk needs
run d1541_model test_d1541_model.cc d1541_drive.cc d1541_gcr.cc d1541_wd.cc newfile.cc textcopy.cc

# T104.1 D15 scope: a .d64 / .d81 as a folder (the read only file system) and the browser, name prompt and Mount & Run of a PRG inside an image
FSL="d1541_fs.cc d1541_gcr.cc"
run d1541_fs test_d1541_fs.cc $FSL

# T180 #38: fs_short_name, CoreFs::list_short and the write-back of a medium with a 255 character file name
run longnames test_longnames.cc $BASEL
control longnames_side writeback.cc 's/size_t keep = lb + le > FS_NAME_MAX ? FS_NAME_MAX - le : lb;/size_t keep = lb;/' test_longnames.cc $BASEL





# T104 5.16: fast seek. The real FatFs (vendor/gideon chan_fat) built with coreapp/ffconf/ffconf.h - the application's own configuration - over a
# RAM disk; the policy of coreapp/src/fastseek.cc under test. Controls: the map never built (argv 0), and five defects in the policy.
FFS="$ROOT/vendor/gideon/software/chan_fat/ff14/source"
FSD="$ROOT/vendor/gideon/software/filesystem"
t_fastseek() {
  if [ -f "$FFS/ff.c" ]; then
    mkdir -p "$T/fsk/stub"
    printf '#include <stddef.h>\n#include <stdlib.h>\ntypedef void *SemaphoreHandle_t;\n#define pdTRUE 1\n' > "$T/fsk/stub/FreeRTOS.h"
    printf '#define xSemaphoreCreateMutex() ((SemaphoreHandle_t)1)\n#define vSemaphoreDelete(s) ((void)(s))\n#define xSemaphoreTake(s, t) 1\n#define xSemaphoreGive(s) ((void)(s))\n' > "$T/fsk/stub/semphr.h"
    FSKINC=(-I"$ROOT/coreapp/ffconf" -I"$T/fsk/stub" -I"$FFS" -I"$FSD" -I"$SRC")
    # the application's ffconf.h = the original plus FF_USE_FASTSEEK, and nothing else
    printf '#include "ffconf.h"\n#if FF_USE_FASTSEEK != 1\n#error the coreapp ffconf.h does not enable fast seek\n#endif\n' > "$T/fsk/chk1.c"
    cc -fsyntax-only "${FSKINC[@]}" "$T/fsk/chk1.c"
    printf '#include "ffconf.h"\n#if FF_USE_FASTSEEK != 0\n#error the original ffconf.h is not the 0 this check expects\n#endif\n' > "$T/fsk/chk0.c"
    cc -fsyntax-only -I"$ROOT/vendor/gideon/software/chan_fat/full" -I"$T/fsk/stub" -I"$FFS" "$T/fsk/chk0.c"
    for c in ff ffunicode ffsystem; do
      cc -w "${FSKINC[@]}" -c -o "$T/fsk/$c.o" "$FFS/$c.c"
    done
    fsk_build() {   # fsk_build OUT FASTSEEK.cc
      c++ -std=gnu++11 -Wall "${FSKINC[@]}" -o "$1" "$TST/test_fastseek.cc" "$2" "$T/fsk/ff.o" "$T/fsk/ffunicode.o" "$T/fsk/ffsystem.o"
    }
    fsk_build "$T/test_fastseek" "$SRC/fastseek.cc"
    "$T/test_fastseek"
  else
    echo "SKIPPED test_fastseek: vendor/gideon/software is missing (tools/gideon_sources.sh)"
  fi
  return 0   # a closing "cmd && {...}" that did not fire is no failure of the unit
}
ca_in shared && cc_block fastseek t_fastseek
PASS=$((PASS + 1))


# T104.1 D3, D4, D8, D9, D12: the menu merge, the description record, the bundle's records, REST and WS JSON-RPC.
# The fixtures are made by the real packer (tools/cor_pack.py, tools/descrec.py): the readers of the board are tested against what the tools write.
python3 "$TST/gen_bundle.py" "$T/bundles"
BUN="$T/bundles"
CARGS="$BUN/desc_test.bin $BUN/desc_own.bin" RARGS="$BUN/desc_test.bin $BUN/desc_own.bin"
run descrec test_descrec.cc overlay.cc descrec.cc
run overlay test_overlay.cc overlay.cc video.cc videomode.cc edid.cc video_stub.cc                # T256: the overlay service with a fake layer (S1, S7, S9, S10)
run screen test_screen.cc screensvc.cc $BASEL                # T335: the screen service with a recorded layer, the freeze's volume (D3) and hook (D7)
# T104.2 D10: the tables of the core's own menu, the groups of the tabs, the lines of an information tab, the libraries merged at pack time

CONSRC="overlay.cc descrec.cc $PICSRC"
CARGS="$BUN/desc_test.bin $BUN/desc_default.bin" RARGS="$CARGS"
run contrib test_contrib.cc $CONSRC
# T192.4: the overlay on a real MenuCtl: the index follows a tree made again under it, open() / goto_spec close it, recents by label and path
run findctl test_findctl.cc overlay.cc descrec.cc $PICSRC
run sessionword test_sessionword.cc overlay.cc descrec.cc $PICSRC   # T354: the status chip says FROZEN where a block holds the machine
run nofreeze test_nofreeze.cc overlay.cc descrec.cc $PICSRC   # ... and RUNNING where none does

BUNSRC="overlay.cc screensvc.cc descrec.cc libmenu.cc bundle.cc mediumwait.cc libload.cc libscan.cc instfiles.cc instcore.cc handover.cc $PICSRC"   # handover.cc: bundle.cc reads the hand-over (T239.3 D17)
CARGS="$BUN" RARGS="$BUN"
run bundle test_bundle.cc $BUNSRC
# T299 S4, S29: a core's own tour (coretour.h) beside its .cor and in it (tour.cor), at the first start and from F8, over a real MenuCtl
RARGS="$BUN" run coretour test_coretour.cc coretour.cc tour.cc instfiles.cc instcore.cc overlay.cc descrec.cc $PICSRC
# persistence, the record-8 installer (instfiles.cc): never over a file that is there (the person may have edited it), but over an unedited earlier version
control instfiles_overwrite instfiles.cc 's/if (fs->stat(path, \&sz, \&dir) \&\& (dir || /if (false \&\& (dir || /' test_bundle.cc $BUNSRC
control instfiles_superseded instfiles.cc 's/(dir || !is_earlier_version(fs, path, sz, olds, nold))/(true)/' test_bundle.cc $BUNSRC
# T324 D16 (S19): the area F6 of a core, over the real index: an application that asks for the page, one that does not, one of a newer base (tools/u2a_pack.py over the loader's fixture)
F6="$T/appsf6fx"; mkdir -p "$F6"
python3 -I - "$F6" "$ROOT" <<'PY'
import os, sys
out, root = sys.argv[1:]
sys.path.insert(0, os.path.join(root, "tools"))
import descrec, u2a_pack
elf = open(os.path.join(root, "tests/loader/fixtures/testlib.at0.elf"), "rb").read()
screen = '[[area]]\nkey = "APP"\n  [[area.tab]]\n  id = "t"\n  name = "Screen"\n  widget = "nodes"\n[[node]]\nanchor = "APP/t"\nkind = "group"\nlabel = "Here"\n'
for name, ask, base in (("page", True, "4.0"), ("plain", False, "4.0"), ("new", True, "99.0")):
    menu = descrec.compile_desc(descrec.toml_loads(screen))
    blob = u2a_pack.pack(elf, "app", name, u2a_pack.parse_version("0.1"), needs=[u2a_pack.parse_need("base>=" + base)], menu=menu, manifest=b'{"apps_page":true}\0' if ask else b"",
                         register_sym="lib_register", main_sym="lib_register")[0]
    open(os.path.join(out, name + ".u2a"), "wb").write(blob)
PY
CC_EXTRA="$F6/page.u2a $F6/plain.u2a $F6/new.u2a"
RARGS="$F6" run appsf6 test_appsf6.cc ${BUNSRC/appindex_stub.cc/appindex.cc} svcjson.cc
CC_EXTRA=""
run firststart test_firststart.cc ${BUNSRC/appindex_stub.cc/appindex.cc} svcjson.cc   # TRX64-Ultimate finding: a sub-app that record 8 installs is listed at the first start
# T239.3 D17: the data description of every core that has one (cores/*/app/desc.toml, found by gen_bundle.py's glob) compiled by the real tool, made into a descriptor by the generic
# reader (from the record and from a bundle by start_identify), and compared field by field with the compiled-in descriptor of the same core; a damaged record or an unknown section
# is refused by name. It is each core's unit <core>_descgen, built as that core's app (the application's real table under another name, compiled_table.cc, next to an empty one for the start);
# the shared app has no core left (T239.3 D61: the shared table is empty), so it has no unit of it.
# T239.3 D17 part 2: the tables of the sections 7 .. 17 (the Amiga 1200's, from golden/desc_sections.toml, and what no descriptor has together, golden/desc_sections_extra.toml)
CARGS="$BUN/desc_sections.bin $BUN/desc_sections_extra.bin" RARGS="$CARGS"
run descsec test_descsec.cc $C64 $BASEL overlay.cc descrec.cc
# T316 (app package, video): the picture window of each family (fbwin_spec, CoreDesc::fbwin60) picked at every poll, never kept; one spec serves both as before;
# [fbwin60] and the 60 Hz shape of [video] through the real tool and reader (golden/desc_fam60.toml; desc_h60.bin: the same with h60 alone, 21 words)
CARGS="$BUN/desc_fam60.bin $BUN/desc_h60.bin" RARGS="$CARGS"
run fbwin_family test_fbwin_family.cc $BASEL overlay.cc descrec.cc
# T239.3 base 3.3: the key table, the register windows (and the registers the base drives itself) and the job flag of a task (T312: and of a file action, refused with ask, repeat or on an inner action), from golden/desc_keys.toml as the real tool compiles it
CARGS="$BUN/desc_keys.bin" RARGS="$CARGS"
run deckeys test_deckeys.cc overlay.cc descrec.cc
# T239.3 P1-1 (D30, D34): TOML A, the record of version 7, from golden/desc_toml_a.toml and the SDK's module maps as the real tool compiles them
CARGS="$BUN/desc_toml_a.bin" RARGS="$CARGS"
run desctoml test_desctoml.cc overlay.cc descrec.cc

# T239.3 P1-4 (D30 condition 2, D31): the service's start check of ID and build against the record's identity, the same fixture, a model of the standard block
CARGS="$BUN/desc_toml_a.bin" RARGS="$CARGS"
run identity test_identity.cc $BUNSRC
CARGS="$BUN" RARGS="$BUN"
# T104.2 D10: a library merged at pack time is not added again, the application's own record serves a start without a .cor and never beats the .cor's, the record's own menu replaces the descriptor's tables

SVC="uic_json.cc uic_sha.cc uic_svc.cc uic_net.cc svcjson.cc svc.cc opdesc.cc svclists.cc appops.cc applist.cc panels.cc httpreq.cc svclocal.cc rest.cc restx.cc restx_unit.cc rpc.cc rpccontract.cc wsproto.cc"
RESTSRC="$SVC $PICSRC"
unset CARGS RARGS
run rest test_rest.cc $RESTSRC
# T354 D16 (#505): the same service linked without the block ultimate_rest, as a core whose record has no_ultimate_rest is: every route of the Ultimate is 404, the rest as it was, /v1/info says so
RESTOFF="${RESTSRC/ restx.cc restx_unit.cc/}"
run restoff test_restoff.cc $RESTOFF
# T386 S1-S4: the terminal's command code reads its table of cases; plain C, built alone (the terminal for the computer runs the same files)
if ca_in shared && ca_unit termcmd; then
  D="$ROOT/uicore/term"
  { ${CC:-cc} -std=c99 -Wall -Wextra -Werror -DTC_CASES_MAIN "$D/termcmd.c" "$D/termcmd_cases.c" -o "$T/termcmd" && "$T/termcmd" "$D/cases.txt" "$D/functions.txt"; } ||
    { echo "test termcmd: FAIL" >&2; exit 1; }
  echo "test termcmd: PASS"
  PASS=$((PASS + 1))
  # T386 W4: the terminal on the board without a board: its snprintf, its JSON reader, the command line and the screen at 40 and 36 rows
  { OUT="$T" sh "$ROOT/apps/terminal/tests/run.sh"; } || { echo "test terminal: FAIL" >&2; exit 1; }
  echo "test terminal: PASS"
  PASS=$((PASS + 1))
fi
# T377: the web page of a core is what uicore/web holds, and it leaves the image as one packed answer; one page at a time
python3 -I "$ROOT/uicore/web/build.py" --check || exit 1
run webpage test_webpage.cc webpage.cc
run webstate test_webstate.cc uiapp.cc appdlg.cc libfiles.cc $SVC desc_check.cc overlay.cc descrec.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T305: Power cycle and Power off of F8 System (S1), their hotkeys (S3), the question that runs nothing but on RETURN (S5), POST /v1/ops asks (the UI service's list)
run power test_power.cc uiapp.cc appdlg.cc libfiles.cc $SVC desc_check.cc overlay.cc descrec.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T389 S3, S4, S6: the file job without the menu, its questions, a client's answers
run jobs389 test_jobs389.cc uiapp.cc appdlg.cc libfiles.cc $SVC desc_check.cc overlay.cc descrec.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
control fj_inplace libfiles.cc 's/!beside(c, dst, ".part", j->out_path)/!snprintf(j->out_path, FS_PATH_MAX, "%s", dst)/' test_jobs389.cc uiapp.cc appdlg.cc libfiles.cc $SVC desc_check.cc overlay.cc descrec.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T389 3.2: the lists of a core (svclists.cc) and the descriptions of the base's operations (opdesc.cc)
run lists389 test_lists389.cc libfiles.cc $SVC ${BUNSRC/appindex_stub.cc/appindex.cc}
# #563: every core app has the bug report (diag.bug_report)
run bugreport563 test_bugreport563.cc libfiles.cc $SVC ${BUNSRC/appindex_stub.cc/appindex.cc}
# T389 S13: files up and down while a core runs (webcore.cc over webfile.cc)
run webcore389 test_webcore389.cc webcore.cc webfile.cc libfiles.cc $SVC ${BUNSRC/appindex_stub.cc/appindex.cc}
# T389 S10: the panels of a core (panels.cc) and the descriptions of its own operations
run panels389 test_panels389.cc libfiles.cc $SVC ${BUNSRC/appindex_stub.cc/appindex.cc}
# T389 S11: an operation with four arguments written with the declarations of SDK 0.10.0 registers through the loader and runs through svc_call
run oldop389 test_oldop389.cc libload.cc libsvc.cc descrec.cc overlay.cc screensvc.cc libmenu.cc $SVC $BASEL
# T324 S14: api->svc in a core answers as the network does, and gives the events of a change
run svc324 test_svc324.cc libload.cc libsvc.cc descrec.cc overlay.cc screensvc.cc libmenu.cc $SVC $PICSRC
# TRX64U-MultiCore #426: the UI task's look at the token file waits for no medium: a task of its own reads it; a file put there, a deleted one, one miss
run tokenfile test_tokenfile.cc uiapp.cc appdlg.cc libfiles.cc $SVC desc_check.cc overlay.cc descrec.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T312: a file action with `job = true` runs as the menu's job (S1: Loading <file>, the percentage, the bar, <- cancels, closes when the load is in; S2 the slot's mount; S4 cancel; S5 without job)
run loadjob test_loadjob.cc libfiles.cc desc_check.cc overlay.cc descrec.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# SDK 0.8.2: "Create folder here" in a folder row's picker, win_mount_ro (a core's own disk, read only and not stored), sec_set_rdb_chain (a hard disk's "no disk after this one")
run folderrow test_folderrow.cc libfiles.cc desc_check.cc overlay.cc descrec.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc $BASEL
# T268 B1: the body path of the request reader - raw, chunked and multipart bodies split at every byte, the caps, a failed write, no plan as before
run httpbody test_httpbody.cc httpreq.cc
# T268 B3: machine:input. input_api.h's own host tests (vendor/gideon/software/api/tests, built as the fork's Makefile builds them, with the RTOS stubs of
# io/usb/tests), and the route's apply (restinput.cc) over the base's own Keyboard_USB and JoystickOutput (host-app/software) with a bench mouse. Their include path
# is the fork's tree (its components/system headers natively, not the board's), so they are built here and not by `run`.
VSW="$ROOT/vendor/gideon/software"
vrun() {   # vrun NAME SOURCE... -- FLAGS...
  local name="$1"; shift
  ca_in shared || return 0
  ca_unit "$name" || return 0
  local t0=$SECONDS srcs=()
  while [ "$1" != "--" ]; do srcs+=("$1"); shift; done; shift
  $CXX -std=gnu++14 -g -fno-exceptions -pthread "$@" "${srcs[@]}" -o "$T/$name" || { echo "test $name: does not build" >&2; exit 1; }
  "$T/$name" > "$T/$name.log" 2>&1 || { cat "$T/$name.log"; echo "test $name: FAIL" >&2; exit 1; }
  tail -1 "$T/$name.log"
  echo "test $name: PASS $((SECONDS - t0))s"
  PASS=$((PASS + 1))
}
VINC=(-I"$VSW/api" -I"$VSW/components" -I"$VSW/system" -I"$VSW/io/stream" -I"$VSW/io/usb/tests")
vrun input_api_validation "$VSW/api/tests/input_api_validation_test.cpp" "$VSW/api/json.cc" "$VSW/components/mystring.cc" "$VSW/components/pattern.cc" \
  "$VSW/system/small_printf.cc" "$VSW/io/usb/tests/host_test_main.cpp" -- -fexceptions "${VINC[@]}"
vrun input_api_state "$VSW/api/tests/input_api_state_test.cpp" "$VSW/io/usb/keyboard_usb.cc" "$VSW/io/c64/joystick_output.cc" "$VSW/io/c64/keyboard_c64.cc" \
  "$VSW/io/usb/tests/host_test_main.cpp" -- -fexceptions -DNO_FILE_ACCESS "${VINC[@]}" -I"$VSW/io/c64" -I"$VSW/io/usb" -I"$VSW/infra"
HSW="$ROOT/host-app/software"
vrun restinput "$TST/test_restinput.cc" "$SRC/restinput.cc" "$SRC/restinput_http.cc" "$HSW/io/usb/keyboard_usb.cc" "$HSW/io/c64/joystick_output.cc" "$HSW/io/c64/keyboard_c64.cc" "$HSW/api/json.cc" \
  "$VSW/components/mystring.cc" "$VSW/components/pattern.cc" "$VSW/system/small_printf.cc" -- -Wall -Wno-unused-function -DNO_FILE_ACCESS -I"$TST" -I"$SRC" \
  -I"$HSW/io/usb" -I"$HSW/io/c64" -I"$HSW/api" -I"$VSW/components" -I"$VSW/system" -I"$VSW/io/stream" -I"$VSW/infra" -I"$VSW/io/usb/tests" -idirafter "$VSW/api"
# T354 D16: restinput.cc alone (no restinput_http.cc, no parser of input_api.h): what a core that leaves the routes out still links - a library's keys and joystick lines and the reset's release
vrun restinput_lib "$TST/test_restinput_lib.cc" "$SRC/restinput.cc" "$HSW/io/usb/keyboard_usb.cc" "$HSW/io/c64/joystick_output.cc" "$HSW/io/c64/keyboard_c64.cc" "$HSW/api/json.cc" \
  "$VSW/components/mystring.cc" "$VSW/components/pattern.cc" "$VSW/system/small_printf.cc" -- -Wall -Wno-unused-function -DNO_FILE_ACCESS -I"$TST" -I"$SRC" \
  -I"$HSW/io/usb" -I"$HSW/io/c64" -I"$HSW/api" -I"$VSW/components" -I"$VSW/system" -I"$VSW/io/stream" -I"$VSW/infra" -I"$VSW/io/usb/tests" -idirafter "$VSW/api"
# T192.1 MVP: the UI service on the real menu - ids, intents through the key path, questions, the token on the routes
# T192.1 D21: the API is generated from the declaration; the walk of every row, setting value and operation of a core's declaration is its app's unit <core>_uicover (T239.5 D13, T239.3 D61: the shared table is empty, the shared unit is gone)
# T192.3 S6 / S15: every key of the menu of a core, one hash per (tab, start state) against a golden made before the intent cut: each core's unit <core>_keywalk with its goldens keywalk_<core>.txt and ids_<core>.txt (T239.5 D13, T239.3 D61: the shared unit is gone with the shared table's last core)
# T192.3: the file manager module on its own, DEL deletes nothing, the neighbour takes a vanished row's place, the table is whole (the record menu's Timewarp and monitor keys: the NES's unit nes_cut)
run cut test_cut.cc overlay.cc screensvc.cc libload.cc libmenu.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc menutree.cc libfiles.cc table.cc $BASEL xinput.cc cbm_run.cc $C64 descrec.cc

# T162: the core application's bug report - sections, the descriptor's named registers (and no others), the file, GET /v1/report, no secrets
CRSRC="$RESTSRC corereport.cc iectrace.cc bugreport.cc overlay.cc descrec.cc"   # descrec.cc: T228 R8; iectrace.cc: T170 D2
run corereport test_corereport.cc $CRSRC
control cr_overwrite corereport.cc 's|if (c->fs->stat(path, \&sz, \&dir)) {|if (false) {|' test_corereport.cc $CRSRC
control cr_no_folder corereport.cc 's|if (c->fs->mkdir(dir)) {|if (true) {|' test_corereport.cc $CRSRC
# T170 D2: the serial port trace in the bug report (iectrace.cc) against a model of the register page
run iectrace test_iectrace.cc iectrace.cc bugreport.cc
control rs_setop settings_ops.cc 's/    bool saved = c->settings->set(i, v);/    bool saved = true; (void)v;/' test_rest.cc $RESTSRC

# T104.1 (Alex 2026-10-26): the memory of every core as machine.read_mem / machine.write_mem: the unit memops of each app (apple2_memops, a8_memops, nes_memops ...); the shared app has no core of it left (T239.3 D61)
unset CARGS RARGS

# T156: USB gamepads. The HID parser on descriptors written to the spec (none of them is the 8BitDo SN30 Pro's: its bytes are not known yet), the pad
# service on the real NES and SNES descriptors, the mapping wizard in the real menu. Controls: one defect each, the same test built against it must fail.
run hidpad test_hidpad.cc hidpad.cc
# T192.3 leak 1 (persistence): the wizard module saves the map through pad_save_map and tells the truth about it

# T142 (board, 2026-10-29): the board's printf (small_printf.cc) has no precision: "%.*s" / "%.8s" print wrong text, and the Mac's printf is
# fine with them, so no test sees it. No format string of the application may carry one (textcopy.h nf_copy copies instead).
printf_lint() {   # printf_lint FILE... : one line for every format with a string precision
  local f
  for f in "$@"; do
    sed 's#//.*$##' "$f" | grep -nE '"[^"]*%[-0-9]*\.(\*|[0-9]+)s' | sed "s#^#$f:#" || true
  done
}
if ca_in shared; then   # T174 D3: a check of the shared sources, in the group `shared` only
bad="$(printf_lint "$SRC"/*.cc "$SRC"/*.h "$CORES"/*.cc "$CORES"/*.h)"
if [ -n "$bad" ]; then echo "printf lint: a string precision the board's printf does not know:" >&2; echo "$bad" >&2; exit 1; fi
fi
# T148: the core folder (S1-S4, S7): made at the first start, settings moved in, ROMs from the folder alone, copied verified from the old places
CF="start.cc handover.cc $C64 $BASEL"
run corefolder test_corefolder.cc $CF
# T299 S4: the player's pure parts (coreapp/src/tour.cc), the same cases as the host's runner (tests/hostapp/run.sh test_tour)
run tour test_tour.cc tour.cc
# T148 D13: the start waits for the medium of the hand-over path before the core folder (and so before the .cor reopen and the libraries)
MW="mediumwait.cc corefolder.cc sha256_cc.cc"
run mediumwait test_mediumwait.cc $MW
control cf_no_saves corefolder.cc 's/        !corefolder_sub(cor_path, "saves", s, sizeof(s))) {/        false) {/;s/    ok = ok \&\& fs->mkdir(s);//' test_corefolder.cc $CF
control cf_cfg_keep_old corefolder.cc 's/    fs->remove(oldp);//' test_corefolder.cc $CF
control cf_cfg_overwrite corefolder.cc 's/if (fs->stat(newp, \&size, \&dir) || !fs->stat/if (!fs->stat/' test_corefolder.cc $CF
control cf_cfg_noverify corefolder.cc 's/ || fs->load(newp, b, sizeof(b)) != got || memcmp(a, b, (size_t)got) != 0//' test_corefolder.cc $CF
control cf_copy_noverify corefolder.cc 's/    if (back != got || memcmp(want, have, 32) != 0) {/    if (false) {/' test_corefolder.cc $CF
control cf_copy_keepbad corefolder.cc 's/        fs->remove(dst);//' test_corefolder.cc $CF
control cf_overwrite romfind.cc 's/        lack\[i\] = !have;/        lack[i] = true;/' test_corefolder.cc $CF
control cf_start_cfg start.cc 's/if (!corefolder_cfg(c->cor_path, c->cfg_path, sizeof(c->cfg_path))) {/if (!handover_cfg_path(c->cor_path, c->cfg_path, sizeof(c->cfg_path))) {/' test_corefolder.cc $CF

# T148 D7: the ROM table the host application's maintenance page reads (T336 S9: plain data for the cores that left the tree) holds the rows this tree's descriptors generate; a stale copy is a red run
t_romreq() {
  build "$T/gen_romreq" "$TST/gen_romreq.cc" $DESCS
  "$T/gen_romreq" > "$T/romreq_shared.inc"
  # the host's table also holds the rows of cores that are not in the shared table (every moved core's app has its own): the shared app's rows (none today) must all be in it, in their order
  python3 -I - "$T/romreq_shared.inc" "$HA/romreq_table.inc" <<'PY' || { echo "romreq_table.inc is stale: gen_romreq's rows of the shared app are not (in this order) in host/app/lib/romreq_table.inc" >&2; exit 1; }
import sys
shared = [l for l in open(sys.argv[1]) if not l.startswith("//")]
host = iter(l for l in open(sys.argv[2]) if not l.startswith("//"))
sys.exit(0 if all(any(h == r for h in host) for r in shared) else 1)   # the shared table (the made-up core) holds no ROM row any more: an empty list is whole
PY
  return 0   # a closing "cmd && {...}" that did not fire is no failure of the unit
}
ca_in shared && cc_block romreq t_romreq
PASS=$((PASS + 1))

# T180 D9 (#43): "Unzip here" in every core from the one copy in <dir of the .cor>/apps. The fixtures are made by the real packer from the real app.toml
# and the Mac build of apps/unzip runs inside the real loader over the FakeFs; the test needs no RISC-V instruction.
python3 -I "$TST/gen_unzip.py" "$T/unzipfx" "$ROOT"
UZ="$T/unzipfx"; BASEL_NOSTUB="${BASEL/appindex_stub.cc/appindex.cc}"   # the real index instead of the stub the base links
UZSRC="overlay.cc screensvc.cc descrec.cc libmenu.cc bundle.cc mediumwait.cc handover.cc libload.cc libscan.cc unzip.c miniz.c miniz_tinfl.c miniz_zip.c miniz_lib.cc u2p_compat.c glue.cc desc_check.cc menutree.cc menuctl.cc picklist.cc filemgr.cc menukeytab.cc menuflows.cc menuvlist.cc lineedit.cc svcjson.cc $BASEL_NOSTUB $C64"
CC_EXTRA="$UZ/unzip.u2a $UZ/unzip2.u2a $UZ/plain.u2a $UZ/ringapp.u2a $UZ/libfile.u2a $UZ/t.zip $UZ/manifest.txt"
CARGS="$UZ" RARGS="$UZ"
run unzip test_unzip.cc $UZSRC

# T186 (S1-S3): the FTP client against a scripted server model (test_ftp.cc, lwIP fakes in ftpstub/, virtual clock); fixes adapted from the fork f7f665ab
run ftp test_ftp.cc ftp_client.cc ftp_exports.cc

CARGS="" RARGS=""   # the run arguments of the units above (the unzip fixtures) are no argument of these


CARGS="" RARGS=""





CARGS="" RARGS=""




CARGS="" RARGS=""


CARGS="" RARGS=""

CARGS="" RARGS=""

CARGS="" RARGS=""

CARGS="" RARGS=""

CARGS="" RARGS=""
CARGS="" RARGS=""

CARGS="" RARGS=""

# T239 D17: the units of every core whose tests live in its own folder (cores/<id>/app/tests/units.sh, tools/tests_to_core.py): its app's wrapper, include path, driver table and
# units, sourced here, after every variable of the shared units is set
for f in "$ROOT"/cores/*/app/tests/units.sh; do if [ -f "$f" ]; then source "$f"; fi; done
pjob_drain
kg_end
[ ! -e "$T/ca_bad" ] || { echo "tests/coreapp: a unit lists a file of a core outside its group (above)" >&2; exit 1; }
for u in $CA_UNITS; do
  grep -qx "$u" "$T/ca_units_done" 2>/dev/null || { echo "tests/coreapp: $u (CA_UNITS) is no unit of this harness in the group $CA_GROUP" >&2; exit 1; }
done
echo "tests/coreapp: $PASS test programs passed, $PJ_N parallel controls (JOBS=$JOBS), every negative control failed as it must"
