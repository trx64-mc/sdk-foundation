// host/app/lib/trng.h - the true random generator of the host gateware (T239 D7, T239.4.2 P3)
#ifndef TRNG_H
#define TRNG_H
#include <stdint.h>
#include <stddef.h>
bool trng_ok(void);                      // the generator answers and no health test has failed
// One reader at a time: trng_read and trng_raw have no lock, and a read of +4..+6 does not take the word (only +7 does), so two
// callers at once would read the same samples. The only caller, mbedtls_hardware_poll in apps/registry/src/https.cc, runs under
// the HTTPS port's lock (try_lock in https_gate and https_get); a second caller needs a lock.
int trng_read(uint8_t *buf, size_t n);   // n random bytes into buf: n, or -1 when trng_ok() is false
// For the S6 capture (SP 800-90B 3.1.1 wants consecutive raw samples): one raw word into *w, 32 samples, the first in bit 0, not
// conditioned. 0: the word follows the word taken before it, no sample lost between them; 1: samples were lost between them
// (+2 b5 GAP); -1: no generator, a gateware before version 2 (no GAP), FAIL, or no word within the poll limit.
int trng_raw(uint32_t *w);
#endif
