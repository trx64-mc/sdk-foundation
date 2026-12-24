// The sound block (T354 step 2): the master Volume and the Tone preset every core with the host's audio_master has (volume.cc, tone.cc). The kernel names nothing of it: the table (libtab.h) asks it at the places
// the base had it before the cut - its operations after the picture's, its two rows after Picture, the mute when a freeze opens the menu and the stored Volume back when it closes. No global object with a constructor.
#include "libtab.h"
#include "volume.h"
#include "tone.h"
#include <stdio.h>

void sound_base_ops(OpRegistry &r, int slot)
{
    if (slot == BS_AUDIO) {
        volume_register(r);
        tone_register(r);
    }
}

const char *sound_extend(int slot, CoreDesc *d, Setting *store)
{
    if (slot != BS_AUDIO) {
        return 0;
    }
    const char *first = volume_extend(d, d, store);          // T160 D1: the master volume, after Picture
    const char *why = tone_extend(d, d, store);              // T189: the tone preset, after Volume
    if (first && why) {
        printf("[core] %s: %s\n", d->cor_name, first);       // the kernel prints the one it returns; the first of two reasons is told here
        return why;
    }
    return first ? first : why;
}

void sound_mute(CoreCtx *c, int mode)
{
    if (mode == MUTE_RESET) {
        volume_reset();
    } else {
        volume_freeze(c, mode == MUTE_ON);
    }
}

bool sound_muted(void)
{
    return volume_muted();
}
