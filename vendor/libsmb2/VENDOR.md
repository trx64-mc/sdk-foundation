# libsmb2 (Ronnie Sahlberg), vendored for T352 network drives

Source: https://github.com/sahlberg/libsmb2, tag `libsmb2-7.0.0` (2026-11-19), commit `62a861a043fadb69ee375464efb17e94099f8f76`. Taken with `git archive` of `lib`, `include`, `COPYING`,
`LICENCE-LGPL-2.1.txt`, `README`; the platform ports we never build are left out (`lib/ps2`, `lib/Makefile.PS3_PPU`, `lib/Makefile.AMIGA*`, `lib/aes-armv8.c`, `include/xbox*`,
`include/ps3`, `include/amiga_os`, `include/apple`); `libdcerpc/` and `examples/` are not taken. Digest of the kept `lib` and `include` files (sha256 of the sorted per-file digests, first 16): `9b5cd776122a4f39`.

Licence: LGPL-2.1-or-later for `lib/` and `include/` (every `.c` and `.h` of ours but the ones below carries "any later version"; checked 2026-12-22). Not LGPL:
`lib/md5.c`, `md5.h`, `aes_reference.c`, `aes_reference.h`, `include/portable-endian.h` (public domain); `lib/md4c.c`, `md4.h` (RSA Data Security MD4 licence, the notice "derived from the RSA Data
Security, Inc. MD4 Message-Digest Algorithm" has to stay in the documentation of a build that contains it: it is in LICENSING.md); `lib/sha1.c`, `sha224-256.c`, `sha384-512.c`, `sha.h`,
`sha-private.h`, `usha.c`, `hmac.c`, `hmac-md5.c`, `hmac-md5.h` (RFC 6234 and RFC 2104 reference code, no licence header in the files); `include/smb2/smb2-ioctl.h` (permission notice in the file),
`include/asprintf.h`. The combined work is GPL-3.0: LGPL-2.1 section 3 and "or later" allow it, the source of the library is this directory.

Our patches: one (T352 F6): `lib/libsmb2.c` `decode_dirents` stops a listing after 20,000 entries ("Too many entries in the folder.", -ENOMEM) and `include/libsmb2-private.h` has the counter `nentries` in `struct smb2dir`; everything else is as taken, so the digest above is the digest of the tag before this patch. Our code that calls it is `host-app/software/netshare/smb2_backend.cc`.
Build: no CMake; `tests/netshare/build_linux.sh` (Linux x86) lists the sources the way `lib/CMakeLists.txt` does (`SMB2_CORE_SOURCES`, without krb5); for lwIP the compat block of `lib/compat.h` is `PICO_PLATFORM`.
