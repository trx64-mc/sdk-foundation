/*
 *   1541 Ultimate - The Storage Solution for your Commodore computer.
 *   Copyright (C) 2009  Gideon Zweijtzer - Gideon's Logic Architectures
 *
 *   This program is free software: you can redistribute it and/or modify
 *   it under the terms of the GNU General Public License as published by
 *   the Free Software Foundation, either version 3 of the License, or
 *   (at your option) any later version.
 *
 *   This program is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *   GNU General Public License for more details.
 *
 *   You should have received a copy of the GNU General Public License
 *   along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 *   Abstract:
 *	 Functions directly handling the SD-Card SPI interface.
 */
//#include "manifest.h"
#include <stdio.h>
#include <string.h>
#include "integer.h"
#include "sd_card.h"
#include "board_info.h"

extern "C" {
    #include "itu.h"
    #include "small_printf.h"
}
#ifdef OS
#include "task.h"
#endif


#define TXT printf
#define DBG(x) x

/* SPI rate divider written to SDIO_SPEED after card init: SCK = CLOCK_FREQ / (2 * (RW_SPEED + 1)).
   RW_SPEED: 3 = 12.5 MHz at 100 MHz, for the host gateware and the DFX cores (the SD pins have no IOB flop and no timing
   constraint, MISO is sampled in the cycle that raises SCK; T139: 25 MHz gave wrong bytes after T133's floorplan).
   RW_SPEED_IOB: 1 = 25 MHz, only where the gateware reports the T149 block (SDIO_CAP_IOB in the control register, read by
   sdio_set_rw_speed): the flat builds of amiga1200 and zxnext, which have IOB flops on the SD pins and constrain them. */
#if CLOCK_FREQ > 50000000
#define RW_SPEED      3
#define RW_SPEED_IOB  1
#else
#define RW_SPEED      0
#define RW_SPEED_IOB  0
#endif


/* The clock of the transfer counters (T322): milliseconds, in the RTOS the tick (5 ms at 200 Hz, fine for a transfer of 32 sectors and more).
   A native test supplies its own. */
#ifndef SD_CLOCK_MS
#ifdef OS
#define SD_CLOCK_MS() ((uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS)
#else
#define SD_CLOCK_MS() 0u
#endif
#endif

/* One user of the card at a time (T322): a transfer of many sectors does not hold the interrupts for its whole length (each block has its
   own critical section), so another task's command must not get between two blocks, nor the card manager's init, nor a CID / CSD read.
   Before the scheduler runs there is no other task and nothing to take. */
class SdLock
{
    SdCard *c;
    bool taken;
public:
    bool ok;
    SdLock(SdCard *card) : c(card), taken(false), ok(true)
    {
#ifdef SD_LOCK_BUSY /* a native test: the lock is held by someone else while this is true */
        if (SD_LOCK_BUSY) {
            ok = false;
            printf("SdCard busy for 10 s.\n");
        }
#endif
#ifdef OS
        if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
            ok = (xSemaphoreTake(c->mutex, 10000 / portTICK_PERIOD_MS) == pdTRUE);
            taken = ok;
            if (!ok)
                printf("SdCard busy for 10 s.\n");
        }
#endif
    }
    ~SdLock()
    {
#ifdef OS
        if (taken)
            xSemaphoreGive(c->mutex);
#endif
    }
};

static SdCard *sd_first = 0; /* the card of the host (the one the quiesce below waits for) */

/* Constructor */
SdCard :: SdCard(void) : BlockDevice()
{
    if(!sd_first)
        sd_first = this;
    sdhc = false;
    sd_type = 0;
    initialized = false;
    use_multi = true;
    write_crc = false;
    write_crc_want = true;
    crc7_hw = false;
    busy_unknown = false; rd_data_stage = false;
    open_write = false;
    open_read = false;
    call_ptr = 0;
    call_first = 0;
    call_count = 0;
    dead = false;
    crc_probe_failed = false;
    eng_present = eng_on = eng_call_off = eng_stepdown_due = false;
    eng_div = RW_SPEED;
    eng_crc_faults = 0;
    multi_read_ok = multi_write_ok = true;
#ifdef OS
    mutex = xSemaphoreCreateMutex();
#endif
}

/* Destructor */
SdCard :: ~SdCard(void)
{
    if(sd_first == this)
        sd_first = 0;
    printf("** DESTRUCTING SDCARD BLOCKDEVICE **\n");
#ifdef OS
	vSemaphoreDelete(mutex);
#endif
}

DSTATUS SdCard :: status(void)
{
    int sense = sdio_sense();
    uint8_t status = 0;
    if(!(sense & SD_CARD_DETECT))
        status |= STA_NODISK;
    else if (sense & SD_CARD_PROTECT)
        status |= STA_PROTECT;

    if(!initialized) {
		printf("SdCard not initialized.. %p\n", this);
		status |= STA_NOINIT;
	}
    return status;        
}        

/*
-------------------------------------------------------------------------------
							init
							====
  Abstract:
	Intialize the SD-Card. This function should be called after an insertion
	event.

  Return:
	0:		No errors
	other:	Function specific error
-------------------------------------------------------------------------------
*/
DSTATUS SdCard :: init(void)
{
	SdLock lk(this);
	if (!lk.ok)
		return STA_NOINIT | SD_STA_LOCKED; /* the lock was busy for 10 s: the card was not looked at, the caller asks again */
	crc_probe_failed = false; /* a card that is inserted again may be another card */
	return init_card();
}

DSTATUS SdCard :: init_card(void)
{
	int i;
	uint8_t resp;
	

    sdhc = false;
    sd_type = 0;
    initialized = false;
    dead = false;
    open_write = false;
    open_read = false;
    busy_unknown = false; /* init is a new start of the card (CMD0 below), what it was busy with is gone */
    multi_read_ok = multi_write_ok = true; /* a new card may know what the last one did not */

//    if(!(sdio_sense() & SD_CARD_DETECT))
//        return STA_NODISK;

    eng_present = sdio_engine_present();
    if (eng_present && !sdio_engine_stop()) /* another application may have left the engine running: SPEED / CTRL / SMP are dropped while it runs (spec 5.9), so it is stopped first */
        printf("[sd] the engine of an earlier run did not stop\n");
    sdio_init(); // force SPI mode
    crc7_hw = sdio_crc7_selftest(); // does the gateware compute the CRC7 of a command? (SSn high, no card sees it)
    /* T322 D3: the one read that tells the streaming block from the old ones; nothing else above 0x0F is touched without it. Bit 7 of the control register says "25 MHz is fine" on
       T149's block and, once the sample point was written, on this one: a start after an earlier one (a card put in again) must not take that for the card's own test, so the
       byte mode of the start runs at 12.5 MHz with the default sample point, and eng_search() has the last word. */
    sd_stats.eng_mode = 0; sd_stats.eng_smp = 1; sd_stats.eng_map25 = sd_stats.eng_map12 = 0xFF;
    eng_on = eng_call_off = eng_stepdown_due = false;
    eng_crc_faults = 0;
    eng_div = RW_SPEED;
    if (eng_present)
        sdio_set_smp(1);

	sdio_set_speed(200); // slllooooowww
	if (!abort_leftover()) {
		printf("[sd] the card is still busy from before: not started\n");
		return STA_NOINIT;
	}

//    printf("Reset card...");
	/* Try to send reset command up to 100 times */
	i=100;
	do {
		sdio_send_command(0, 0, 0);
		resp=Resp8b();
//		printf("%02x ", resp);
	}
	while(resp!=1 && i--);
	
//    printf("Tried %d times. %02x\n", 100-i, resp);

	if(resp!=1){
		if(resp==0xff){
			return STA_NOINIT;
		}
		else{
			Resp8bError(resp);
			return STA_NOINIT;
		}
	}

    sdio_send_command(8, 0, 0x01AA);
    resp = Resp8b();
//    printf("Response to cmd 8 = %02x.\n", resp);
    if(resp & 0x04) {
        printf("SD V1.x\n");
        sd_type = 1;
    } else {
        printf("SD V2.00\n");
        resp = SDIO_DATA;
//        printf("Cmd Version: %02x ", resp);
        SDIO_DATA = 0xff;
        resp = SDIO_DATA;
//        printf("Voltage: %02x\n", resp);
        resp = SDIO_DATA;
        if(resp != 0xAA) {
            return STA_NOINIT; // unusable card
        }
        sd_type = 2;
    }
        
    //printf("Wait for card to initialize.\n\r");
	/* Wait till card is ready initialising (returns 0 on CMD1) */
	/* Try up to 32000 times. */
	i=32000;
	do{
        sdio_send_command(CMDAPPCMD, 0, 0);
        resp=Resp8b();
        sdio_send_command(41, 0x4000, 0);
		
		resp=Resp8b();
		if((resp!=0)&&(resp!=1))
			Resp8bError(resp);
	}
	while(resp==1 && i--);
	
    //printf("Waiting for %d. %02x\n", 32000-i, resp);

	if(resp!=0){
//		Resp8bError(resp);
		return STA_NOINIT;
	}

    if(sd_type == 2) {
        sdio_send_command(CMDREADOCR, 0, 0);
        resp=Resp8b();
        Resp8bError(resp);
        resp = SDIO_DATA;
        SDIO_DATA = 0xff;
        SDIO_DATA = 0xff;
        SDIO_DATA = 0xff;
        if(resp & 0x40) {
            sdhc = true;
            printf("High capacity!\n");
        }
    }

	int rw_speed = RW_SPEED;
	if (eng_present)
		sdio_set_speed(RW_SPEED);
	else
		rw_speed = sdio_set_rw_speed(RW_SPEED, RW_SPEED_IOB);
#ifdef CLOCK_FREQ
	printf("SD read/write speed: divider %d, SCK %d kHz%s\n", rw_speed, (int)(board_clock_hz() / (2 * (rw_speed + 1)) / 1000), (rw_speed == RW_SPEED) ? "" : " (IOB gateware)");
#else
	printf("SD read/write speed: divider %d\n", rw_speed);
#endif

	write_crc = false;
	if (write_crc_want && !crc_probe_failed) { /* CMD59: the card checks the CRC16 of every block it is sent and the CRC7 of every command; only where the gateware computes a right CRC7 */
		if (!crc7_hw) {
			printf("[sd] the gateware does not compute the CRC7 of a command: blocks are written without CRC\n");
		} else {
			sdio_send_command(CMDCRCONOFF, 0, 1);
			resp = Resp8b();
			if (resp != 0) {
				printf("[sd] CMD59 refused (%02x): blocks are written without CRC\n", resp);
			} else {
				write_crc = true;
				if (!probe_crc()) { /* the card checks the CRC7 of every command now and does not take ours: a CMD0 (its CRC is the one of the specification) and the start again without */
					printf("[sd] the card does not accept the CRC7 of the gateware: started again without CRC\n");
					crc_probe_failed = true;
					write_crc = false;
					return init_card();
				}
			}
		}
	}

	eng_search(); /* T322 D3: is the streaming block here, and which sample point works; sets the speed of the session when it is */

	printf("Setting initialized to true.. %p\n", this);
    initialized = true;
/*
    error = sd_getDriveSize(&size);
    printf("error=%d. Size = %lu.\n", error, size);
*/
/*
    printf("Set Block Len.\n");
    sdio_send_command(CMDSETBLKLEN, 0, 512);
	resp=Resp8b();
    printf("error=%x\n", resp);
	Resp8bError(resp);

    printf("Get status.\n");
	sdio_send_command(CMDGETSTATUS, 0, 0);
	resp=Resp8b();
    printf("error=%x\n", resp);
	Resp8bError(resp);
*/	
	return 0;
}

