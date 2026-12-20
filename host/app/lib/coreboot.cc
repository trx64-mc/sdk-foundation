#include "coreboot.h"
#include "itu.h"

// T284 H1: no partition, no ICAP partial load, no decouple: a core starts only by IPROG (cfw.cc, legacy.cc). What stays here is the
// millisecond clock of the start logs and the check that the IPROG loader of layer 1 answers.

// ICAP loader of layer 1: the IPROG registers (ID, data, enable, word count) that cfw.cc and legacy.cc use
#define ICAP_ID      (*(volatile uint8_t *)0x10060600)

// Milliseconds from the ITU's free-running 16-bit ms counter (itu.c getMsTimer, the one the SD driver and the
// USB code time with), unwrapped to 32 bits; it must be read at least every 65 s. (The CPU's mcycle CSR
// does not count in this core: the first board run measured 0 ms for every step.)
uint32_t core_cycles(void)
{
    static uint16_t last;
    static uint32_t hi;
    uint16_t now = getMsTimer();
    if (now < last) {
        hi += 0x10000;
    }
    last = now;
    return hi + now;
}

bool core_icap_present(void)
{
    return ICAP_ID == 0x7A;
}
