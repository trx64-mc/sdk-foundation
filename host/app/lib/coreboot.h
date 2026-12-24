// What the host keeps of the start of a core (T84 D6, cut down by T284 H1): the staging addresses, the step numbers of the start screen,
// the millisecond clock and the check of the IPROG loader. A core starts by IPROG only (cfw.cc, legacy.cc); there is no partial load.
#ifndef HOST_COREBOOT_H
#define HOST_COREBOOT_H

#include <stdint.h>
#include "cor.h"
#include "bootcfg.h"

#define STAGE_APP_ADDR   0x03000000u   // the application image waits here (4 MiB)
#define STAGE_APP_MAX    0x00400000u
#define STAGE_BIT_ADDR  0x03400000u   // the bitstream waits here (up to 0x03C00000)
#define STAGE_BIT_MAX   0x00800000u
#define TRAMPOLINE_ADDR  0x03F00000u   // the copy routine runs from here, outside every target

// *why is this when the user aborted; the core is then untouched.
#define CORE_ABORTED "aborted"

// The steps of the start screen: the check, the copy to the flash drive, the core ready in it, the hand-over, the restart.
enum { STEP_VERIFY = 0, STEP_STAGE, STEP_READY, STEP_HANDOVER, STEP_JUMP, STEPS };

// Progress for the screen: step, percent, message (NULL = none). T356 D1: the percent is the place on the start's ONE bar, a running sum over the bytes the copy reads
// and writes (it never falls); PROGRESS_NONE: this step counts no bytes (the check of the flash, the settings, the hand-over, the restart): its text only, no bar, no number.
// A non-zero return asks to abort (RUN/STOP, Esc); it is honoured while that is still safe.
#define PROGRESS_NONE (-1)
typedef int (*core_progress_t)(int step, int percent, const char *msg, void *ctx);

// Milliseconds (ITU ms timer, unwrapped) for the timing logs.
uint32_t core_cycles(void);
#define CORE_CYC_PER_MS 1u        // core_cycles() counts milliseconds

// True when the layer-1 IPROG loader answers its ID byte (0x7A).
bool core_icap_present(void);

#endif
