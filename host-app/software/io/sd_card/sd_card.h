#ifndef SD_H
#define SD_H

#include <stdint.h>
#include "blockdev.h" // base class definition
#include "sdio.h"

#ifdef OS
#include "FreeRTOS.h"
#include "semphr.h"
#endif

#define CMDGETSTATUS 13
#define CMDSETBLKLEN 16
#define	CMDREAD      17
#define	CMDWRITE     24
#define	CMDREADCSD    9
#define CMDSTOP      12
#define CMDMULTIREAD 18 /* T322 */
#define CMDWRITTEN   22 /* ACMD22: the number of blocks the card wrote well */
#define CMDMULTIWRITE 25
#define	CMDREADCID   10
#define CMDCRCONOFF  59
#define CMDAPPCMD    55
#define CMDREADOCR   58

#define SD_SECTOR_SIZE 512
#define SD_READ_RETRIES 3 /* a block (or CID/CSD) whose data CRC or read failed is read again this many times */
#define SD_WRITE_RETRIES 2 /* a block the card refused (data response not "accepted") is sent again this many times */
#define SD_MULTI_MIN 2 /* from this many sectors on, one CMD18 / CMD25 */
#define SD_MAX_MULTI_ABORTS 3 /* multi-block transfers of one read / write call that may end early before the rest goes one block at a time */
#define SD_STATS_MIN_SECTORS 32 /* a transfer this large is "large" for sd_stats.last_* */
#define SD_CMD_RETRIES 2 /* a command the card refused with a CRC error (R1 bit 3: it was not carried out) is sent again this many times */
#define SD_ABORT_BUDGET_MS 4000 /* a call whose multi-block transfers ended early and took this long (card time) goes on one block at a time: no more aborts of seconds each */
#define SD_RETRY_MS 3000 /* the card manager starts a card in e_device_error again after this long, as long as the card is in */
#define SD_BOUNCE_SECTORS 8 /* T322 D3: the aligned buffer in the DDR2 that the engine uses for a caller's buffer it cannot reach (not 4-aligned, not below 64 MiB) */
#define SD_ENG_MAX_BLOCKS 128 /* one run of the engine on a buffer it reaches directly: 64 KiB, 21 ms at 25 MHz */
#define SD_ENG_PROBE_TOKEN_MS 100 /* the start token of a test read of the sample point search */
#define SD_ENG_STEPDOWN_CRC 3 /* CRC faults of the engine in one session after which the rest of it runs at 12.5 MHz */
#define SD_STATS_TEXT_MAX 832 /* the longest line sd_stats_text writes with every counter at its largest, and the buffer of the bug report (hostreport_live) */
#define SD_STA_LOCKED 0x80 /* init(): the lock of the card was not free in 10 s: nothing was done to the card, STA_NOINIT is not the card's verdict */

/* How a multi-block transfer ended (SdCard::read_multi / write_multi) */
enum { M_OK = 0, M_REFUSED, M_CRC, M_TIMEOUT, M_TOKEN, M_NOMEDIA, M_RESP, M_BUSY, M_STATUS, M_RANGE, M_ENGINE };

#define SD_ERR_RANGE 0xFA /* SdCard::read_once: refused by the gate (not a token of a card) */
#define SD_ERR_BUSY  0xF9
#define ENTER_RANGE 1 /* SdCard::enter: the command would leave the call's sectors or buffer */
#define ENTER_BUSY  2 /* the card is still busy from before and did not become ready in SD_BUSY_MS */

class SdLock;

class SdCard : public BlockDevice
{
    friend class SdLock;
    int     sd_type;
    bool    sdhc;
    bool    initialized;
#ifdef OS
    SemaphoreHandle_t mutex;
#endif
    /* Private functions */

