#!/bin/sh
# The terminal's tests on the computer. `run.sh` = the parts without a board. `run.sh s6 <trx64-mc/terminal checkout>` = the twenty lines of T386 S6 on both clients, each against
# the checkout's mock board (`cargo build --release --examples` there first); prints the difference.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
app=$here/..
top=$app/../..
out=${OUT:-$(mktemp -d)}
inc="-I$app/src -I$top/uicore/term"
cc -std=c99 -Wall -Wextra -Werror $inc -c "$top/uicore/term/termcmd.c" -o "$out/termcmd.o"
cc -std=c99 -Wall -Wextra -Werror -Dsnprintf=t_snprintf -Dvsnprintf=t_vsnprintf -Dstrtol=t_strtol -Dstrcspn=t_strcspn -Dstrpbrk=t_strpbrk -c "$app/src/tlibc.c" -o "$out/tlibc.o"
c++ -std=c++11 -Wall -Wextra -Werror $inc "$app/src/term.cc" "$app/src/tjson.cc" "$here/test_terminal.cc" "$out/termcmd.o" "$out/tlibc.o" -o "$out/test_terminal"
"$out/test_terminal" unit
[ "${1:-}" = s6 ] || exit 0
mc=$2/target/release
pid=
trap '[ -z "$pid" ] || kill $pid 2>/dev/null || true' EXIT
board() {
    [ -z "$pid" ] || { kill "$pid"; wait "$pid" 2>/dev/null || true; }
    "$mc/examples/mock_board" >/dev/null &
    pid=$!
    sleep 1
}
board
"$out/test_terminal" script "$here/s6.txt" >"$out/board.log"
board
set --
while IFS= read -r l; do set -- "$@" "$l"; done <"$here/s6.txt"
TRX64MC_HOME="$out/home" TRX64MC_KEY=trx_0123456789abcdef "$mc/trx64mc" 127.0.0.1:8064 run "$@" >"$out/computer.log" 2>&1 || true
board
"$out/test_terminal" script "$here/s6more.txt" >"$out/more.log"
board
"$out/test_terminal" screen 36 "$here/s6.txt" >"$out/screen36.txt"
echo "logs in $out"
diff "$out/computer.log" "$out/board.log" || true
