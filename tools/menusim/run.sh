#!/usr/bin/env bash
# T236: the menu simulator - the real menus of the core application and the host application natively on this machine, in a window
# (docs/specs/done/T236-menu-simulator.md).
#
#   tools/menusim/run.sh <core> [--mode M] [--toml FILE] [--ops FILE] [--stick FILE] [--scale N]     a core's menu in the window
#   tools/menusim/run.sh <core> --keys F3,DOWN,RETURN --shot out.png [...]                         headless: the keys, one PNG, end
#   tools/menusim/run.sh <core> --keys K1,K2,... --stats FILE                                       headless: one line of figures per key (T239.3 P7; speed.sh runs it)
#   tools/menusim/run.sh <core> --av ...                                                           the Analog row too (T259 P5: it is the gateware's, there is none here: off by default)
#   tools/menusim/run.sh --host [--mode M] [--scale N] [--keys ... --shot out.png]                 the host application's menu
#   tools/menusim/run.sh --host --keys K1,K2,... --steps FILE [--shots DIR]                         headless: every step's frame and state (same_host.sh, the host's A/B)
#   tools/menusim/run.sh --tree DIR <core>|--host ...                                               the application of another tree (a worktree)
#   tools/menusim/run.sh --list                                                                     the cores of the core table
#
# The build is the render benches' (tests/coreapp/srclist.sh, tests/hostapp/srclist.sh: the sources and the stubs; tests/lvgl_objs.sh: LVGL's
# objects), one object per source in .ci/menusim/<tree>/ with its dependencies, so a change rebuilds what it touches; nice -n 15, two jobs. The host
# application runs over a fresh tree of tests/hostapp/render/mktree.py each start. A tool: no pipeline stage, no image. Needs a C++ compiler,
# python3 and SDL2 (Mac: brew install sdl2; found with pkg-config, else sdl2-config).
set -euo pipefail
TOOL="$(cd "$(dirname "$0")/../.." && pwd)"
TREE="$TOOL"
HOST=""
args=()
while [ $# -gt 0 ]; do
  case "$1" in
    --tree) TREE="$(cd "${2:?--tree needs a directory}" && pwd)"; shift 2 ;;
    --host) HOST=1; shift ;;
    *) args+=("$1"); shift ;;
  esac