/*
-------------------------------------------------------------------------------
							read
							====
  Abstract:
	Reads one or more sectors from the SD-Card

  Parameters
	address:	sector address to read from
	buf:		pointer to the buffer receiving the data to read

  Return:
	0:		no error
	other:	error
-------------------------------------------------------------------------------
*/
/* ****************************************************************************
 * WAIT ?? -- FIXME
 * CMDCMD
 * WAIT
 * CARD RESP
 * WAIT
 * DATA BLOCK IN
 * 		START BLOCK
 * 		DATA
 * 		CHKS (2B)
 */

/* A command and its R1. A card that checks the CRC7 (after CMD59) answers a command whose CRC is wrong with R1 bit 3 and does NOT carry it out: nothing was
   read, nothing written, nothing started, so the same command goes out again, SD_CMD_RETRIES times at most (a bit that flips on the cable, a noisy start of the
   clock). The count is in sd_stats (no message: the caller may be in a critical section). 0xFF = no answer, never retried. */
uint8_t SdCard :: command(uint8_t cmd, uint16_t px, uint16_t py)
{
	uint8_t r1;
	for(int tries = 0; ; tries++) {
		sdio_send_command(cmd, px, py);
		r1 = Resp8b();
		if (r1 == 0xFF || (r1 & 0x80) || !(r1 & 0x08) || tries >= SD_CMD_RETRIES)
			return r1;
		sd_stats.cmd_retries++;
	}
}

/* CMD12 for the transfers of this driver. SDIO_ERR_NORESP, SDIO_ERR_STRAY (the card still sends) and SDIO_ERR_REFUSED (R1 with the CRC or the illegal-command
   bit: not carried out) each get one more CMD12; a card that refused twice still streams: SDIO_ERR_STRAY. A card that stayed busy (SDIO_ERR_BUSY) is not asked
   again. At most two CMD12 per call of this function, so at most two times SD_BUSY_MS. */
uint8_t SdCard :: stop_card(void)
{
	uint8_t st = sdio_stop_transmission(SD_BUSY_MS);
	if (st == SDIO_ERR_NORESP || st == SDIO_ERR_STRAY || st == SDIO_ERR_REFUSED) {
		if (st == SDIO_ERR_REFUSED)
			sd_stats.cmd_retries++;
		st = sdio_stop_transmission(SD_BUSY_MS);
		if (st == SDIO_ERR_REFUSED)
			st = SDIO_ERR_STRAY;
	}
	return st;
}

/* The start of the card (init_card, before CMD0): a restart of the board or the start of a core can leave the card in a multi-block read (it streams blocks and
   takes nothing but CMD12) or write (it waits for a token, or programs a block). With SSn low: CMD12, the stop token (0xFD) and the end of busy; the same
   bytes in the order of settle(). A card in idle state, a card not yet in SPI mode and a card that was never started all answer with an illegal command or
   not at all and do nothing with a stray 0xFD. A card that is busy from before (its line low) is waited for first, a command is not taken while busy; a
   stream of zero bytes looks like busy and is given up after SD_BUSY_MS (a card that was left reading an all-zero sector; the next init works). Cost for
   a card that is idle: a handful of SPI bytes at the init clock (divider 200, 32 us a byte), measured in test_sdmulti: 19 bytes, 0.6 ms. */
bool SdCard :: abort_leftover(void)
{
	sdio_hold_ss(true);
	if (SDIO_DATA == 0x00)
		sdio_wait_ready(SD_BUSY_MS);
	uint8_t st = sdio_stop_transmission(SD_BUSY_MS);
	if (st == SDIO_ERR_STRAY) /* a card that still sends: once more */
		st = sdio_stop_transmission(SD_BUSY_MS);
	if (st == SDIO_ERR_BUSY) { /* busy for more than the limit after CMD12: nothing more is sent to it */
		sdio_hold_ss(false);
		return false;
	}
	SDIO_DATA = 0xFD; /* the stop token, for a card that waits for a block of a multi-block write */
	uint8_t stuff = SDIO_DATA;
	(void)stuff;
	bool ready = sdio_wait_ready(SD_BUSY_MS);
	sdio_hold_ss(false);
	return ready; /* false: the card is still busy after a second more; CMD0 goes to nobody, init() fails and the card manager asks again */
}

/* ---- T322 D3: the streaming block (docs/specs/T322-sd-usb-throughput.md 5.9) -------------------------------------------------------------------------------------------
   The commands stay here, in byte mode, with SSn held; the blocks of data (512 bytes, CRC16, token, data response, busy) are done by the engine, which reads and writes the DDR2 by
   itself. While it runs nothing touches the buffer, the DATA register or the card, and no critical section is open: there is no CPU loop left that has to be fed. */

/* the aligned buffer the engine uses for a caller's buffer it cannot reach, and for the test reads of the sample point search; one block of hardware, so one buffer */
static uint8_t sd_bounce[SD_BOUNCE_SECTORS * SD_SECTOR_SIZE] __attribute__((aligned(16)));

#ifdef SDIO_EXTERNAL_REGS /* a native test maps the bounce buffer into its fake memory */
extern "C" const void *sd_bounce_ptr(void) { return sd_bounce; }
#endif

static const char *const eng_fault_name[10] = { "none", "no start token", "error token", "data CRC", "data response", "busy", "card gone", "aborted", "refused", "memory" };

/* what a run did, counted and logged */
void SdCard :: eng_account(const SdEngine &e, bool bounced)
{
	sd_stats.eng_xfers++;
	sd_stats.eng_blocks += e.good;
	if (bounced)
		sd_stats.eng_bounced++;
	if (e.collide) {
		sd_stats.eng_collisions++;
		printf("[sd] engine: the DATA register was touched while it ran\n");
	}
	if (e.fault) {
		sd_stats.eng_fault[(e.fault <= 9) ? e.fault : 0]++;
		printf("[sd] engine: %s (%02x) after %d blocks\n", (e.fault <= 9) ? eng_fault_name[e.fault] : "stuck, aborted", e.errval, (int)e.good);
	}
	if (e.fault == SDIO_F_CRC) {
		sdio_crc_errors++;
		if (++eng_crc_faults >= SD_ENG_STEPDOWN_CRC && eng_div == 1)
			eng_stepdown_due = true; /* the sample point is marginal: 12.5 MHz for the rest of the session, after this call */
	}
	if (e.fault == SDIO_F_REFUSED) {
		eng_call_off = true; /* nothing was sent: the rest of this call goes byte by byte */
		sd_stats.eng_refused_fallbacks++;
	}
	if (e.fault == SDIO_F_MEM || e.fault == SDIO_F_ABORT || e.fault == SDIO_F_HUNG)
		eng_off("the engine stopped without a reason of the card");
	if (e.fault == SDIO_F_HUNG)
		dead = true; /* still active 140 ms after ABORT: it may still write the caller's buffer, so the card is given up (init stops the engine again) and the call says so */
}

void sd_engine_quiesce(void)
{
	if (sd_first) {
		SdLock lk(sd_first); /* a call that is running holds it: it ends, then nothing starts */
		if (!sdio_engine_present())
			return;
		if (!sdio_engine_stop())
			printf("[sd] the engine did not stop within %d ms of ABORT\n", SDIO_ENG_ABORT_MS);
		return;
	}
	if (sdio_engine_present() && !sdio_engine_stop())
		printf("[sd] the engine did not stop within %d ms of ABORT\n", SDIO_ENG_ABORT_MS);
}

