#ifndef SDIO_H
#define SDIO_H

#include "integer.h"
#include "iomap.h"

#ifndef SDIO_EXTERNAL_REGS /* a native test supplies its own register objects */
#define SDIO_DATA     *((volatile uint8_t *)(SDCARD_BASE + 0x00))
#define SDIO_DATA_32  *((volatile uint32_t*)(SDCARD_BASE + 0x00))
#define SDIO_SPEED    *((volatile uint8_t *)(SDCARD_BASE + 0x04))
#define SDIO_CTRL     *((volatile uint8_t *)(SDCARD_BASE + 0x08))
#define SDIO_CRC      *((volatile uint8_t *)(SDCARD_BASE + 0x0C))
#define SDIO_SWITCH   *((volatile uint8_t *)(SDCARD_BASE + 0x08))
#define SDIO_REG8(off) (*((volatile uint8_t *)(SDCARD_BASE + (off)))) /* T322 D3: the registers of the streaming block above 0x10 */
#endif

#define SDIO_CAP_IOB  0x80 /* SDIO_CTRL bit 7: the gateware's SD block has IOB flops and a constrained MISO sample (T149); 0 in Gideon's block */
#define SDIO_ERR_CRC  0xFD /* sdio_read_block: data CRC16 mismatch (not a card token) */

#define SDIO_ERR_NORESP 0xFF /* sdio_stop_transmission: no R1 within 8 bytes after the stuff byte, the line idle */
#define SDIO_ERR_BUSY   0xFC /* sdio_stop_transmission: the card stayed busy */
#define SDIO_ERR_STRAY  0xFB /* sdio_stop_transmission: the line was not idle after the busy: the card still sends (R1 and busy cannot be told from data by value) */
#define SDIO_ERR_REFUSED 0xF8 /* sdio_stop_transmission: R1 with the CRC bit, or the illegal-command bit and a line that is not idle: the card did not carry CMD12 out (it may still be streaming): send it again */
#define SDIO_RESP_ACCEPTED 0x05 /* sdio_write_data: data response "data accepted" (0x0B CRC error, 0x0D write error) */
#define SDIO_CMD_STOP   12
/* Every wait of the driver is real time, read from the ITU's millisecond timer (getMsTimer: the hardware, no scheduler or tick needed, 16 bits). The SD
   specification allows a card 100 ms to read and 250 ms to program a block (SDHC / SDXC, 4.6.2); an SDXC card may be busy for 500 ms, so
   the limits are a multiple of it and the same at 12.5 and at 25 MHz. A wait that runs out is a give-up, never a reason to reset the card. */
#define SD_BUSY_MS  1000 /* a block's programming, the end of a multi-block write (after the stop token), the end of CMD12, CTRL_SYNC */
#define SD_TOKEN_MS  300 /* the start token of a block to read, of CID / CSD, of ACMD22 */

/* T322 D3: the streaming block (docs/specs/T322-sd-usb-throughput.md 5.9). Byte offsets from SDCARD_BASE. On Gideon's block (and T149's) every offset from 0x10 on
   aliases an old register, so nothing above 0x0F is touched before sdio_engine_present() has read 0x1C. */
#define SDIO_E_CMD     0x10 /* W: bit0 start, bit1 direction (1 = memory to card), bit2 abort; R: STATUS [0] active [1] done [2] fault [3] DATA touched while active [7:4] fault code */
#define SDIO_E_ERRVAL  0x11
#define SDIO_E_SMP     0x14
#define SDIO_E_BLOCKS  0x18 /* 16 bit, low byte first */
#define SDIO_E_GOOD    0x1A /* 16 bit, low byte first */
#define SDIO_E_CAP     0x1C /* 0xA6: the block is here (the old block reads its CRC7 register there: always odd) */
#define SDIO_E_VERSION 0x1D
#define SDIO_E_FEATURES 0x1E
#define SDIO_E_ADDR    0x20 /* 32 bit, low byte first, 4-aligned, below 64 MiB */
#define SDIO_E_TOKEN_MS 0x24 /* 16 bit */
#define SDIO_E_BUSY_MS 0x26  /* 16 bit */
#define SDIO_CAP_ID    0xA6
#define SDIO_E_START   0x01
#define SDIO_E_WRITE   0x02
#define SDIO_E_ABORT   0x04
#define SDIO_ENG_ABORT_MS 140 /* the block waits up to 128 ms for an outstanding memory access after ABORT (fault 9 is the same wait): never give a buffer back before STATUS bit 0 = 0 */
#define SDIO_ENG_MAX_ADDR 0x04000000u /* the engine reaches the DDR2 below 64 MiB */

/* fault codes of STATUS[7:4] */
#define SDIO_F_NONE 0
#define SDIO_F_TOKEN 1   /* no start token within TOKEN_MS */
#define SDIO_F_ERRTOK 2  /* error token (ERRVAL) */
#define SDIO_F_CRC 3     /* CRC16 of a block read */
#define SDIO_F_RESP 4    /* data response other than accepted (ERRVAL = response & 0x1F) */
#define SDIO_F_BUSY 5    /* busy for more than BUSY_MS */
#define SDIO_F_GONE 6    /* card detect went high */
#define SDIO_F_ABORT 7
#define SDIO_F_REFUSED 8 /* BLOCKS 0, ADDR not aligned or beyond 64 MiB, SPEED 0, SSn not forced low */
#define SDIO_F_MEM 9     /* the memory did not answer for 128 ms */
#define SDIO_F_HUNG 0x0F /* not the block's: the driver's own watchdog gave up on an engine that did not end after ABORT */

#define SPI_FORCE_SS 0x01
#define SPI_LEVEL_SS 0x02

