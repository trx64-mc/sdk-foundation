#!/bin/sh
# T352: size of the netshare core, the NFS client and the SMB back end for rv32im (-Os, as the applications), in the build image; /s is the source tree.
cd /s; N=host-app/software/netshare
for f in netshare nfs3; do
  riscv32-unknown-elf-g++ -march=rv32im -mabi=ilp32 -Os -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti -std=c++14 -w -I$N -c $N/$f.cc -o /tmp/$f.o || echo "FAILED $f"
done
riscv32-unknown-elf-g++ -march=rv32im -mabi=ilp32 -Os -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti -std=c++14 -w -I$N -Ivendor/libsmb2/include -include stdint.h -include time.h -c $N/smb2_backend.cc -o /tmp/smb2_backend.o 2>&1 | head -3
riscv32-unknown-elf-size /tmp/netshare.o /tmp/nfs3.o /tmp/smb2_backend.o
