# T352: the scenarios of the order against one server, sourced by run_smb.sh and run_nfs.sh. $CLI is ns_cli with the server arguments; $ROOT the shared folder on the server's disk.
PASS=0; FAIL=0
ok() { PASS=$((PASS+1)); echo "PASS $1"; }
bad() { FAIL=$((FAIL+1)); echo "FAIL $1"; }
chk() { if [ "$2" = 0 ]; then ok "$1"; else bad "$1"; fi; }

prepare() {
  rm -rf "$ROOT"/*; mkdir -p "$ROOT/many" "$ROOT/names"
  i=0; while [ $i -lt 1000 ]; do : > "$ROOT/many/f$i.d64"; i=$((i+1)); done
  head -c 174848 /dev/urandom > "$ROOT/disk.d64"
  for mb in 1 16 100; do head -c $((mb*1048576)) /dev/urandom > "$ROOT/src_${mb}MB.bin"; done
  : > "$ROOT/names/Größe Übung äöüß.d64"
  L=$(printf 'x%.0s' $(seq 1 200)); : > "$ROOT/names/${L}.prg"
  chmod -R a+rwX "$ROOT"
}

run_scenarios() {   # $1 = label (smb3-signed ...), writes the lines for the report
  L=$1
  out=$($CLI connect 2>&1); [ "$out" = "Connected" ]; chk "$L connect" $?
  n=$($CLI ls /many 2>&1 | tail -1); [ "$n" = "1000 entries" ]; chk "$L list 1000 entries ($n)" $?
  $CLI ls /names 2>&1 | grep -q "Größe Übung äöüß.d64"; chk "$L umlaut name listed" $?
  $CLI ls /names 2>&1 | grep -q "^- .* $(printf 'x%.0s' $(seq 1 200)).prg"; chk "$L 200 character name listed" $?
  for mb in 1 16 100; do
    r=$($CLI get /src_${mb}MB.bin /tmp/got_${mb}.bin 2>&1); cmp -s /tmp/got_${mb}.bin "$ROOT/src_${mb}MB.bin"; chk "$L read ${mb} MB identical: $(echo $r | sed 's/crc32 [0-9a-f]* //')" $?
    r=$($CLI put /tmp/got_${mb}.bin /up_${mb}MB.bin 2>&1); cmp -s "$ROOT/up_${mb}MB.bin" "$ROOT/src_${mb}MB.bin"; chk "$L write ${mb} MB identical: $(echo $r | sed 's/crc32 [0-9a-f]* //')" $?
  done
  rm -f /tmp/got_*.bin
  $CLI mv /up_1MB.bin /moved.bin | grep -q ok; [ -f "$ROOT/moved.bin" ] && [ ! -f "$ROOT/up_1MB.bin" ]; chk "$L rename" $?
  $CLI rm /moved.bin | grep -q ok; [ ! -f "$ROOT/moved.bin" ]; chk "$L delete" $?
  $CLI mkdir /newdir | grep -q ok; [ -d "$ROOT/newdir" ]; chk "$L mkdir" $?
  $CLI df | grep -q "df: ok"; chk "$L free space" $?
}