/* the engine is not trusted any more in this session (until the next init): byte mode, whatever the card is */
void SdCard :: eng_off(const char *why)
{
	if (eng_on)
		printf("[sd] streaming block off: %s\n", why);
	eng_on = false;
	sd_stats.eng_mode = 4;
}

/* SSn held by the caller. A card that was left in the middle of a block it sends (a test read with a sample point that is not right, an engine that stopped) is clocked empty: two
   blocks of bytes, then it must read idle */
void SdCard :: eng_resync(void)
{
	for(int i=0; i<2 * (SD_SECTOR_SIZE + 4); i++)
		(void)SDIO_DATA;
	sdio_wait_ready(SD_BUSY_MS);
}

/* SSn held by the caller. A card that was left in the middle of a block it takes (the engine stopped between two bytes) gets the rest of it as 0xFF, 520 bytes: the CRC16 is wrong, a card
   that checks it (CMD59) answers with a CRC error and drops the block (a card that does not would program the sector with the partly sent block: the caller writes the sector again) */
void SdCard :: eng_fill_block(void)
{
	for(int i=0; i<SD_SECTOR_SIZE + 8; i++)
		SDIO_DATA = 0xFF;
	sdio_wait_ready(SD_BUSY_MS);
}

/* Up to n sectors that the card is about to send (command and R1 done, SSn held) into buf. false: the engine cannot be used for this buffer (nothing was done). *e: the run; e->good
   sectors are in buf and complete in memory when it returns. A buffer the engine does not reach goes through the bounce buffer, at most SD_BOUNCE_SECTORS a run. */
bool SdCard :: eng_read(uint8_t *buf, int n, SdEngine *e)
{
	uint32_t addr;
	int cnt = n;
	bool direct = sdio_dma_addr(buf, n * SD_SECTOR_SIZE, &addr);
	if (direct) {
		if (cnt > SD_ENG_MAX_BLOCKS)
			cnt = SD_ENG_MAX_BLOCKS;
	} else {
		if (cnt > SD_BOUNCE_SECTORS)
			cnt = SD_BOUNCE_SECTORS;
		if (!sdio_dma_addr(sd_bounce, cnt * SD_SECTOR_SIZE, &addr)) {
			eng_off("the bounce buffer is not in the DDR2");
			return false;
		}
	}
	sdio_engine_run(false, addr, (unsigned)cnt, SD_TOKEN_MS, SD_BUSY_MS, e);
	eng_account(*e, !direct);
	if (e->good > cnt)
		e->good = (uint16_t)cnt; /* cannot be */
	if (e->good) {
		if (!direct)
			memcpy(buf, sd_bounce, (size_t)e->good * SD_SECTOR_SIZE);
		(void)*(volatile const uint32_t *)(buf + (size_t)e->good * SD_SECTOR_SIZE - 4); /* the last word, read by the CPU after the engine's write */
	}
	return true;
}

/* Up to n sectors for the card that is about to take them (command and R1 done, SSn held) from buf. Same rules; the store into the bounce buffer (or the caller's own) is complete in
   memory before the engine starts: the last and the first word are read back, the bus keeps its order. */
bool SdCard :: eng_write(const uint8_t *buf, int n, SdEngine *e)
{
	uint32_t addr;
	int cnt = n;
	const uint8_t *src = buf;
	bool direct = sdio_dma_addr(buf, n * SD_SECTOR_SIZE, &addr);
	if (direct) {
		if (cnt > SD_ENG_MAX_BLOCKS)
			cnt = SD_ENG_MAX_BLOCKS;
	} else {
		if (cnt > SD_BOUNCE_SECTORS)
			cnt = SD_BOUNCE_SECTORS;
		if (!sdio_dma_addr(sd_bounce, cnt * SD_SECTOR_SIZE, &addr)) {
			eng_off("the bounce buffer is not in the DDR2");
			return false;
		}
		memcpy(sd_bounce, buf, (size_t)cnt * SD_SECTOR_SIZE);
		src = sd_bounce;
	}
	(void)*(volatile const uint32_t *)(src + (size_t)cnt * SD_SECTOR_SIZE - 4);
	(void)*(volatile const uint32_t *)src;
	sdio_engine_run(true, addr, (unsigned)cnt, SD_TOKEN_MS, SD_BUSY_MS, e);
	eng_account(*e, !direct);
	if (e->good > cnt)
		e->good = (uint16_t)cnt;
	return true;
}

/* One test read of sector 0 with CMD17 through the engine at the sample point `smp` and the divider `div`: the engine checks the CRC16 of the block in hardware, so a pass means the
   bits came in right. After a failure the card may be in the middle of a block (a garbage start token, a CRC error): it is clocked empty. */
bool SdCard :: eng_probe(uint8_t smp, int div)
{
	uint32_t addr;
	if (!sdio_dma_addr(sd_bounce, SD_SECTOR_SIZE, &addr))
		return false;
	sdio_set_smp(smp);
	sdio_set_speed(div);
	sdio_hold_ss(true);
	bool ok = false;
	uint8_t r1;
	ENTER_SAFE_SECTION
	r1 = command(CMDREAD, 0, 0);
	LEAVE_SAFE_SECTION
	if (r1 == 0x00) {
		SdEngine e;
		sdio_engine_run(false, addr, 1, SD_ENG_PROBE_TOKEN_MS, SD_BUSY_MS, &e);
		ok = (e.fault == 0 && e.good == 1);
	}
	if (!ok)
		eng_resync();
	sdio_hold_ss(false);
	return ok;
}

/* the middle of the longest run of set bits in a 4-bit map (the upper one of two); -1 when the run is shorter than `minrun` */
static int eng_pick(uint8_t map, int minrun)
{
	int best = -1, best_len = 0;
	for(int a=0; a<4; a++) {
		if(!(map & (1 << a)) || (a > 0 && (map & (1 << (a - 1)))))
			continue;
		int b = a;
		while(b < 3 && (map & (1 << (b + 1))))
			b++;
		if(b - a + 1 > best_len) {
			best_len = b - a + 1;
			best = (a + b + 1) / 2;
		}
	}
	return (best_len >= minrun) ? best : -1;
}

/* The point to use. SMP 1 is the only value the timing report of the host build guarantees for every card at 25 MHz (0 fails for a card slower than about 11 ns, 2 is at the hold
   limit for a very fast one), so a passing 1 is always taken, never 0 or 2 or 3 instead of it, whatever the points beside it do. */
static int eng_pick_smp1(uint8_t map)
{
	return (map & 2) ? 1 : -1;
}

/* After the start of the card (init_card, the card is idle and in the transfer state): is the block here, and which sample point of the MISO line works? Every point is tested with a
   CRC16-checked read at 25 MHz; 25 MHz is used only with point 1 (a card where 1 alone passes is taken on purpose: the timing report guarantees 1 for every card at 25 MHz, the test read
   confirms it, the hardware CRC16 of every block and the step-down to 12.5 MHz watch it; the neighbours say nothing about the margin that the constraint does not already). Else 12.5 MHz is
   tested the same way (point 1 if it passes, else the middle of the longest run, one point is enough there), else the block stays in byte mode at 12.5 MHz with the default point.
   The map goes into the log and into the counters (the bug report). */
void SdCard :: eng_search(void)
{
	if (!eng_present)
		return;
	uint8_t map25 = 0, map12 = 0;
	for(int k=0; k<4; k++)
		if (eng_probe((uint8_t)k, 1))
			map25 |= (uint8_t)(1 << k);
	int smp = eng_pick_smp1(map25), div = 1;
	if (smp < 0) {
		for(int k=0; k<4; k++)
			if (eng_probe((uint8_t)k, RW_SPEED))
				map12 |= (uint8_t)(1 << k);
		sd_stats.eng_map12 = map12;
		smp = (map12 & 2) ? 1 : eng_pick(map12, 1);
		div = RW_SPEED;
	}
	sd_stats.eng_map25 = map25;
	if (smp < 0) { /* no point works with the CRC check: byte mode as before, the default point (T149) at 12.5 MHz */
		sdio_set_smp(1);
		sdio_set_speed(RW_SPEED);
		sd_stats.eng_mode = 3;
		printf("[sd] streaming block found, no sample point works (25 MHz map %x, 12.5 MHz map %x): byte mode at 12.5 MHz\n", map25, map12);
		return;
	}
	sdio_set_smp((uint8_t)smp);
	sdio_set_speed(div);
	eng_div = div;
	eng_on = true;
	sd_stats.eng_smp = (uint8_t)smp;
	sd_stats.eng_mode = (div == 1) ? 1 : 2;
	printf("[sd] streaming block: sample point %d at %d kHz (25 MHz map %x, 12.5 MHz map %x)\n", smp, (div == 1) ? 25000 : 12500, map25, (sd_stats.eng_map12 == 0xFF) ? 0xF : map12);
}

