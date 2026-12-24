#!/bin/sh
# T352: build the client (netshare + NFS + libsmb2 + the command line) for Linux x86; run inside the image t352-env with the source tree at /s.
set -e
cd /s
O=/tmp/ns_build; rm -rf $O; mkdir -p $O/smb2 $O/inc
V=vendor/libsmb2
cat > $O/inc/config.h <<'X'
#define HAVE_POLL_H 1
#define HAVE_UNISTD_H 1
#define HAVE_SYS_SOCKET_H 1
#define HAVE_NETINET_IN_H 1
#define HAVE_NETINET_TCP_H 1
#define HAVE_ARPA_INET_H 1
#define HAVE_NETDB_H 1
#define HAVE_SYS_UIO_H 1
#define HAVE_SYS_FCNTL_H 1
#define HAVE_SYS_IOCTL_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_TIME_H 1
#define HAVE_STDINT_H 1
#define HAVE_STRINGS_H 1
#define HAVE_ERRNO_H 1
#define HAVE_DLFCN_H 1
#define HAVE_SOCKADDR_STORAGE 1
#define HAVE_LINGER 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_INTTYPES_H 1
X
SRC=$(sed -n '/set(SMB2_CORE_SOURCES/,/)/p' $V/lib/CMakeLists.txt | tr -d '()' | tr -s ' \n' '\n' | grep '\.c$')
FLAGS="-O2 -D_GNU_SOURCE -D_U_=__attribute__((unused)) -DHAVE_CONFIG_H -include stddef.h -I$O/inc -I$V/include -I$V/include/smb2 -I$V/lib -w"
for f in $SRC; do gcc $FLAGS -c $V/lib/$f -o $O/smb2/${f%.c}.o; done
ar rcs $O/libsmb2.a $O/smb2/*.o
echo "libsmb2: $(echo $SRC | wc -w) sources"
N=host-app/software/netshare
g++ -std=c++14 -O2 -Wall -Wno-unused -DNS_HAVE_SMB -I$N -I$V/include -pthread -o /out/ns_cli tests/netshare/ns_cli.cc $N/netshare.cc $N/netshare_posix.cc $N/nfs3.cc $N/ns_sock.cc $N/smb2_backend.cc $O/libsmb2.a
g++ -std=c++14 -O1 -g -Wall -Wno-unused -I$N -pthread -o /out/test_netshare tests/netshare/test_netshare.cc $N/netshare.cc $N/netshare_posix.cc
ls -la /out
