// T239.4.2 P3: trng.h on the host gateware's true random generator (host/trng.v, 0x10060920, region r_trng of ultimate_sys.vhd):
// +0 reads 0x52, +1 the version, +2 status (b0 READY, b1 FAIL, b5 GAP from version 2), +4..+7 a word of 32 raw samples, the read of
// +7 takes it.
// The raw samples are assumed to carry 0.5 bit of min-entropy each (the cut-offs of the gateware's health tests rest on it,
// T239.4.2 section 5). Each 32 bytes handed out are the SHA-256 of RAW_WORDS fresh words: 640 samples, 320 bits under that
// assumption, 64 more than the 256 bits of the output (SP 800-90B 3.1.5.1.2).
#include "trng.h"
#include "sha256.h"
#include <limits.h>
#include <string.h>

#ifndef TRNG_REG   // tests/hostapp/test_trng.cc puts a register model here
#define TRNG_REG(o) (*(volatile uint8_t *)(0x10060920 + (o)))
#include "FreeRTOS.h"
#include "task.h"
namespace {
volatile bool g_reading;
void turn_take(void)
{
    for (;;) {
        portENTER_CRITICAL();
        const bool mine = !g_reading;
        g_reading = true;
        portEXIT_CRITICAL();
        if (mine) {
            return;
        }
        vTaskDelay(1);
    }
}
void turn_give(void) { g_reading = false; }
}
#else
static void turn_take(void) { }
static void turn_give(void) { }
#endif

namespace {
const uint8_t TRNG_ID = 0x52, ST_READY = 0x01, ST_FAIL = 0x02, ST_GAP = 0x20;
const uint8_t GAP_VERSION = 2;   // +1: the first version with GAP (+2 b5, T239.4.2 section 5 B6)
const int RAW_WORDS = 20;
// A word takes 32 samples of 128 clocks (41 us), the first one 1.3 ms more for the start-up test: 1,000,000 status reads are far
// more than that at any bus speed, and they bound the wait, so a generator that stops answering returns -1 instead of hanging.
const uint32_t POLLS = 1000000;

// one word; *status = the status that showed READY (its b5 GAP belongs to this word)
bool raw_word(uint32_t *w, uint8_t *status)
{
    for (uint32_t i = 0; i < POLLS; i++) {
        uint8_t st = TRNG_REG(2);
        if (st & ST_FAIL) {
            return false;
        }
        if (st & ST_READY) {
            uint32_t v = TRNG_REG(4);
            v |= (uint32_t)TRNG_REG(5) << 8;
            v |= (uint32_t)TRNG_REG(6) << 16;
            v |= (uint32_t)TRNG_REG(7) << 24;           // +7 last: its read takes the word
            // FAIL can rise after the status read, and the data bytes read after it are 0; it stays until reset, so a status read
            // after +7 sees it (T239.4.2 section 5 B6)
            if (TRNG_REG(2) & ST_FAIL) {
                return false;
            }
            *w = v;
            *status = st;
            return true;
        }
    }
    return false;
}
}

bool trng_ok(void)
{
    // a host gateware without the generator reads 0 at +0 (ultimate_sys answers every undecoded byte with 0)
    return TRNG_REG(0) == TRNG_ID && !(TRNG_REG(2) & ST_FAIL);
}

int trng_read(uint8_t *buf, size_t n)
{
    if (!trng_ok() || n > (size_t)INT_MAX || (n && !buf)) {
        return -1;
    }
    turn_take();
    size_t done = 0;
    while (done < n) {
        sha256_t c;
        sha256_init(&c);
        for (int i = 0; i < RAW_WORDS; i++) {
            uint32_t w;
            uint8_t st;
            if (!raw_word(&w, &st)) {
                turn_give();
                memset(buf, 0, n);
                return -1;
            }
            sha256_update(&c, &w, sizeof(w));
        }
        uint8_t d[32];
        sha256_final(&c, d);
        size_t k = n - done < sizeof(d) ? n - done : sizeof(d);
        memcpy(buf + done, d, k);
        done += k;
    }
    turn_give();
    return (int)n;
}

int trng_raw(uint32_t *w)
{
    // a gateware before version 2 reads GAP as 0 and could not tell a lost sample
    if (!w || TRNG_REG(0) != TRNG_ID || TRNG_REG(1) < GAP_VERSION) {
        return -1;
    }
    uint8_t st;
    if (!raw_word(w, &st)) {
        return -1;
    }
    return (st & ST_GAP) ? 1 : 0;
}
