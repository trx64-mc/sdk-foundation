#include "blingled.h"
#include "u2p.h"
#include <stdint.h>

// host/top.v bl_app_en: a write of 0xB1 to the last byte of the bling board's LED window (U2P_IO_BASE + 0x9FF). Anything else switches the chain off again.
#define BLING_LED_ENABLE (*(volatile uint8_t *)(U2P_IO_BASE + 0x09FF))

void bling_led_enable(void)
{
    BLING_LED_ENABLE = 0xB1;
}
