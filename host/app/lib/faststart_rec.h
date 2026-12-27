/* T290: the fast-start record, the one place the host application (faststart.cc, flashfw.cc) and the boot ROM (host/bootrom/bootrom.c)
   agree on. Plain C and macros only: the boot ROM includes this file. A start of a large core (a stock firmware or one of ours) that needs no file system: the
   boot ROM reads the record at FSR_ADDR, copies the staged application from the flash drive into DDR2, writes the hand-over page and
   the clock synthesizer bytes and issues IPROG to the bitstream copy (docs/specs/done/T290-stock-fast-start.md).

   Place: the second half of the guard record's sector (fw_reg().record_addr, flashfw.h: 0x21F000 on a 50T, 0x3BF000 on a 100T). The guard's record is the 16 bytes at
   the sector's start; the boot ROM, hostrecovery and fw_read_record read nothing behind the first page. The guard writer
   (fw_write_record) erases the whole sector and with it this record; nothing writes it back: the next start of a large core
   writes a new one-shot (legacy_fast_oneshot). fw_write_faststart erases the sector too and writes the guard record back.

   Layout, little endian, 64 bytes of header then the hand-over bytes:
     +0   magic FSR_MAGIC
     +4   u8 version (FSR_VERSION), u8 kind (FSR_PERSISTENT / FSR_ONESHOT), u8 flags (FSR_F_CLOCKS), u8 0
     +8   bitstream copy: flash address (WBSTAR)
     +12  bitstream copy: length (information)
     +16  application file: flash address
     +20  application file: length, a multiple of 128 (the staged image: padded and permuted under the address map)
     +24  application destination in DDR2 (also its entry: the boot ROM's jump word)
     +28  hand-over bytes that follow the header, a multiple of 128, at most FSR_HAND_MAX; the rest of the 4 KiB page is zero
     +32  clock synthesizer 1: I2C channel (0 HDMI, 1 1V8), +33 the same for synthesizer 2, +34/+35 0
     +36  clock synthesizer 1: 8 bytes written to register 0x14 of device 0xC8; +44 the same for synthesizer 2
     +52  0 (reserved, covered by the CRC)
     +56  used: 0xFFFFFFFF = armed. A one-shot is marked used by programming it to 0 (no erase). NOT covered by the CRC
     +60  CRC-32 (zlib) over bytes [0, 56) and the hand-over bytes
     +64  hand-over bytes */
#ifndef HOST_FASTSTART_REC_H
#define HOST_FASTSTART_REC_H

#define FSR_REC_OFF     0x800u          /* the record lies this far into the guard's sector (second half); the sector depends on the FPGA part: flashfw.h FSR_SECTOR, the boot ROM's appl_addr */
#define FSR_MAGIC       0x46585254u     /* "TRXF" in flash order */
#define FSR_VERSION     1u
#define FSR_PERSISTENT  1u              /* D9: refused by the boot ROM (normal start), written by no host, cleared by direct_phase (hostui.cc) */
#define FSR_ONESHOT     2u              /* the next power-on only, then it is used (every start of a large core, T297 D8) */
#define FSR_F_CLOCKS    1u              /* the clock bytes are valid */
#define FSR_HDR         64u
#define FSR_HAND_MAX    1024u
#define FSR_MAX         (FSR_HDR + FSR_HAND_MAX)
#define FSR_OFF_USED    56u
#define FSR_OFF_CRC     60u
#define FSR_CRC_HDR     56u             /* header bytes under the CRC */
#define FSR_APP_MAX     0x00400000u     /* the largest staged application (coreboot.h STAGE_APP_MAX) */
#define FSR_APP_DEST_MIN 0x00030000u    /* an application lands above the boot ROM's scratch */
#define FSR_DDR_APP_END 0x03000000u     /* the application must end below the staging areas */
#define FSR_FLASH_END   0x00FE8000u     /* the flash drive ends here on both parts (the config sectors follow); where it starts depends on the part: flashfw.h FSR_FLASH_MIN, the boot ROM's own */

#endif