/* A run of CRC faults at 25 MHz: the same test at 12.5 MHz, for the rest of the session. Only between two calls, when the card is idle. */
void SdCard :: eng_stepdown(void)
{
	eng_stepdown_due = false;
	if (!eng_on || eng_div != 1 || busy_unknown || open_read || open_write || dead || !(sdio_sense() & SD_CARD_DETECT))
		return;
	sd_stats.eng_stepdowns++;
	uint8_t map12 = 0;
	for(int k=0; k<4; k++)
		if (eng_probe((uint8_t)k, RW_SPEED))
			map12 |= (uint8_t)(1 << k);
	sd_stats.eng_map12 = map12;
	int smp = (map12 & 2) ? 1 : eng_pick(map12, 1);
	if (smp < 0) {
		sdio_set_smp(1);
		sdio_set_speed(RW_SPEED);
		eng_on = false;
		sd_stats.eng_mode = 3;
		printf("[sd] %d CRC faults at 25 MHz and no sample point works at 12.5 MHz (map %x): byte mode at 12.5 MHz\n", eng_crc_faults, map12);
		return;
	}
	sdio_set_smp((uint8_t)smp);
	sdio_set_speed(RW_SPEED);
	eng_div = RW_SPEED;
	sd_stats.eng_smp = (uint8_t)smp;
	sd_stats.eng_mode = 2;
	printf("[sd] %d CRC faults at 25 MHz: 12.5 MHz from now on, sample point %d (map %x)\n", eng_crc_faults, smp, map12);
}

/* After CMD59 the card checks the CRC7 of every command. CMD13 is a command whose answer shows whether it takes ours: R1 0x00 = yes; R1 with the CRC bit, or
   no answer = no (the sdio_crc7_selftest measures the gateware's CRC, it cannot see what the card makes of it). */
bool SdCard :: probe_crc(void)
{
	sdio_send_command(CMDGETSTATUS, 0, 0);
	uint8_t r1 = Resp8b();
	uint8_t r2 = SDIO_DATA; /* the second byte of R2 */
	(void)r2;
	return r1 == 0x00;
}

/* The gate of every command that moves data (T322 review): the sectors and the buffer of the command must lie inside the read() / write() call that is
   running, whatever a loop below computed, and the card must not be busy from before. One place, passed by read_once, read_multi, write_single and
   write_multi before the first byte of a command is clocked: a violation is counted and refused, it never reaches the card. */
int SdCard :: enter(const uint8_t *p, uint32_t sector, int n)
{
	bool ok = (call_count > 0) && (n >= 1) && (sector >= call_first) && ((uint64_t)sector + (uint64_t)n <= (uint64_t)call_first + (uint64_t)call_count)
	          && (p == call_ptr + (size_t)(sector - call_first) * SD_SECTOR_SIZE);
	if (!ok) {
		sd_stats.range_errors++;
		printf("[sd] %d sectors from %u are outside the call (%d from %u): not sent to the card\n", n, (unsigned)sector, call_count, (unsigned)call_first);
		return ENTER_RANGE;
	}
	return settle(false) ? 0 : ENTER_BUSY;
}

/* A card that was left busy (a wait ran out) gets no command until it reads ready; it is never reset for being slow (a reset while it programs may
   destroy data, SD Physical Layer 4.3.4). `force`: look at the line even when nothing says the card is busy (the start of a call, CTRL_SYNC): a card
   whose busy this driver did not start is not sent a command either. */
bool SdCard :: settle(bool force)
{
	if (!busy_unknown && !force)
		return true;
	sdio_hold_ss(true);
	bool ready = open_read ? true : sdio_wait_ready(SD_BUSY_MS); /* (a card that may still stream a read does not read ready: it is stopped first) */
	if (ready && (open_write || open_read)) { /* a multi-block write was left open: the card waits for a stop before it takes another command; a read: it still sends */
		uint8_t st = stop_card();
		if (st == SDIO_ERR_BUSY || st == SDIO_ERR_STRAY) {
			ready = false;
			if (st == SDIO_ERR_BUSY)
				open_read = false; /* R1 was found: the stop was carried out, the card is busy */
		} else if (st == SDIO_ERR_NORESP) { /* idle line, no answer */
			sdio_hold_ss(false);
			open_write = open_read = false;
			recover();
			return !busy_unknown && !dead;
		} else {
			open_write = open_read = false;
		}
	}
	sdio_hold_ss(false);
	if (!ready) {
		sd_stats.busy_giveups++;
		printf("[sd] the card is still busy\n");
		return false;
	}
	busy_unknown = false;
	return true;
}

/* the sectors of a call must fit the address the card takes (32 bits; a card of standard capacity takes bytes: sector << 9) */
bool SdCard :: span_ok(uint32_t address, int sectors)
{
	uint64_t end = (uint64_t)address + (uint64_t)sectors;
	return end <= (sdhc ? 0x100000000ull : 0x800000ull);
}

/* one try: CMD17 and the data block; 0 = ok, else the card's response / token, 0xFF timeout, SDIO_ERR_CRC data CRC16 mismatch, SD_ERR_RANGE / SD_ERR_BUSY refused.
   With the streaming block the data block is the engine's (SSn held from the command to the end): the codes are the same. */
uint8_t SdCard :: read_once(uint8_t* buf, uint32_t address)
{
	uint8_t cardresp;
	rd_data_stage = false;
	uint32_t place = (sdhc) ? (address) : (address << 9);

	int e = enter(buf, address, 1);
	if (e)
		return (e == ENTER_RANGE) ? SD_ERR_RANGE : SD_ERR_BUSY;
	bool held = false;
	if (eng_usable()) {
		sdio_hold_ss(true);
		held = true;
	}
	ENTER_SAFE_SECTION
	cardresp = command(CMDREAD, (uint16_t) (place >> 16), (uint16_t) place); /* Card response */
	LEAVE_SAFE_SECTION
	if (cardresp != 0x00) {
		if (held)
			sdio_hold_ss(false);
		return cardresp;
	}
	rd_data_stage = true;
	if (held) {
		SdEngine en;
		if (eng_read(buf, 1, &en)) {
			if (en.fault != SDIO_F_REFUSED) {
				uint8_t res = 0;
				switch (en.fault) {
				case SDIO_F_NONE:  res = 0; break;
				case SDIO_F_CRC:   res = SDIO_ERR_CRC; break;
				case SDIO_F_ERRTOK: res = en.errval ? en.errval : 0x01; break;
				case SDIO_F_TOKEN: case SDIO_F_GONE: res = 0xFF; break;
				default: /* the engine stopped without a reason of the card: the card may be in the middle of the block */
					eng_resync();
					res = SDIO_ERR_CRC; /* read again, byte by byte now */
					break;
				}
				sdio_hold_ss(false);
				return res;
			}
		} /* refused, or no bounce buffer: nothing was sent; the data block goes the byte way, SSn still held */
	}
	cardresp = sdio_wait_token(SD_TOKEN_MS); /* the access time of the card: not in a critical section */
	if (cardresp == 0xFE) {
		ENTER_SAFE_SECTION
		cardresp = sdio_read_data(buf);
		LEAVE_SAFE_SECTION
	}
	if (held)
		sdio_hold_ss(false);
	return cardresp; /* 0xFF = timeout, else the card's error token */
}

/* One sector with CMD17, read again up to SD_READ_RETRIES times after a data CRC error; RES_OK or RES_ERROR */
DRESULT SdCard :: read_single(uint8_t* buf, uint32_t address)
{
	uint8_t cardresp;
	int tries = 0;
	for(;;) {
		cardresp = read_once(buf, address);
		/* a fault of one block that a second try may not have: the CRC (SD_READ_RETRIES times), no start token (not when the card is gone) and the card's error token (once: a card that
		   stays silent has cost SD_TOKEN_MS already). Not a command the card did not take (command() has its own retries), not a refused call. Reading changes nothing on the card. */
		bool again = (cardresp == SDIO_ERR_CRC) || (rd_data_stage && tries == 0 && ((cardresp == 0xFF && !sdio_card_gone()) || (cardresp != 0x00 && cardresp != 0xFF && cardresp < 0x10)));
		if (!again || tries >= SD_READ_RETRIES)
			break;
		tries++;
		printf("[sd] block %d: %s, read again (try %d)\n", (int)address, (cardresp == SDIO_ERR_CRC) ? "data CRC error" : (cardresp == 0xFF) ? "no start token" : "error token", tries);
	}
	if (cardresp == SD_ERR_RANGE)
		return RES_PARERR;
	if (cardresp == SD_ERR_BUSY)
		return RES_NOTRDY;
	if (cardresp == SDIO_ERR_CRC) {
		sdio_crc_giveups++;
		printf("[sd] block %d: data CRC error, giving up\n", (int)address);
		return RES_ERROR;
	}
	if (cardresp != 0x00) {
		Resp8bError(cardresp);
		return RES_ERROR;
	}
	return RES_OK;
}

/* Several sectors with one CMD18 (T322). SSn stays low from the command to CMD12, so the card is never deselected between two bytes.
   Each block runs in a critical section of its own (as one CMD17 did): the interrupts are free between two blocks, and the token wait,
   which is where a slow card makes the time, is outside of any. *done = the blocks delivered whole and checked; the result says why it
   ended: M_OK (all `sectors`), M_REFUSED (no CMD18 at all: nothing read), M_CRC / M_TIMEOUT / M_TOKEN (the sector *done failed),
   M_NOMEDIA (the card is gone: no CMD12 is tried), M_RANGE / M_BUSY (refused by the gate: nothing sent). Always ends with CMD12 once a block
   was asked for. A card that does not answer CMD12 and whose line is idle is reset (recover); a card that stays busy is left alone. */
