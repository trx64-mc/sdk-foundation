// The SGTL5000, sound chip of the Ultimate 64 (Cyclone V): 48 kHz, 256 x Fs on MCLK, I2S in to the DAC and the line output, line input (the SID sockets) to the ADC.
// The register values are the ones of Gideon's codec_init (vendor/gideon/software/io/audio/codec.cc); his USB hub reset in the middle of it is left out: the gateware does that.
#include "i2c_drv.h"
#include "sgtl5000.h"
#include <stdio.h>

#define SGTL5000_ADDR 0x14

static const struct { uint16_t reg, value; } sgtl5000_setup[] = {
    { 0x0030, 0x4260 }, // ANA_POWER: the start-up supply stays on
    { 0x0034, 0x0800 }, // CLK_TOP_CTRL: the internal oscillator
    { 0x0030, 0x4A60 }, // ANA_POWER
    { 0x0028, 0x004E }, // REF_CTRL: VAG 0.9 V
    { 0x002C, 0x0304 }, // LINE_OUT_CTRL: 0.9 V
    { 0x0028, 0x004F }, // REF_CTRL: slow ramp
    { 0x003C, 0x1106 }, // SHORT_CTRL
    { 0x0030, 0x6AFF }, // ANA_POWER: DAC, ADC, line output
    { 0x0002, 0x0073 }, // DIG_POWER: I2S in and out, DAP, DAC, ADC
    { 0x002E, 0x0F0F }, // LINE_OUT_VOL
    { 0x0004, 0x0008 }, // CLK_CTRL: 48 kHz, MCLK = 256 x Fs
    { 0x000A, 0x0150 }, // SSS_CTRL: I2S to the DAC, ADC to I2S
    { 0x0010, 0x3C3C }, // DAC_VOL: 0 dB
    { 0x0020, 0x0100 }, // ANA_ADC_CTRL: -6 dB, the SIDs are loud
    { 0x0024, 0x0014 }, // ANA_CTRL: line input to the ADC, outputs on
    { 0x000E, 0x0200 }, // ADCDAC_CTRL: DAC unmuted
};

void sgtl5000_init(int channel)
{
    i2c->i2c_lock("sgtl5000");
    i2c->set_channel(channel);
    uint16_t id = i2c->i2c_read_word(SGTL5000_ADDR, 0x0000);
    if ((id >> 8) != 0xA0) {
        printf("SGTL5000: no answer (ID %04x)\n", id);
    } else {
        for (unsigned i = 0; i < sizeof(sgtl5000_setup) / sizeof(sgtl5000_setup[0]); i++) {
            i2c->i2c_write_word(SGTL5000_ADDR, sgtl5000_setup[i].reg, sgtl5000_setup[i].value);
        }
        printf("SGTL5000: ID %04x, set up\n", id);
    }
    i2c->i2c_unlock();
}
