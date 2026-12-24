# netdrives.u2a (T352 D1): both back ends of the network drives - the NFSv3 client (netshare/nfs3.cc), the SMB2/3 back end (netshare/smb2_backend.cc) and libsmb2 7.0.0
# (vendor/libsmb2, LGPL-2.1-or-later) - out of the host application and the core applications, whose flash slots they do not fit. One file on the flash drive beside
# registry.u2a (/Flash/trx/netdrives.u2a): the base loads it when the first network drive is used and gives it back when none is (coreapp/src/netlib.cc). It needs the
# base only; what only the host has - the heap, the clock, the random generator, lwIP's sockets - comes in the table NdHost (netshare/netlib.h). Built by ci/trxapps.sh
# like registry.u2a (make -C apps/netdrives netdrives.u2a); see app/lib/app.mk.
APP_NAME = netdrives
APP_VERSION = 1.0
APP_RES = transient
APP_NEEDS = base>=4.0
SMBV = ../../vendor/libsmb2
SMB_SRCS = $(shell sed -n '/set(SMB2_CORE_SOURCES/,/)/p' $(SMBV)/lib/CMakeLists.txt | tr -d '()' | tr -s ' \n' '\n' | grep '\.c$$' | grep -v 'aes-armv8\|aes_apple\|krb5\|ps2\|xbox\|ps3\|ps4\|dreamcast\|3ds\|wii\|amiga')
APP_CSRCS = $(SMB_SRCS)
APP_CCSRCS = src/ndapp.cc src/ndlibc.cc src/ndsock.cc nfs3.cc smb2_backend.cc ns_sock.cc
LWSW = ../../host-app/software
APP_INC = -Isrc -I../../coreapp/src -I$(LWSW)/netshare -I$(SMBV)/include -I$(SMBV)/include/smb2 -I$(SMBV)/lib -I$(LWSW)/lwip/src/include -I$(LWSW)/network/config -I$(LWSW)/network \
          -I$(LWSW)/FreeRTOS/Source/include -I$(LWSW)/FreeRTOS/Source/portable/risc-v -I$(LWSW)/system -DNS_LIB -DPICO_PLATFORM -DHAVE_CONFIG_H '-D_U_=__attribute__((unused))' \
          -DHAVE_ERRNO_H=1 -DHAVE_LINGER=1 -DNEED_POLL
vpath %.c $(SMBV)/lib
vpath %.cc ../../host-app/software/netshare
include ../../app/lib/app.mk