uint8_t SdCard :: read_multi(uint8_t* buf, uint32_t address, int sectors, int *done)
{
	uint32_t place = (sdhc) ? (address) : (address << 9);
	uint8_t r1, res = M_OK;
	int i;
	*done = 0;

	int e = enter(buf, address, sectors);
	if (e)
		return (e == ENTER_RANGE) ? M_RANGE : M_BUSY;

	sdio_hold_ss(true);
	ENTER_SAFE_SECTION
	r1 = command(CMDMULTIREAD, (uint16_t) (place >> 16), (uint16_t) place);
	LEAVE_SAFE_SECTION
	if (r1 != 0x00) {
		sdio_hold_ss(false);
		if (r1 != 0xFF && (r1 & 0x04)) { /* illegal command: this card has no CMD18 */
			multi_read_ok = false;
			printf("[sd] CMD18 refused (%02x): single block reads from now on\n", r1);
		}
		return M_REFUSED;
	}
	sd_stats.multi_reads++;

	for(i=0; i<sectors; ) {
		if (eng_usable()) { /* the engine: a run of up to SD_ENG_MAX_BLOCKS (SD_BOUNCE_SECTORS) blocks, no CPU loop, no critical section; the card keeps streaming between two runs */
			SdEngine en;
			if (eng_read(buf + SD_SECTOR_SIZE * i, sectors - i, &en)) {
				i += en.good;
				if (en.fault == SDIO_F_GONE && !sdio_card_gone())
					en.fault = SDIO_F_ABORT; /* a glitch of the card detect line: the card is there and streams on, the engine stopped for no reason of the card's (CMD12, resync, again) */
				if ((en.fault == SDIO_F_NONE && en.good) || (en.fault == SDIO_F_REFUSED && !en.good))
					continue; /* more to do, or the byte loop takes over (eng_call_off) */
				if (en.fault == SDIO_F_NONE)
					eng_off("a run of the engine that ended without a block");
				switch (en.fault) {
				case SDIO_F_TOKEN: res = sdio_card_gone() ? M_NOMEDIA : M_TIMEOUT; break;
				case SDIO_F_ERRTOK: res = M_TOKEN; break;
				case SDIO_F_CRC: res = M_CRC; break;
				case SDIO_F_GONE: res = M_NOMEDIA; break;
				default: res = M_ENGINE; break; /* the card is streaming; CMD12 ends it as after any other fault */
				}
				printf("[sd] block %d: %s in a multi-block read (engine)\n", (int)(address + i), eng_fault_name[(en.fault <= 9) ? en.fault : 7]);
				break;
			}
			continue; /* no bounce buffer: eng_off(), the byte loop takes over */
		}
		uint8_t tok = sdio_wait_token(SD_TOKEN_MS);
		if (tok != 0xFE) {
			if (tok == 0xFF && sdio_card_gone())
				res = M_NOMEDIA;
			else
				res = (tok == 0xFF) ? M_TIMEOUT : M_TOKEN;
			printf("[sd] block %d: %s in a multi-block read (%02x)\n", (int)(address + i), (tok == 0xFF) ? "no data token" : "error token", tok);
			break;
		}
		uint8_t r;
		ENTER_SAFE_SECTION
		r = sdio_read_data(buf + SD_SECTOR_SIZE * i);
		LEAVE_SAFE_SECTION
		if (r) {
			res = M_CRC;
			printf("[sd] block %d: data CRC error in a multi-block read\n", (int)(address + i));
			break;
		}
		i++;
	}
	*done = i;

	if (res != M_NOMEDIA) {
		uint8_t st = stop_card(); /* sent once more when the card was in the middle of a block or did not carry it out; a busy card is not asked again */
		if (st == SDIO_ERR_NORESP) {
			printf("[sd] CMD12 not answered: the card is reset\n");
			sdio_hold_ss(false);
			recover();
			return res;
		}
		if (st == SDIO_ERR_BUSY || st == SDIO_ERR_STRAY) { /* the data are whole and checked; the card is left alone, the next command waits for it (and, if it still sends, stops it first) */
			printf("[sd] after CMD12 the card is %s: left alone\n", (st == SDIO_ERR_BUSY) ? "still busy" : "not idle");
			busy_unknown = true;
			open_read = (st == SDIO_ERR_STRAY);
			sd_stats.busy_giveups++;
			if (st == SDIO_ERR_STRAY)
				sd_stats.stop_errors++;
		} else if (st != 0) {
			sd_stats.stop_errors++;
			printf("[sd] CMD12 answered with R1 %02x\n", st);
		}
	}
	sdio_hold_ss(false);
	return res;
}

/* The card does not answer CMD12 and its line is idle: start it again, as a newly inserted one (the next command works; the transfer that was
   under way is reported as it ended). Only for a card that is not busy: while it may be programming nothing is sent, and when its line is not idle
   either it is left alone (busy_unknown). A card that does not come back leaves `initialized` false, and status() says so. */
void SdCard :: recover(void)
{
	sdio_hold_ss(true);
	bool idle = true;
	for(int i=0; i<16 && idle; i++)
		idle = (SDIO_DATA == 0xFF);
	sdio_hold_ss(false);
	if (!idle) {
		printf("[sd] the card does not answer but is not idle: no reset\n");
		busy_unknown = true;
		sd_stats.busy_giveups++;
		return;
	}
	sd_stats.recoveries++;
	dead = (init_card() != 0);
}

DRESULT SdCard :: read(uint8_t* buf, uint32_t address, int sectors)
{
	if (sectors < 0 || (sectors > 0 && !buf))
		return RES_PARERR;
	if (sectors == 0)
		return RES_OK;
	if (!span_ok(address, sectors)) {
		sd_stats.range_errors++;
		printf("[sd] read of %d sectors from %u: beyond the address of the card\n", sectors, (unsigned)address);
		return RES_PARERR;
	}
	SdLock lk(this);
	if (!lk.ok)
		return RES_NOTRDY;

	DRESULT res = RES_OK;
	int total = sectors, aborts = 0;
	uint32_t t0 = SD_CLOCK_MS();
	call_ptr = buf; call_first = address; call_count = sectors;
	eng_call_off = false; /* a refusal of the engine lasts for the call */
	if (!settle(true)) { /* a card that is busy is sent nothing */
		call_count = 0;
		return RES_NOTRDY;
	}

	while(sectors > 0) {
		if (sectors >= SD_MULTI_MIN && use_multi && multi_read_ok && aborts < SD_MAX_MULTI_ABORTS) {
			int done;
			uint8_t st = read_multi(buf, address, sectors, &done);
			if (done < 0 || done > sectors) { /* cannot be; nothing more is done with the card on a count that is not */
				sd_stats.range_errors++;
				res = RES_ERROR;
				break;
			}
			buf += SD_SECTOR_SIZE * done;
			address += done;
			sectors -= done;
			sd_stats.sectors_read += done;
			if (st == M_OK || sectors <= 0)
				break;
			if (st == M_NOMEDIA) {
				res = RES_NOTRDY;
				break;
			}
			if (st == M_RANGE) {
				res = RES_PARERR;
				break;
			}
			if (st == M_BUSY) {
				res = RES_NOTRDY;
				break;
			}
			sd_stats.fallbacks++; /* the sector `done` is read one block at a time, then the multi-block read goes on after it */
			aborts++;
			if (SD_CLOCK_MS() - t0 >= SD_ABORT_BUDGET_MS) /* aborts that took seconds each: no more of them in this call */
				aborts = SD_MAX_MULTI_ABORTS;
		}
		if (dead) { /* recover() did not bring the card back */
			res = RES_NOTRDY;
			break;
		}
		res = read_single(buf, address);
		if (res != RES_OK)
			break;
		sd_stats.sectors_read++;
		address++;
		sectors--;
		buf += SD_SECTOR_SIZE;
	}
	if (eng_stepdown_due)
		eng_stepdown(); /* the card is idle between two calls: the sample point is tested again at 12.5 MHz */
	call_count = 0;
	note_transfer(total - sectors, t0, false);
	return res;
}

/* The counters of the last large transfer, for the bug report (sd_stats_text) and, at most every 5 s while the card is busy, one line in the log */
void SdCard :: note_transfer(int sectors, uint32_t t0, bool write)
{
	static uint32_t last_line_ms;
	static bool lined;
	if (sectors >= SD_STATS_MIN_SECTORS) {
		uint32_t now = SD_CLOCK_MS();
		sd_stats.last_bytes = (uint32_t)sectors * SD_SECTOR_SIZE;
		sd_stats.last_ms = now - t0;
		sd_stats.last_write = write;
		if (!lined || now - last_line_ms >= 5000) {
			lined = true;
			last_line_ms = now;
			char line[SD_STATS_TEXT_MAX];
			sd_stats_text(line, sizeof(line));
			printf("[sd] %s\n", line);
		}
	}
}