#define SD_CARD_DETECT  0x01
#define SD_CARD_PROTECT 0x02


int  sdio_sense(void);
void sdio_init(void);
void sdio_send_command(uint8_t, uint16_t, uint16_t);
void sdio_set_speed(int);
int  sdio_set_rw_speed(int safe, int iob); /* writes the divider for after card init: iob if SDIO_CAP_IOB reads 1, else safe; returns it */
uint8_t sdio_read_block(uint8_t *);
uint16_t sdio_crc16(const uint8_t *, int);
extern uint32_t sdio_crc_errors;  /* data CRC mismatches seen (blocks, CID, CSD) */
extern uint32_t sdio_crc_giveups; /* reads that failed after all retries */

/* T322: multi-block transfers. SSn is held low from sdio_hold_ss(true) to sdio_hold_ss(false); a byte of the card's answer is read with SDIO_DATA. */
void    sdio_hold_ss(bool hold);
uint8_t sdio_wait_token(int ms);                                        /* first byte that is not 0xFF, or 0xFF after `ms` milliseconds */
bool    sdio_wait_ready(int ms);                                        /* the card is not busy (reads 0xFF) within `ms` milliseconds */
bool    sdio_crc7_selftest(void);                                       /* true if SDIO_CRC returns the right CRC7 of a command (the gateware computes it); SSn is held high, no card sees a byte */
uint8_t sdio_read_data(uint8_t *buf);                                   /* 512 bytes and CRC16 after the start token: 0 or SDIO_ERR_CRC */
uint8_t sdio_write_data(const uint8_t *buf, uint8_t token, bool with_crc); /* token, 512 bytes, CRC16, returns the data response & 0x1F */
uint8_t sdio_stop_transmission(int busy_ms);                            /* CMD12: stuff byte, R1, busy, idle line; 0 = done, 1..0x7F the card's R1 error bits (not 0x08, and not 0x04 with a busy line: SDIO_ERR_REFUSED), else SDIO_ERR_* */

/* T322 D3: the stream engine. Each call is one run of `blocks` sectors (1 .. 65535) at the byte address `addr` of the DDR2, SSn held low, the command and its R1 already
   done. The result: fault code (0 = all blocks), ERRVAL, the blocks completed (GOOD), STATUS bit 3 (a DATA access while it ran). Sleeps (vTaskDelay) while a long transfer
   runs and polls a short one. */
struct SdEngine {
    uint8_t  fault;      /* SDIO_F_* */
    uint8_t  errval;
    uint16_t good;
    bool     collide;    /* the DATA register was touched while the engine ran (ignored by the hardware) */
};
bool sdio_card_gone(void);                            /* the card detect line says "no card" in every look over a few ms (a glitch is no removal); one look that says "card" ends it at once */
bool sdio_engine_stop(void);                          /* ABORT until STATUS bit 0 = 0 (at most SDIO_ENG_ABORT_MS); false: still active. Before the memory gets another owner. */
bool sdio_engine_present(void);                       /* 0x1C reads 0xA6: the streaming block, not an old one */
void sdio_set_smp(uint8_t k);                         /* MISO sample point 0..3; the first write also sets bit 7 of CTRL */
bool sdio_dma_addr(const void *p, int len, uint32_t *addr); /* true: the engine can use p as it is (4-aligned, DDR2 below 64 MiB) */
void sdio_engine_run(bool write, uint32_t addr, unsigned blocks, int token_ms, int busy_ms, SdEngine *r);

/* T322: what the start log and the bug report show. Plain counters, never reset. */
struct SdStats {
    uint32_t sectors_read, sectors_written;
    uint32_t commands;             /* every command sent to the card, CMD55 of an ACMD included */
    uint32_t multi_reads, multi_writes;   /* CMD18 / CMD25 transfers that were started */
    uint32_t fallbacks;            /* a multi-block transfer that ended early or was refused and went on one block at a time */
    uint32_t write_errors;         /* data responses other than "accepted", busy timeouts of a block, CMD13 errors */
    uint32_t recoveries;           /* the card did not answer CMD12 (idle line) and was reset (init) */
    uint32_t range_errors;         /* a command refused before it reached the card: the sectors or the buffer were not inside the call */
    uint32_t stop_errors;          /* CMD12 answered with error bits in R1, or the line was not idle after it */
    uint32_t busy_giveups;         /* a wait for the end of busy ran out: the card is left alone until it is ready */
    uint32_t cmd_retries;          /* a command the card refused with a CRC error (R1 bit 3) and that was sent again */
    uint32_t last_bytes, last_ms, last_write; /* the last transfer of at least SD_STATS_MIN_SECTORS sectors */
    /* T322 D3: the streaming engine */
    uint32_t eng_xfers, eng_blocks;   /* engine runs started, blocks they completed */
    uint32_t eng_bounced;             /* runs that went through the bounce buffer (a buffer that was not aligned or not in the DDR2) */
    uint32_t eng_fault[10];           /* runs that ended with fault code 1..9 ([0]: the driver's watchdog) */
    uint32_t eng_collisions;          /* runs in which the DATA register was touched */
    uint32_t eng_stepdowns;           /* a run of CRC errors took the session from 25 to 12.5 MHz */
    uint32_t eng_refused_fallbacks;   /* a run the block refused (fault 8): the rest of the call went byte by byte */
    uint8_t  eng_mode;                /* 0 no streaming block, 1 engine at 25 MHz, 2 engine at 12.5 MHz, 3 block present but no sample point works: byte mode, 4 engine switched off after a fault */
    uint8_t  eng_smp, eng_map25, eng_map12; /* the sample point in use; bit k = the CRC16-checked test read worked with point k (0xFF = not tried) */
};
extern SdStats sd_stats;

#endif
