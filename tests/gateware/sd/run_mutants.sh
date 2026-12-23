#!/bin/sh
# T322: deliberately broken engines: each mutant of sd_stream.vhd must make the bench go red (a green mutant is a hole in the bench).
# usage: run_mutants.sh [iterations of the directed run [iterations of the random run]]      one process at a time; output: one line per mutant, RED = caught
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${SDS_OUT:-/tmp/sds_mut}; mkdir -p "$out"
it=${1:-8}
it0=${2:-40}
F=$here/../../../blocks/host-platform/sd-fast
src=$F/sd_stream.vhd
mut() {   # name  python-expression-of-s
  name=$1
  python3 - "$src" "$out/mut_$name.vhd" "$name" "$F/sd_phy.vhd" "$out/mutphy_$name.vhd" <<'PY'
import sys
src, dst, name, phy, phydst = sys.argv[1:6]
s = open(src).read()
p = open(phy).read()
open(phydst, "w").write(p)
M = {
 "crc_error_good":  ("if c_new = X\"0000\" then", "if true then"),
 "write_resp_ignored": ("if (b and X\"1F\") = X\"05\" then", "if true then"),
 "word_beyond_end": ("                                    good_v := good + 1;\n                                    if good_v = tot_blocks then\n                                        stop_v := '1';\n                                        rx_st  <= rx_done;\n                                    else\n                                        rx_st    <= rx_tok;",
                     "                                    good_v := good + 1;\n                                    if good_v = tot_blocks then\n                                        push := '1'; pdata := X\"DEADBEEF\";\n                                        stop_v := '1';\n                                        rx_st  <= rx_done;\n                                    else\n                                        rx_st    <= rx_tok;"),
 "no_register_lock": ("                        if eng_act = '1' then\n                            collide <= '1';                  -- SPEED, CTRL and SMP are locked while the engine runs", "                        if false then\n                            collide <= '1';"),
 "memory_dead_hangs": (" or mem_dead = '1') then", ") then"),
 "range_unchecked": ("\n                       or (end_w(24) = '1' and end_w(23 downto 0) /= 0) then", " then"),
 "second_start_accepted": ("elsif io_req.data(0) = '1' and eng_act = '0' then", "elsif io_req.data(0) = '1' then"),
 "last_block_fault_lost": ("if stopping = '1' and fault = F_NONE then", "if false then"),
 "last_block_counted": ("if good_v > m_words(22 downto 7) then", "if false then"),
 "start_mid_byte": ("(a /= X\"10\" or phy_busy = '0' or eng_act = '1')", "true"),
 "detect_bounce": ("det_db = '1'", "SD_DETECTn = '1'"),
 "rx_not_late": ("PHY:if unsigned(rate) = resize(unsigned(smp), 9) + 1 then", "if false then"),
}
a, b = M[name]
if a.startswith("PHY:"):
    a = a[4:]
    assert p.count(a) == 1, (name, p.count(a))
    open(phydst, "w").write(p.replace(a, b))
    open(dst, "w").write(s)
else:
    n = 2 if name == "detect_bounce" else 1
    assert s.count(a) == n, (name, s.count(a))
    open(dst, "w").write(s.replace(a, b))
PY
  # the random run (mode 0: injected CRC errors, bad responses, aborts, removals) and the directed run (mode 2): a mutant is caught if either shows a FAIL line that is no coverage line
  SDS_RTL="$out/mut_$name.vhd" SDS_PHY="$out/mutphy_$name.vhd" SDS_OUT="$out/b_$name" sh "$here/run.sh" 1 $it0 0 1 0 > "$out/log_$name.txt" 2>&1 || true
  SDS_RTL="$out/mut_$name.vhd" SDS_PHY="$out/mutphy_$name.vhd" SDS_OUT="$out/b_$name" sh "$here/run.sh" 1 $it 2 1 0 >> "$out/log_$name.txt" 2>&1 || true
  # the coverage report of a run of 8 iterations always misses states (that is no verdict on the mutant): only the other FAIL lines count
  nf=$(grep "FAIL:" "$out/log_$name.txt" | grep -vc "no abort ever landed" || true)
  if [ "$nf" = 0 ]; then
    echo "GREEN $name: no FAIL line   <-- NOT CAUGHT"
  elif [ "$nf" != 0 ]; then
    echo "RED   $name: $nf FAIL lines ($(grep 'FAIL:' "$out/log_$name.txt" | grep -v 'no abort ever landed' | head -1 | sed 's/^.*FAIL: //' | cut -c1-90))"
  else
    echo "?     $name: no verdict"
  fi
}
for n in crc_error_good write_resp_ignored word_beyond_end no_register_lock memory_dead_hangs range_unchecked second_start_accepted last_block_fault_lost last_block_counted start_mid_byte detect_bounce rx_not_late; do mut $n; done