int sd_stats_text(char *out, int cap)
{
	uint32_t kbs = sd_stats.last_ms ? (sd_stats.last_bytes >> 10) * 1000 / sd_stats.last_ms : 0;
	int n = snprintf(out, cap, "%u sectors read, %u written, %u commands, %u multi-block reads, %u multi-block writes, %u CRC errors, %u fallbacks, %u write errors, %u card resets, %u range errors, %u stop errors, %u busy give-ups, %u command retries; last large transfer %s %u KiB in %u ms = %u KiB/s",
	                (unsigned)sd_stats.sectors_read, (unsigned)sd_stats.sectors_written, (unsigned)sd_stats.commands, (unsigned)sd_stats.multi_reads,
	                (unsigned)sd_stats.multi_writes, (unsigned)sdio_crc_errors, (unsigned)sd_stats.fallbacks, (unsigned)sd_stats.write_errors,
	                (unsigned)sd_stats.recoveries, (unsigned)sd_stats.range_errors, (unsigned)sd_stats.stop_errors, (unsigned)sd_stats.busy_giveups,
	                (unsigned)sd_stats.cmd_retries, sd_stats.last_write ? "write" : "read", (unsigned)(sd_stats.last_bytes >> 10), (unsigned)sd_stats.last_ms, (unsigned)kbs);
	if (n < 0 || n >= cap)
		return n;
	if (sd_stats.eng_mode == 0) {
		int k0 = snprintf(out + n, cap - n, "; streaming block: none");
		return (k0 < 0) ? n : n + k0;
	}
	/* T322 D3: the streaming block. Mode, clock and sample point with the map of the test reads (bit k = point k worked; "-" = not tried), then the runs and their faults. */
	static const char *const mode[5] = { "no streaming block", "engine 25 MHz", "engine 12.5 MHz", "byte mode (no sample point works)", "engine off after a fault" };
	char m25[8], m12[8];
	const uint8_t b25 = sd_stats.eng_map25, b12 = sd_stats.eng_map12;
	if (b25 == 0xFF) strcpy(m25, "-"); else snprintf(m25, sizeof m25, "%u%u%u%u", (b25 >> 3) & 1, (b25 >> 2) & 1, (b25 >> 1) & 1, b25 & 1);
	if (b12 == 0xFF) strcpy(m12, "-"); else snprintf(m12, sizeof m12, "%u%u%u%u", (b12 >> 3) & 1, (b12 >> 2) & 1, (b12 >> 1) & 1, b12 & 1);
	int k = snprintf(out + n, cap - n, "; streaming block: %s, smp %u (map 25 MHz %s, 12.5 MHz %s), %u runs, %u blocks, %u bounced, faults: token %u errtok %u crc %u resp %u busy %u gone %u abort %u refused %u mem %u stuck %u, collisions %u, step-downs %u, refused-fallbacks %u",
	                 mode[sd_stats.eng_mode <= 4 ? sd_stats.eng_mode : 0], (unsigned)sd_stats.eng_smp, m25, m12, (unsigned)sd_stats.eng_xfers, (unsigned)sd_stats.eng_blocks,
	                 (unsigned)sd_stats.eng_bounced, (unsigned)sd_stats.eng_fault[1], (unsigned)sd_stats.eng_fault[2], (unsigned)sd_stats.eng_fault[3], (unsigned)sd_stats.eng_fault[4],
	                 (unsigned)sd_stats.eng_fault[5], (unsigned)sd_stats.eng_fault[6], (unsigned)sd_stats.eng_fault[7], (unsigned)sd_stats.eng_fault[8], (unsigned)sd_stats.eng_fault[9],
	                 (unsigned)sd_stats.eng_fault[0], (unsigned)sd_stats.eng_collisions, (unsigned)sd_stats.eng_stepdowns, (unsigned)sd_stats.eng_refused_fallbacks);
	return (k < 0) ? n : n + k;
}

/*
-------------------------------------------------------------------------------
							write
							=====
  Abstract:
	Writes sectors on the SD-Card

  Parameters
	address:	sector address to write to
	buf:		pointer to the buffer containing the data to write

  Return:
	0:		no error
	other:	error
-------------------------------------------------------------------------------
*/
/* ****************************************************************************
 * CMDWRITE
 * CARD RESP
 * DATA BLOCK OUT
 *      START BLOCK
 *      DATA
 *      CHKS (2B)
 * DATA RESPONSE (0x05 = accepted)
 * BUSY...
 */

/* One sector with CMD24 (always byte by byte: the engine sends the multi-block token 0xFC only); RES_OK or RES_ERROR. The card's data response is looked at (before T322 it was read and dropped: a block the card
   refused, with a write error or a CRC error, counted as written); a refused block is sent again SD_WRITE_RETRIES times. */
DRESULT SdCard :: write_single(const uint8_t* buf, uint32_t address)
{
	uint32_t place = (sdhc) ? (address) : (address << 9);
	int e = enter(buf, address, 1);
	if (e)
		return (e == ENTER_RANGE) ? RES_PARERR : RES_NOTRDY;
	for(int tries = 0; ; tries++) {
		uint8_t resp, dresp = 0;
		ENTER_SAFE_SECTION
		resp = command(CMDWRITE, (uint16_t)(place >> 16), (uint16_t) place); /* Card response */
		if (resp == 0x00)
			dresp = sdio_write_data(buf, 0xFE, write_crc);
		LEAVE_SAFE_SECTION
		if (resp != 0x00) {
			Resp8bError(resp);
			return RES_ERROR;
		}
		bool ready = sdio_wait_ready(SD_BUSY_MS); /* the card programs the block; not in a critical section */
		if (!ready) {
			printf("Timeout error writing block %d\n", (int)address);
			sd_stats.write_errors++;
			sd_stats.busy_giveups++;
			busy_unknown = true; /* the card is left alone: no command, no reset, until it reads ready */
			return RES_ERROR;
		}
		if (dresp == SDIO_RESP_ACCEPTED)
			return RES_OK;
		sd_stats.write_errors++;
		printf("[sd] block %d: data response %02x%s\n", (int)address, dresp, (tries < SD_WRITE_RETRIES) ? ", written again" : ", giving up");
		if (tries >= SD_WRITE_RETRIES)
			return RES_ERROR;
	}
}

/* how many blocks of the last multi-block write the card took (ACMD22); false when it does not say. A count is a hint of the card, not a proof: with a
   write-protected or an out-of-range block a card may count blocks it did not program, so the caller never believes more than the data responses it saw. */
bool SdCard :: written_blocks(uint32_t *n)
{
	uint8_t r1;
	uint8_t iob[4];
	bool got = false;
	uint16_t rx_crc = 0;

	r1 = command(CMDAPPCMD, 0, 0);
	if (r1 > 1)
		return false;
	r1 = command(CMDWRITTEN, 0, 0);
	if (r1 != 0)
		return false;
	if (sdio_wait_token(SD_TOKEN_MS) != 0xFE)
		return false;
	for(int i=0; i<4; i++)
		iob[i] = SDIO_DATA;
	rx_crc = (uint16_t)(SDIO_DATA << 8);
	rx_crc |= SDIO_DATA;
	got = (sdio_crc16(iob, 4) == rx_crc);
	if (got)
		*n = ((uint32_t)iob[0] << 24) | ((uint32_t)iob[1] << 16) | ((uint32_t)iob[2] << 8) | iob[3];
	return got;
}

/* Several sectors with one CMD25 (T322). SSn stays low from the first command to the end; every block has its critical section, the busy time
   of the card between the blocks has none. No ACMD23 (the number of blocks as a hint of speed): announced blocks that are then not written after an
   error may be erased by the card. The transfer ends with the stop token, CMD13 for the status, and after an error with CMD12.
   *done = the blocks that are known to be written whole, and always less than `sectors` unless the result is M_OK: after a data response other than
   accepted at block i, the blocks before it that the card counts (ACMD22) but never more than i; 0 when the card does not say, or when what it did is
   unknown (busy after the last block, CMD13 error: the caller writes the range again one sector at a time, the same data over the same sectors is safe).
   Results: M_OK, M_REFUSED (no CMD25: nothing written), M_RESP (a data response other than accepted), M_BUSY (stayed busy for SD_BUSY_MS: the card is
   left alone, busy_unknown), M_STATUS (CMD13 reports an error after the stop token), M_NOMEDIA, M_RANGE (refused by the gate, nothing sent). */
