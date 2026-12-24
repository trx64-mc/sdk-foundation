#!/bin/sh
# T352: Samba in the container, the client against it: SMB2, SMB3 with signing required, SMB3 with encryption required, guest, wrong password, no such share, server restart.
. /s/tests/netshare/scenarios.sh
ROOT=/srv/share; mkdir -p $ROOT /var/lib/samba/private
useradd -M smbuser 2>/dev/null; (echo pass123; echo pass123) | smbpasswd -s -a smbuser >/dev/null
conf() {   # $1 max protocol, $2 signing, $3 encrypt
cat > /etc/samba/smb.conf <<X
[global]
  workgroup = WORKGROUP
  server min protocol = SMB2_02
  server max protocol = $1
  server signing = $2
  server smb encrypt = $3
  map to guest = Bad User
  disable netbios = yes
  smb ports = 445
  log level = 0
  load printers = no
  printing = bsd
  printcap name = /dev/null
[data]
  path = $ROOT
  read only = no
  force user = root
  guest ok = no
[pub]
  path = $ROOT
  read only = no
  guest ok = yes
  force user = root
X
}
start() { smbd -D --configfile=/etc/samba/smb.conf; sleep 2; }
stop() { pkill smbd; sleep 1; }
prepare
for mode in "SMB2_10 auto off smb2" "SMB3_11 mandatory off smb3-signed" "SMB3_11 auto required smb3-encrypted"; do
  set -- $mode; conf $1 $2 $3; start
  CLI="/out/ns_cli smb 127.0.0.1 data smbuser pass123"
  run_scenarios "$4"
  stop
done
conf SMB3_11 auto off; start
CLI="/out/ns_cli smb 127.0.0.1 pub guest ''"
out=$(/out/ns_cli smb 127.0.0.1 pub guest "" connect 2>&1); [ "$out" = "Connected" ]; chk "guest connect" $?
/out/ns_cli smb 127.0.0.1 pub guest "" ls /names | grep -q "2 entries"; chk "guest list" $?
out=$(/out/ns_cli smb 127.0.0.1 data smbuser wrongpw connect 2>&1); echo "wrong password -> $out"; echo "$out" | grep -q "password"; chk "wrong password names the login" $?
out=$(/out/ns_cli smb 127.0.0.1 nosuch smbuser pass123 connect 2>&1); echo "no share -> $out"; echo "$out" | grep -q "No such share"; chk "no such share named" $?
out=$(NS_OP_MS=3000 /out/ns_cli smb 127.0.0.1 data nouser pass123 connect 2>&1); echo "wrong user -> $out"; echo "$out" | grep -q "password"; chk "wrong user names the login" $?
out=$(/out/ns_cli smb 10.255.255.1 data smbuser pass123 connect 2>&1); echo "no server (black hole) -> $out"; echo "$out" | grep -q "not answering\|did not answer"; chk "unreachable server named" $?
out=$(/out/ns_cli smb no-such-host.invalid data smbuser pass123 connect 2>&1); echo "unknown name -> $out"; echo "$out" | grep -q "not found or not answering"; chk "unknown name named" $?
CLI="/out/ns_cli smb 127.0.0.1 data smbuser pass123"
# a server restart in the middle of a 100 MB read: the client reports an error, the next try works
( NS_DEBUG=1 $CLI cat /src_100MB.bin > /tmp/mid.txt 2>&1 & ); sleep 0.12; stop; sleep 1; start; sleep 4
grep -q "read:" /tmp/mid.txt && ok "restart in the middle of a read: error reported ($(cat /tmp/mid.txt))" || bad "restart mid-read gave: $(cat /tmp/mid.txt)"
$CLI cat /src_16MB.bin | grep -q "size 16777216"; chk "after the restart the next read works" $?
echo "RESULT smb: $PASS passed, $FAIL failed"
