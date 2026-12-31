// T385 D2, D3, D6: the host's three rows LED 1, LED 2, LED 3 as the host application (F8) and the core application (HostCfgLayer, settings.h) both read them:
// host.cfg [LED] "LED 1" .. "LED 3", seven values, one register byte each. Header only, like hostshare.h. No core names (D24).
#ifndef LEDSHARE_H
#define LEDSHARE_H

#include <stdint.h>
#include <strings.h>

// D3: one byte for each case LED at U64_IO_BASE + LED_HOST_REG + n (n = 0..2 for LED 1..3): bit 7 = the byte counts (else the selector U64_CASELED_SELECT),
// bit 6 = inverted, bits 4:0 = source. Gateware before T385 keeps a plain byte there, a write does nothing.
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

#define LEDSHARE_SECTION "LED"
enum { LEDSHARE_VALUES = 7 };      // 0 is Auto, the default

// The labels of the values, in the order of ledshare_byte: what F8 shows, host.cfg holds and settings.set takes.
inline const char **ledshare_labels(void)
{
    static const char *t[LEDSHARE_VALUES] = { "Auto", "Off", "Power", "Drive", "Drive idle", "Hard disk", "Audio filter" };
    return t;
}

// The item of LED n (0..2) in [LED]; the same words are the title of its F8 row.
inline const char *ledshare_item(int n)
{
    static const char *const t[LED_HOST_COUNT] = { "LED 1", "LED 2", "LED 3" };
    return n >= 0 && n < LED_HOST_COUNT ? t[n] : "";
}

// The value with this label (any case), -1 none.
inline int ledshare_index(const char *label)
{
    for (int i = 0; label && i < LEDSHARE_VALUES; i++) {
        if (!strcasecmp(ledshare_labels()[i], label)) {
            return i;
        }
    }
    return -1;
}

// The register byte of value v; Auto for anything else.
inline uint8_t ledshare_byte(int v)
{
    static const uint8_t t[LEDSHARE_VALUES] = { LED_HOST_AUTO, LED_HOST_OFF, LED_HOST_POWER, LED_HOST_DRIVE, LED_HOST_DRIVE_IDLE, LED_HOST_HARD_DISK, LED_HOST_AUDIO_FILTER };
    return v >= 0 && v < LEDSHARE_VALUES ? t[v] : (uint8_t)LED_HOST_AUTO;
}

#endif