uint8_t SdCard :: write_multi(const uint8_t* buf, uint32_t address, int sectors, int *done)
{
	uint32_t place = (sdhc) ? (address) : (address << 9);
	uint8_t r1, res = M_OK;
	int i = 0;
	*done = 0;

	int e = enter(buf, address, sectors);
	if (e)
		return (e == ENTER_RANGE) ? M_RANGE : M_BUSY;

	sdio_hold_ss(true);
	if (!sdio_wait_ready(SD_BUSY_MS)) { /* a card still busy from before: it is not sent a command */
		sdio_hold_ss(false);
		busy_unknown = true;
		sd_stats.busy_giveups++;
		return M_BUSY;
	}
	ENTER_SAFE_SECTION
	r1 = command(CMDMULTIWRITE, (uint16_t) (place >> 16), (uint16_t) place);
	LEAVE_SAFE_SECTION
	if (r1 != 0x00) {
		sdio_hold_ss(false);
		if (r1 != 0xFF && (r1 & 0x04)) {
			multi_write_ok = false;
			printf("[sd] CMD25 refused (%02x): single block writes from now on\n", r1);
		}
		return M_REFUSED;
	}
	sd_stats.multi_writes++;
	open_write = true; /* until the stop token or CMD12 is through */
	SDIO_DATA = 0xFF; /* a byte between the response and the first token */

	for(i=0; i<sectors; ) {
		uint8_t dresp;
		if (eng_usable() && write_crc) { /* the engine: a run of up to SD_ENG_MAX_BLOCKS (SD_BOUNCE_SECTORS) blocks; each block is followed by the card's busy time inside the run. Only with CMD59 on: an engine that stops in the middle of a block (a fault, an abort) completes it with 0xFF (eng_fill_block), which only a card that checks the CRC16 refuses; without CMD59 the byte path writes, as before */
			SdEngine en;
			if (eng_write(buf + SD_SECTOR_SIZE * i, sectors - i, &en)) {
				i += en.good;
				if (en.fault == SDIO_F_GONE && !sdio_card_gone())
					en.fault = SDIO_F_ABORT; /* a glitch of the card detect line: the card is in the middle of a block, it gets the rest of it as 0xFF below, then CMD12 */
				if ((en.fault == SDIO_F_NONE && en.good) || (en.fault == SDIO_F_REFUSED && !en.good))
					continue;
				bool gone = sdio_card_gone();
				switch (en.fault) {
				case SDIO_F_RESP: /* the card refused block i: it may still be busy (it is waited for, as in the byte way below) */
					if (!sdio_wait_ready(SD_BUSY_MS)) {
						res = gone ? M_NOMEDIA : M_BUSY;
						printf("[sd] block %d: busy for too long in a multi-block write\n", (int)(address + i));
						break;
					}
					res = gone ? M_NOMEDIA : M_RESP;
					if (res == M_RESP) {
						sd_stats.write_errors++;
						printf("[sd] block %d: data response %02x in a multi-block write (engine)\n", (int)(address + i), en.errval);
					}
					break;
				case SDIO_F_BUSY:
					res = gone ? M_NOMEDIA : M_BUSY;
					printf("[sd] block %d: busy for too long in a multi-block write\n", (int)(address + i));
					break;
				case SDIO_F_GONE:
					res = M_NOMEDIA;
					break;
				default: /* the engine stopped in the middle of a block (or did nothing): the card gets the rest of the block as 0xFF and refuses it, CMD12 ends the transfer */
					if (en.fault != SDIO_F_NONE)
						eng_fill_block();
					else
						eng_off("a run of the engine that ended without a block");
					res = M_RESP;
					break;
				}
				break;
			}
			continue; /* no bounce buffer: eng_off(), the byte loop takes over */
		}
		ENTER_SAFE_SECTION
		dresp = sdio_write_data(buf + SD_SECTOR_SIZE * i, 0xFC, write_crc);
		LEAVE_SAFE_SECTION
		if (!sdio_wait_ready(SD_BUSY_MS)) {
			res = sdio_card_gone() ? M_NOMEDIA : M_BUSY;
			printf("[sd] block %d: busy for too long in a multi-block write\n", (int)(address + i));
			break;
		}
		if (dresp != SDIO_RESP_ACCEPTED) {
			res = sdio_card_gone() ? M_NOMEDIA : M_RESP;
			if (res == M_NOMEDIA)
				break;
			sd_stats.write_errors++;
			printf("[sd] block %d: data response %02x in a multi-block write\n", (int)(address + i), dresp);
			break;
		}
		i++;
	}

	if (res == M_NOMEDIA) {
		open_write = false;
		sdio_hold_ss(false);
		return res;
	}
	if (res == M_BUSY) { /* programming block i takes too long: nothing is sent to it (no stop token, no CMD12, no reset) until it reads ready, see settle() */
		busy_unknown = true;
		sd_stats.busy_giveups++;
		sd_stats.write_errors++;
		*done = i; /* the blocks before i were each followed by a ready line */
		sdio_hold_ss(false);
		return res;
	}
	if (res == M_OK) {
		SDIO_DATA = 0xFD; /* stop tran token */
		open_write = false;
		uint8_t stuff = SDIO_DATA;  /* a stuff byte, then the card is busy until the last block is programmed */
		(void)stuff;
		if (!sdio_wait_ready(SD_BUSY_MS)) {
			busy_unknown = true;
			sd_stats.busy_giveups++;
			sd_stats.write_errors++;
			printf("[sd] busy for too long after the last block of a multi-block write\n");
			sdio_hold_ss(false);
			return M_BUSY; /* every block was accepted, whether the last ones are programmed is not known: *done stays 0 */
		}
		r1 = command(CMDGETSTATUS, 0, 0); /* CMD13: R1 and the second byte of R2 */
		uint8_t r2 = SDIO_DATA;
		if (r1 != 0 || r2 != 0) {
			sdio_hold_ss(false);
			sd_stats.write_errors++;
			printf("[sd] block %d..: status %02x %02x after a multi-block write\n", (int)address, r1, r2);
			return M_STATUS; /* an error bit may mean the card programmed nothing although it counted the blocks (write protect, address): *done stays 0 */
		}
		*done = sectors;
		sdio_hold_ss(false);
		return M_OK;
	}
	/* M_RESP: CMD12 ends the transfer */
	uint8_t st = stop_card();
	if (st == SDIO_ERR_NORESP) {
		printf("[sd] CMD12 not answered: the card is reset\n");
		sdio_hold_ss(false);
		open_write = false;
		recover();
		return res;
	}
	if (st == SDIO_ERR_BUSY || st == SDIO_ERR_STRAY) {
		printf("[sd] after CMD12 the card is %s: left alone\n", (st == SDIO_ERR_BUSY) ? "still busy" : "not idle");
		busy_unknown = true;
		sd_stats.busy_giveups++;
		*done = i;
		sdio_hold_ss(false);
		return M_BUSY;
	}
	open_write = false;
	if (st != 0)
		sd_stats.stop_errors++;
	uint32_t n;
	if (written_blocks(&n)) /* never more than the i blocks whose data response was "accepted" (and unsigned: a card may say 0xFFFFFFFF) */
		*done = (n < (uint32_t)i) ? (int)n : i;
	if (!sdio_wait_ready(SD_BUSY_MS)) { /* do not hand a busy card on */
		busy_unknown = true;
		sd_stats.busy_giveups++;
	}
	sdio_hold_ss(false);
	return res;
}

DRESULT SdCard :: write(const uint8_t* buf, uint32_t address, int sectors )
{
	if (sectors < 0 || (sectors > 0 && !buf))
		return RES_PARERR;
	if (sectors == 0)
		return RES_OK;
	if (!span_ok(address, sectors)) {
		sd_stats.range_errors++;
		printf("[sd] write of %d sectors from %u: beyond the address of the card, not sent\n", sectors, (unsigned)address);
		return RES_PARERR;
	}
	SdLock lk(this);
	if (!lk.ok)
		return RES_NOTRDY;

	DRESULT res = RES_OK;
	int total = sectors, aborts = 0;
	uint32_t t0 = SD_CLOCK_MS();
	call_ptr = buf; call_first = address; call_count = sectors;
	eng_call_off = false; /* a refusal of the engine lasts for the call */
	if (!settle(true)) {
		call_count = 0;
		return RES_NOTRDY;
	}

	while(sectors > 0) {
		if (sectors >= SD_MULTI_MIN && use_multi && multi_write_ok && aborts < SD_MAX_MULTI_ABORTS) {
			int done = 0;
			uint8_t st = write_multi(buf, address, sectors, &done);
			if (done < 0 || done > sectors || (st != M_OK && done == sectors)) { /* cannot be; a count that is not is never followed by another write */
				sd_stats.range_errors++;
				res = RES_ERROR;
				break;
			}
			buf += SD_SECTOR_SIZE * done;
			address += done;
			sectors -= done;
			sd_stats.sectors_written += done;
			if (st == M_OK)
				break;
			if (st == M_NOMEDIA) {
				res = RES_NOTRDY;
				break;
			}
			if (st == M_RANGE) {
				res = RES_PARERR;
				break;
			}
			if (st == M_BUSY) { /* the card does not leave busy: the call fails, the card is left alone, nothing is sent to it */
				res = RES_ERROR;
				break;
			}
			if (st == M_STATUS) /* the card reports an error after the whole range: what it programmed is not known, the range is written again, one sector at a time, and that is the result */
				aborts = SD_MAX_MULTI_ABORTS;
			else
				aborts++;
			if (SD_CLOCK_MS() - t0 >= SD_ABORT_BUDGET_MS) /* aborts that took seconds each: no more of them in this call */
				aborts = SD_MAX_MULTI_ABORTS;
			sd_stats.fallbacks++; /* the sector `done` is written with CMD24, then the multi-block write goes on after it */
		}
		if (dead) {
			res = RES_NOTRDY;
			break;
		}
		res = write_single(buf, address);
		if (res != RES_OK)
			break;
		sd_stats.sectors_written++;
		address++;
		sectors--;
		buf += SD_SECTOR_SIZE;
	}
	if (eng_stepdown_due)
		eng_stepdown();
	call_count = 0;
	note_transfer(total - sectors, t0, true);
	return res;
}

DRESULT SdCard :: ioctl(uint8_t command, void *data)
{
    switch(command) {
        case GET_SECTOR_COUNT: {
            SdLock lk(this);
            if (!lk.ok)
                return RES_NOTRDY;
            return get_drive_size((uint32_t *)data);
            break; }
        case GET_SECTOR_SIZE:
            (*(uint32_t *)data) = 512;
            break;
        case GET_BLOCK_SIZE:
            (*(uint32_t *)data) = 128*1024;
            break;
        case CTRL_SYNC: { /* returns when the card is no longer busy: f_sync and f_close hand it the promise that the data are written */
            SdLock lk(this);
            if (!lk.ok)
                return RES_NOTRDY;
            if (!(sdio_sense() & SD_CARD_DETECT) || dead) /* a card that is gone or was given up: the data of the file system are not on it, f_sync must not say they are */
                return RES_NOTRDY;
            if (!initialized)
                return RES_OK;
            if (!settle(true)) { /* waits SD_BUSY_MS for the end of busy, closes a multi-block write that was left open */
                printf("SdCard busy at sync.\n");
                return RES_ERROR;
            }
            break; }
        default:
            printf("IOCTL %d.\n", command);
            return RES_PARERR;
    }
    return RES_OK;
}