done
[ -n "$HOST" ] || [ ${#args[@]} -gt 0 ] || { sed -n 2,15p "$0" | sed 's/^# \{0,1\}//'; exit 2; }
ROOT="$TREE"
# T239.3 V-3b: the I/O bases and the table of the base blocks come from the TOML A of the host (CPATH: hostio.h, basetab.h), as in the host tests; the tree's own copy of the script when it has one
if [ -f "$ROOT/tests/hostgen.sh" ]; then source "$ROOT/tests/hostgen.sh"; else ROOT="$TOOL" source "$TOOL/tests/hostgen.sh"; fi

if pkg-config --exists sdl2 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl2)"; SDL_LIBS="$(pkg-config --libs sdl2)"
elif command -v sdl2-config >/dev/null 2>&1; then
  SDL_CFLAGS="$(sdl2-config --cflags)"; SDL_LIBS="$(sdl2-config --libs)"
else
  echo "menusim: SDL2 not found - brew install sdl2 (Windows/MSYS2: pacman -S mingw-w64-x86_64-SDL2)" >&2; exit 1
fi
key="$(printf '%s' "$ROOT" | shasum | cut -c1-12)"
BD="$TOOL/.ci/menusim/$key"
LVSH="$ROOT/tests/lvgl_objs.sh"; [ -x "$LVSH" ] || LVSH="$TOOL/tests/lvgl_objs.sh"
now() { python3 -c 'import time; print("%.1f" % time.time())'; }

# gen NAME MAIN "FLAGS" "SOURCES" LVGL_OBJS: $BD/<NAME>/Makefile, one object per source and the program NAME linked from them, MAIN and LVGL
gen() {
  local name="$1" main="$2" flags="$3" srcs="$4" lvobjs="$5" d="$BD/$1" s o
  mkdir -p "$d/obj"
  {
    echo "FLAGS := $flags"
    echo "SDL_CFLAGS := $SDL_CFLAGS"
    echo "OBJ :="
    for s in $srcs; do
      o="obj/$(printf '%s' "${s#"$ROOT"/}" | tr '/' '_' | sed -E 's/\.(cc|c)$/.o/')"
      echo "OBJ += $o"
      printf '%s: %s\n\t$(CXX) $(FLAGS) -c $< -o $@\n' "$o" "$s"
    done
    printf 'obj/%s.o: %s\n\t$(CXX) $(FLAGS) $(SDL_CFLAGS) -c $< -o $@\n' "$name" "$main"
    printf '%s: $(OBJ) obj/%s.o\n\t$(CXX) -o $@ $(OBJ) obj/%s.o %s/*.o %s -lz -lm -pthread\n' "$name" "$name" "$name" "$lvobjs" "$SDL_LIBS"
    echo "-include \$(OBJ:.o=.d) obj/$name.d"
  } > "$d/Makefile.new"
  if cmp -s "$d/Makefile.new" "$d/Makefile"; then rm "$d/Makefile.new"; else mv "$d/Makefile.new" "$d/Makefile"; fi
  touch "$d/.stamp"
  local t0; t0=$(now)
  nice -n 15 make -s -C "$d" -j2 "$name"
  echo "menusim: $(find "$d/obj" -name '*.o' | wc -l | tr -d ' ') objects, $(find "$d/obj" -name '*.o' -newer "$d/.stamp" | wc -l | tr -d ' ') rebuilt," \
       "linked in $(python3 -c "print('%.1f' % ($(now) - $t0))") s"
}

# T239.3 D32: the rows' tab, group and order are the base UI TOML's (coreapp/base_ui.toml, a core's menu.toml places over it): the table the simulator links is made of that file now
if [ -z "$HOST" ] && [ -f "$ROOT/tools/gen_base_ui.py" ]; then
  python3 "$ROOT/tools/gen_base_ui.py" --check > /dev/null 2>&1 || python3 "$ROOT/tools/gen_base_ui.py" > /dev/null
fi

if [ -n "$HOST" ]; then
  [ -f "$ROOT/tests/hostapp/srclist.sh" ] || { echo "menusim: $ROOT has no tests/hostapp/srclist.sh (older than T236): --host needs it" >&2; exit 1; }
  # shellcheck source=/dev/null
  source "$ROOT/tests/hostapp/srclist.sh"
  hostapp_srcs
  # the tree the host runs over, fresh each start: what a run writes (boot.cfg, the menu picture) does not carry into the next. MENUSIM_HOST_DIR=DIR: made
  # there instead of the build directory (same_host.sh: both trees run over the same path; a run of its own each, so two runs can go side by side)
  HT="${MENUSIM_HOST_DIR:-$BD}/host-tree"
  rm -rf "$HT" "$HT"_*
  mkdir -p "$(dirname "$HT")"
  python3 "$ROOT/tests/hostapp/render/mktree.py" "$HT" > /dev/null
  # MENUSIM_FIXED_TIME=1 (same_host.sh): every file of the trees gets one modification time, and boot.cfg's stored mtimes are that time, so nothing of a
  # run depends on the second mktree.py ran in
  if [ -n "${MENUSIM_FIXED_TIME:-}" ]; then
    python3 -I - "$HT" <<'PY'
import os, sys, glob
T = 1793368800                                                  # 2026-10-30 14:00:00 UTC, the rig's FAT time day
base = sys.argv[1]
for tree in [base] + sorted(glob.glob(base + "_*")):
    cfg = os.path.join(tree, "Flash", "boot.cfg")
    if os.path.exists(cfg):
        out = []
        for line in open(cfg, encoding="latin-1").read().split("\n"):
            if line.startswith("core="):
                f = line.split("|")
                if len(f) >= 5 and f[4].isdigit() and f[4] != "0":
                    f[4] = str(T)
                line = "|".join(f)
            out.append(line)
        open(cfg, "w", encoding="latin-1").write("\n".join(out))
    for d, dirs, files in os.walk(tree):
        for n in files + dirs:
            os.utime(os.path.join(d, n), (T, T), follow_symlinks=False)
    os.utime(tree, (T, T))
PY
  fi
  FW_SHA="$(python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$HT""_cv/Usb0/fw/vendor.ue2")"
  # MENUSIM_NO_BUILD=1 (same_host.sh, after its one build run per tree): the program as built, so runs side by side do not race in one build directory
  if [ -z "${MENUSIM_NO_BUILD:-}" ] || [ ! -x "$BD/hostsim/hostsim" ]; then
  mkdir -p "$BD/hostsim/conf"
  cmp -s "$HB/lv_conf.h" "$BD/hostsim/conf/lv_conf.h" || cp "$HB/lv_conf.h" "$BD/hostsim/conf/lv_conf.h"
  OBJS="$(nice -n 15 "$LVSH" "$L" "$HB/lv_conf.h")"
  gen hostsim "$TOOL/tools/menusim/hostsim.cc" \
    "$HOST_DEFS -O0 -g -DHOSTAPP_FLASH_LOCK=1 -DFW_TEST_SHA=$FW_SHA -I$BD/hostsim/conf -I$ROOT/tests/hostapp/render/stub $HOST_INCS -I$ROOT/tests/hostapp -MMD -MP" \
    "${HOSTSIM_UI_SRCS:-$H/hostui.cc $H/discover.cc $H/cfw.cc $H/cfwicon.cc} $HOST_SRCS" "$OBJS"
  fi
  # (HOSTSIM_UI_SRCS: a tree whose tests/hostapp/srclist.sh sets it names the sources of its screens itself; the default is the four the render bench's negative controls replace)
  # MENUSIM_HOST_TREE=txp|nosd|cv|...: the sibling tree mktree.py makes (<root>_<name>): T271 shows its screens over the tree of the app patches.
  # %T in an argument is the trees' base path (--edid %T_wiz/edid60.bin)
  for i in ${args[@]+"${!args[@]}"}; do args[$i]="${args[$i]//%T/$HT}"; done
  exec "$BD/hostsim/hostsim" --tree "$HT${MENUSIM_HOST_TREE:+_$MENUSIM_HOST_TREE}" ${args[@]+"${args[@]}"}
fi

# The tree's own source list; a tree older than T236 (no srclist.sh) gets this tool's, with APPDIRS and NOT_HERE read from its bench.
if [ -f "$ROOT/tests/coreapp/srclist.sh" ]; then
  # shellcheck source=/dev/null
  source "$ROOT/tests/coreapp/srclist.sh"
else
  # shellcheck source=../../tests/coreapp/srclist.sh
  source "$TOOL/tests/coreapp/srclist.sh"
  eval "$(grep -E '^(APPDIRS|NOT_HERE)=' "$ROOT/tests/coreapp/render/run.sh")"
  echo "menusim: $ROOT has no tests/coreapp/srclist.sh: its bench's list is used, menu_rig.h comes from $TOOL"
fi
coreapp_srcs
L="${ULTIMATE_SW:-$ROOT/vendor/gideon/software}/lvgl"
OBJS="$(nice -n 15 "$LVSH" "$L" "$SRC/lv_conf.h")"
mkdir -p "$BD/menusim/conf"
# T239.3 D31: the driver table the drive library and the SID library name their registers through (the same call as tests/coreapp/run.sh)
python3 "$ROOT/tools/descrec.py" drivers "$ROOT/coreapp/gateware/shared.toml" "$BD/drv" --maps "$ROOT/app/sdkpkg/maps" > /dev/null
cmp -s "$SRC/lv_conf.h" "$BD/menusim/conf/lv_conf.h" || cp "$SRC/lv_conf.h" "$BD/menusim/conf/lv_conf.h"
# T239.3 V-4b (D32): a core with an app of its own (cores/<id>/app/sdk.toml, [app] desc) is not in the shared image's core table. Its descriptor is the library's (the symbol its TOML B
# names, compiled by coreapp_srcs against the driver table of its TOML A) and its menu is its record, cores/<id>/app/desc.toml: own_cores.h gives menusim the descriptors, and the
# record is the menu TOML of a run that names one of them and gives no --toml.
OWN_IDS="$(python3 "$ROOT/tools/core_toml.py" lanes | awk '{ print $1 }')"   # T213.3: every core with an app of its own, the large ones too
{
  echo "// generated by tools/menusim/run.sh: the descriptors of the cores with an app of their own"
  for c in $OWN_IDS; do echo "extern const CoreDesc $(python3 "$ROOT/tools/core_toml.py" sdk "$c" desc);"; done
  echo "static const CoreDesc *const own_cores[] = {"
  for c in $OWN_IDS; do echo "    &$(python3 "$ROOT/tools/core_toml.py" sdk "$c" desc),"; done
  echo "    0 };"
} > "$BD/menusim/conf/own_cores.h.new"
if cmp -s "$BD/menusim/conf/own_cores.h.new" "$BD/menusim/conf/own_cores.h"; then rm "$BD/menusim/conf/own_cores.h.new"; else mv "$BD/menusim/conf/own_cores.h.new" "$BD/menusim/conf/own_cores.h"; fi
gen menusim "$TOOL/tools/menusim/menusim.cc" \
  "$CORE_DEFS -O0 -g -DGOLDEN_DIR=\\\"$ROOT/tests/coreapp/golden\\\" -I$BD/menusim/conf -I$BD/drv -iquote $L $CORE_INCS -idirafter $TOOL/tests/coreapp -MMD -MP" \
  "$SRCS" "$OBJS"
if [ ${#args[@]} -gt 0 ] && [ -f "$ROOT/cores/${args[0]}/app/desc.toml" ] && printf '%s\n' $OWN_IDS | grep -qx "${args[0]}" && ! printf '%s\n' "${args[@]}" | grep -qx -e '--toml'; then
  args+=(--toml "$ROOT/cores/${args[0]}/app/desc.toml")
fi
exec "$BD/menusim/menusim" --root "$ROOT" "${args[@]}"