    uint8_t    Resp8b(void);
    uint16_t   Resp16b(void);
    void    Resp8bError(uint8_t value);
    DRESULT verify(const uint8_t* buf, uint32_t address );
    DRESULT get_drive_size(uint32_t* drive_size);
    DSTATUS init_card(void);
    uint8_t read_once(uint8_t *buf, uint32_t address);
    DRESULT read_single(uint8_t *buf, uint32_t address);
    DRESULT write_single(const uint8_t *buf, uint32_t address);
    uint8_t read_multi(uint8_t *buf, uint32_t address, int sectors, int *done);
    uint8_t write_multi(const uint8_t *buf, uint32_t address, int sectors, int *done);
    bool    written_blocks(uint32_t *n);
    void    recover(void);
    int     enter(const uint8_t *p, uint32_t sector, int n); /* the gate of every command that moves data: 0, or ENTER_RANGE / ENTER_BUSY */
    bool    settle(bool force);
    bool    span_ok(uint32_t address, int sectors);
    const uint8_t *call_ptr;  /* the buffer, the first sector and the count of the read() / write() call that is running: nothing outside leaves or reaches the card */
    uint32_t call_first;
    int      call_count;
    bool    rd_data_stage;    /* read_once: the command was taken (R1 0), what failed is the data block (a token, a CRC), not the command */
    bool    busy_unknown;     /* a wait for the end of busy ran out: the card may still be programming; no command goes to it until it reads ready */
    bool    open_read;        /* CMD12 of a multi-block read was refused twice: the card may still stream, no command goes to it until CMD12 was carried out (settle) */
    bool    open_write;       /* a CMD25 transfer was not closed (busy gave up): the card waits for a stop token or CMD12 before it takes another command */
    bool    crc7_hw;          /* the gateware computes a right CRC7 (sdio_crc7_selftest, read at init) */
    void    note_transfer(int sectors, uint32_t t0, bool write);
    bool    dead;             /* recover() could not bring the card back: no more commands until init() */
    bool    use_multi;        /* false: every sector its own CMD17 / CMD24, as before T322 (a test and the fallback of last resort) */
    bool    write_crc;        /* CMD59 is on in the card: real CRC16 in written blocks, checked by the card, and the CRC7 of every command; off: 0xFFFF, the card ignores it */
    bool    write_crc_want;   /* CMD59 is asked for at init when the gateware's CRC7 works (default true); false: never */
    bool    multi_read_ok, multi_write_ok; /* cleared when the card refuses the command, set again by init */
    bool    read_register(uint8_t cmd, const char *name, uint8_t *iob);
    uint8_t command(uint8_t cmd, uint16_t px, uint16_t py); /* the command and its R1; sent again (SD_CMD_RETRIES) when the card refused it with a CRC error */
    uint8_t stop_card(void);  /* CMD12 as the callers need it: sent again once when the card did not carry it out, never a third time, never again to a busy card */
    bool    abort_leftover(void); /* before CMD0: a card left in a multi-block read or write by a restart is closed (CMD12, stop token, end of busy); false: still busy after it */
    bool    probe_crc(void);  /* after CMD59: does the card accept our CRC7? (CMD13) */
    bool    crc_probe_failed; /* the probe said no for this card: init() does not ask for CMD59 again */
    /* T322 D3: the streaming block */
    bool    eng_present;      /* 0x1C read 0xA6 after the last init: the block is here */
    bool    eng_on;           /* a sample point works: reads and writes go through the engine */
    bool    eng_call_off;     /* the block refused a run (fault 8): the rest of this call goes byte by byte */
    bool    eng_stepdown_due; /* SD_ENG_STEPDOWN_CRC CRC faults at 25 MHz: the end of the call steps down to 12.5 MHz */
    int     eng_div;          /* the divider of the engine's clock: 1 = 25 MHz, 3 = 12.5 MHz */
    int     eng_crc_faults;
    bool    eng_usable(void) { return eng_on && !eng_call_off; }
    bool    eng_probe(uint8_t smp, int div);
    void    eng_search(void);
    void    eng_stepdown(void);
    bool    eng_read(uint8_t *buf, int n, SdEngine *e);
    bool    eng_write(const uint8_t *buf, int n, SdEngine *e);
    void    eng_account(const SdEngine &e, bool bounced);
    void    eng_resync(void);
    void    eng_fill_block(void);
    void    eng_off(const char *why);

public: /* block device api */
    SdCard();
    ~SdCard();

    DSTATUS init(void);
    DSTATUS status(void);
    DRESULT read(uint8_t *, uint32_t, int);
    DRESULT write(const uint8_t *, uint32_t, int);
    DRESULT ioctl(uint8_t, void *);

    void    set_multi_block(bool on) { use_multi = on; }
    void    set_write_crc(bool on) { write_crc_want = on; } /* takes effect with the next init(); true costs the CRC16 of every written block, and needs a gateware that computes the CRC7 */
    bool    write_crc_on(void) { return write_crc; }
    bool    is_dead(void) { return dead; } /* recover() could not bring the card back: the card manager starts it again (init) */
};

/* The counters of sd_stats as one line (start log, bug report); the length written, as snprintf */
int sd_stats_text(char *out, int cap);

/* T322 D3 (review finding 2): the memory gets another owner (the jump to an application, a core start, IPROG, the hand-over): a running engine must be over first. Takes the lock of the card
   (a call that is running ends), then ABORT until STATUS bit 0 = 0, at most SDIO_ENG_ABORT_MS. Nothing happens on old hardware. */
void sd_engine_quiesce(void);

#endif