/*
-------------------------------------------------------------------------------
-------------------------------------------------------------------------------
PRIVATE FUNCIONS
-------------------------------------------------------------------------------
-------------------------------------------------------------------------------
*/

/*
-------------------------------------------------------------------------------
							Resp8b
							======
  Abstract:
	Gets an 8bits response from the SD-Card

  Return:
	resp:		the 8bits response
-------------------------------------------------------------------------------
*/
uint8_t SdCard :: Resp8b(void)
{
	uint8_t i;
	uint8_t resp;
	
	/* Respone will come after 1 - 8 pings */
//    printf("Resp: ");
	for(i=0;i<8;i++){
		resp = SDIO_DATA;
//        printf("%b ", resp);
		if(resp != 0xff) {
			return(resp);
	    }
	}
	return(resp);
}

/*
-------------------------------------------------------------------------------
							Resp16b
							=======
  Abstract:
	Gets an 16bits response from the SD-Card

  Return:
	resp:		the 16bits response
-------------------------------------------------------------------------------
*/
uint16_t SdCard :: Resp16b(void)
{
	uint16_t resp;
	
	resp = ( ((uint16_t)Resp8b()) << 8 ) & 0xff00;
	resp |= SDIO_DATA;
	
	return(resp);
}

/*
-------------------------------------------------------------------------------
							Resp8bError
							===========
  Abstract:
	Displays the error message that goes with the error
	FOR DEBUG PURPOSES
	
  Parameters
	value:		error code
-------------------------------------------------------------------------------
*/
void SdCard :: Resp8bError(uint8_t value)
{
    if(value == 0xFF) {
        DBG((TXT("Unexpected IDLE byte.\n")));
        return;
    }
    if(value & 0x40)  DBG((TXT("Argument out of bounds.\n")));
    if(value & 0x20)  DBG((TXT("Address out of bounds.\n")));
    if(value & 0x10)  DBG((TXT("Error during erase sequence.\n")));
    if(value & 0x08)  DBG((TXT("CRC failed.\n")));
    if(value & 0x04)  DBG((TXT("Illegal command.\n")));
	if(value & 0x02)  DBG((TXT("Erase reset (see SanDisk docs p5-13).\n")));
    if(value & 0x01)  DBG((TXT("Card is initialising.\n")));
}

/*
-------------------------------------------------------------------------------
							get_state
							=========
  Abstract:
	Gets the state of the SD-CARD

  Return:
	1:		normal state
	-1:		error state	
-------------------------------------------------------------------------------
int SdCard :: get_state(void)
{
	WORD value;
	
	sdio_send_command(13, 0, 0);
	value=Resp16b();
	
	switch(value)
	{
		case 0x0000:
			DBG((TXT("Everything OK.\n")));
			return(1);
			break;
		case 0x0001:
			DBG((TXT("Card is Locked.\n")));
			break;
		case 0x0002:
			DBG((TXT("WP Erase Skip, Lock/Unlock Cmd Failed.\n")));
			break;
		case 0x0004:
			DBG((TXT("General / Unknown error -- card broken?.\n")));
			break;
		case 0x0008:
			DBG((TXT("Internal card controller error.\n")));
			break;
		case 0x0010:
			DBG((TXT("Card internal ECC was applied, but failed to correct the data.\n")));
			break;
		case 0x0020:
			DBG((TXT("Write protect violation.\n")));
			break;
		case 0x0040:
			DBG((TXT("An invalid selection, sectors for erase.\n")));
			break;
		case 0x0080:
			DBG((TXT("Out of Range, CSD_Overwrite.\n")));
			break;
		default:
			if(value>0x00FF)
				Resp8bError((BYTE) (value>>8));
			else
				printf("Unknown error: 0x%x (see SanDisk docs p5-14).\n",value);
			break;
	}
	return(-1);
}
*/

#ifdef SD_VERIFY
/*
-------------------------------------------------------------------------------
							verify
-------------------------------------------------------------------------------
*/
DRESULT SdCard :: verify(const uint8_t* buf, uint32_t address )
{
    static uint8_t rb_buffer[SD_SECTOR_SIZE];
    DRESULT read_resp;
    int i;
    
    read_resp = read(address, &rb_buffer[0], 1);
    if(read_resp) {
        return read_resp;
    }
    for(i=0;i<SD_SECTOR_SIZE;i++) {
        if(rb_buffer[i] != buf[i]) {
            printf("VERIFY ERROR!\n");
            return RES_ERROR;
        }
    }
    return RES_OK;
}
#endif

/*
-------------------------------------------------------------------------------
							get_drive_size
							==============
  Abstract:
	Calculates size of card from CSD 

  Parameters
	drive_size:	pointer to a 32bits variable receiving the size

  Return:
	0:		no error
	other:	error
-------------------------------------------------------------------------------
*/
#define SD_DRIVE_SIZE
#ifdef SD_DRIVE_SIZE

/* CID / CSD: command, wait for the data token, 16 bytes, CRC16; read again when the token is missing or the CRC is wrong */
bool SdCard :: read_register(uint8_t cmd, const char *name, uint8_t *iob)
{
	for(int tries = 0; ; ) {
		uint8_t cardresp;
		bool got = false;
		uint16_t rx_crc = 0;

		ENTER_SAFE_SECTION
		cardresp = command(cmd, 0, 0);
		LEAVE_SAFE_SECTION
		if (cardresp == 0x00) /* R1 is fine: the data token follows after the access time of the card, which is no business of the interrupts */
			cardresp = sdio_wait_token(SD_TOKEN_MS);
		if (cardresp == 0xFE) {
			ENTER_SAFE_SECTION
			for(int i=0; i<16; i++) {
				iob[i] = SDIO_DATA;
			}
			rx_crc = (uint16_t)(SDIO_DATA << 8);
			rx_crc |= SDIO_DATA;
			LEAVE_SAFE_SECTION
			got = true;
		}

#ifndef SDIO_NO_CRC_CHECK
		if (got && sdio_crc16(iob, 16) != rx_crc) {
			sdio_crc_errors++;
			got = false;
			if (tries < SD_READ_RETRIES) {
				tries++;
				printf("[sd] %s: data CRC error, read again (try %d)\n", name, tries);
				continue;
			}
			sdio_crc_giveups++;
			printf("[sd] %s: data CRC error, giving up\n", name);
			return false;
		}
#else
		(void)rx_crc;
#endif
		if (got)
			return true;
		if (tries >= SD_READ_RETRIES)
			return false;
		tries++;
		printf("[sd] %s: no data token, read again (try %d)\n", name, tries);
	}
}

DRESULT SdCard :: get_drive_size(uint32_t* drive_size)
{
	uint8_t i, by;
	uint8_t iob[16];
	uint32_t c_size; /* 22 bits in a CSD 2.0 (a uint16_t cut the size of a card above 32 GB) */
    int sector_power;

    if (!settle(true)) { /* a card that is still busy from before is sent no command (CMD9, CMD10), as in read() and write() */
        *drive_size = 0L;
        return RES_NOTRDY;
    }
    if (read_register(CMDREADCID, "CID", iob)) {
		printf("CID: ");
		for(i=0; i < 16; i++) {
			printf(" %02x", iob[i]);
		} printf("\n");
	} else {
        printf("Failed to read Card ID.\n");
    }

    if (read_register(CMDREADCSD, "CSD", iob)) {
        printf("CSD:");
    	for( i=0; i<16; i++) {
    		printf(" %02x", iob[i]);
    	}
    	printf("\n");
    } else {
        printf("Failed to read CSD.\n");
        *drive_size = 0L;
        return RES_ERROR;
    }

    if((iob[0] & 0xC0) == 0) { // type 1.0 CSD
    	c_size = iob[6] & 0x03; // bits 1..0
    	c_size <<= 10;
    	c_size += (uint16_t)iob[7]<<2;
    	c_size += iob[8]>>6;
    
    	int read_bl_power = (int)(iob[5] & 0x0F);
        
    	by=iob[9] & 0x03;
    	by <<= 1;
    	by += iob[10] >> 7;
    	
        int c_size_power  = (int)(2+by);
        sector_power  = (c_size_power + read_bl_power) - 9; // divide by 512 to get sector count
        printf("read_bl_power = %d. size_power = %d. c_size = %u.\n", read_bl_power, c_size_power, (unsigned)c_size);
    } else { // assume 2.0 CSD
        c_size = (uint32_t)iob[9];
        c_size += ((uint32_t)iob[8]) << 8;
        c_size += ((uint32_t)(iob[7] & 0x3F)) << 16;
        sector_power = 10; // 512K per c_size, by definition. 512 bytes per sector, thus 2^10 sectors per c_size count
        printf("CSD 2.0: c_size = %u.\n", (unsigned)c_size);
    }

	/* 64 bits: the largest SDXC card (c_size 0x3FFFFF) has 2^32 sectors, which a 32-bit answer cannot say; it is given as the largest number there is (the driver's
	   addresses end there too, span_ok) */
	uint64_t sectors = (uint64_t)(c_size + 1) << sector_power;
	*drive_size = (sectors > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (uint32_t)sectors;
	return RES_OK;
}
#endif
