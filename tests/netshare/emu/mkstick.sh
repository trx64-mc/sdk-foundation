#!/bin/sh
# the files the scenarios put on the emulated USB stick (STICKSRC): stick1 for D2, stick2 for M (random bytes; the emulator checks what is copied by SHA-256)
set -e
d=${1:-.}
mkdir -p $d/stick1 $d/stick2
head -c 1200000 /dev/urandom > $d/stick1/up.bin
head -c 300000 /dev/urandom > $d/stick1/up2.bin
for i in 1 2 3; do head -c 1500000 /dev/urandom > $d/stick2/m$i.bin; done
