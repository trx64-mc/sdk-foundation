// T159 D2: case LED 1 as the machine's drive LED. The gateware (the A1200 build) drives the "drive A activity" input of host/case_leds.v with
// "a drive motor runs, or the hard disk is accessed"; the application only selects that source once. The setting "LED Load Indicator" binds
// the operation led.load (0 On, 1 Off): On writes the selector LED 1 = drive A activity, LED 2 = On, once; Off writes nothing, except that it
// takes the selector back to On / On once if On wrote it (a latched selector cannot be unset, and LED 1 must not follow a drive the user no longer
// wants shown). A core without that setting never calls it and nothing is written.
#ifndef COREAPP_LEDLOAD_H
#define COREAPP_LEDLOAD_H

#include "ctx.h"

// The selector values of host/case_leds.v: LED 1 in the low nibble, LED 2 in the high nibble.
enum { LED_SRC_ON = 0, LED_SRC_DRIVE_A_ACT = 4 };

// T385 D2, D3: the host's choice, one byte for each case LED at U64_IO_BASE + LED_HOST_REG + n (n = 0..2 for LED 1..3): bit 7 = the byte counts (else the
// selector above), bit 6 = inverted, bits 4:0 = source. Gateware before T385 keeps a plain byte there, a write does nothing.
enum {
    LED_HOST_REG = 0x10, LED_HOST_COUNT = 3,
    LED_HOST_INVERT = 0x40,
    LED_HOST_AUTO = 0x00,          // as the core sets LED 1 and 2, LED 3 off
    LED_HOST_POWER = 0x80,
    LED_HOST_OFF = 0x81,
    LED_HOST_DRIVE = 0x84,         // drive_leds_n[0]
    LED_HOST_DRIVE_IDLE = 0x89,    // when LED_HOST_DRIVE does not light
    LED_HOST_HARD_DISK = 0x90,     // drive_leds_n[1]
    LED_HOST_AUDIO_FILTER = 0x91   // drive_leds_n[2], the machine's lamp
};

struct LedLoad {
    bool drive;            // the selector written by led.load is "LED 1 = drive A activity" (so Off has something to undo)
};

void ledload_set(CoreCtx *c, bool on);

#endif
