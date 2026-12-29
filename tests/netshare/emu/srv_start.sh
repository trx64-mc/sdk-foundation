#!/bin/sh
# inside t352-srv: Samba (data = user smbuser/pass123 rw, ro = read only) and Ganesha NFSv3, share /srv/share Started as: docker run -d --init --name t352-srv --cap-add SYS_ADMIN --cap-add DAC_READ_SEARCH -v <run folder>:<the same path> -v <run folder>:/w -v <run folder>/share:/srv/share t352-env sleep infinity (/srv/share is a mount: Ganesha cannot export a folder of the overlay)
set -x
ROOT=/srv/share; mkdir -p $ROOT/big $ROOT/disks $ROOT/cores /var/lib/samba/private /var/run/ganesha /var/lib/nfs/ganesha
[ -f $ROOT/.made ] || { for i in $(seq 1 1000); do head -c 300 /dev/urandom > $ROOT/big/file$(printf %04d $i).prg; done
  head -c 174848 /dev/zero > $ROOT/disks/blank.d64; head -c 3000000 /dev/urandom > $ROOT/disks/data.bin; echo hello > $ROOT/readme.txt; touch $ROOT/.made; }
cp /w/*.cor $ROOT/cores/ 2>/dev/null
chmod -R a+rwX $ROOT
useradd -M smbuser 2>/dev/null; (echo pass123; echo pass123) | smbpasswd -s -a smbuser >/dev/null
cat > /etc/samba/smb.conf <<X
[global]
  workgroup = WORKGROUP
  server min protocol = SMB2_02
  server max protocol = SMB3_11
  server signing = auto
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
[ro]
  path = $ROOT
  read only = yes
  force user = root
  guest ok = no
X
smbd -D --configfile=/etc/samba/smb.conf
cat > /etc/ganesha.conf <<X
NFS_CORE_PARAM { Protocols = 3; Enable_NLM = false; Enable_RQUOTA = false; }
NFSV3 { }
EXPORT {
  Export_Id = 1; Path = $ROOT; Pseudo = /share; Access_Type = RW; Squash = No_Root_Squash;
  Transports = TCP; Protocols = 3; SecType = sys; Disable_ACL = true;
  FSAL { Name = VFS; }
}
X
rpcbind -w; sleep 1
ganesha.nfsd -f /etc/ganesha.conf -L /tmp/ganesha.log -N NIV_EVENT
sleep 3; rpcinfo -p 127.0.0.1 | head -20; ss -ltn | head
