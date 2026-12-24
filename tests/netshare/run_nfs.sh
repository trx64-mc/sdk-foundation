#!/bin/sh
# T352: NFS-Ganesha (user space, NFSv3 over TCP) in the container, the client against it. Needs --cap-add DAC_READ_SEARCH.
. /s/tests/netshare/scenarios.sh
ROOT=/srv/share; mkdir -p $ROOT /var/run/ganesha /var/lib/nfs/ganesha
cat > /etc/ganesha.conf <<X
NFS_CORE_PARAM { Protocols = 3; Enable_NLM = false; Enable_RQUOTA = false; }
NFSV3 { }
EXPORT {
  Export_Id = 1; Path = $ROOT; Pseudo = /share; Access_Type = RW; Squash = No_Root_Squash;
  Transports = TCP; Protocols = 3; SecType = sys; Disable_ACL = true;
  FSAL { Name = VFS; }
}
X
start() {
  pgrep rpcbind >/dev/null || rpcbind -w; sleep 1
  ganesha.nfsd -f /etc/ganesha.conf -L /tmp/ganesha.log -N NIV_EVENT; sleep 4
}
stop() { pkill ganesha.nfsd; sleep 2; }
prepare
start
rpcinfo -p 127.0.0.1 | grep -v "udp\|portmapper"; grep -i "mount\|MNT\|error\|fatal" /tmp/ganesha.log | head -8
CLI="/out/ns_cli nfs 127.0.0.1 $ROOT x x"
run_scenarios "nfs3"
out=$(/out/ns_cli nfs 127.0.0.1 /srv/nosuch x x connect 2>&1); echo "no export -> $out"; echo "$out" | grep -q "No such share"; chk "no such export named" $?
out=$(/out/ns_cli nfs 10.255.255.1 $ROOT x x connect 2>&1); echo "no server -> $out"; echo "$out" | grep -q "not found or not answering\|did not answer"; chk "unreachable server named" $?
out=$(/out/ns_cli nfs no-such-host.invalid $ROOT x x connect 2>&1); echo "unknown name -> $out"; echo "$out" | grep -q "not found or not answering"; chk "unknown name named" $?
( $CLI cat /src_100MB.bin > /tmp/mid.txt 2>&1 & ); sleep 0.15; stop; sleep 1; start; sleep 3
grep -q "read:" /tmp/mid.txt && ok "restart in the middle of a read: error reported ($(cat /tmp/mid.txt))" || bad "restart mid-read gave: $(cat /tmp/mid.txt)"
$CLI cat /src_16MB.bin | grep -q "size 16777216"; chk "after the restart the next read works" $?
echo "RESULT nfs: $PASS passed, $FAIL failed"
