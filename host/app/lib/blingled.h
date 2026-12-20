// T290 D4: the keyboard LED chain (WS2812 on BLING_LED: the power lamp, host/bling_io.v) is dark from the host's configuration until the
// application enables it. The keyboard board announces itself once per power-on to the first light it sees; a host that sends frames from
// its configuration on takes that announce from a stock firmware started after it (#285). The application enables the chain when its menu
// is up, and before it starts one of our own cores.
#ifndef HOST_BLINGLED_H
#define HOST_BLINGLED_H

void bling_led_enable(void);

#endif
