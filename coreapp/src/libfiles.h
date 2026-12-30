// The Library's file operations (fileops.cc): host-owned, over CoreFs and the selection the menu keeps in CoreCtx::lib.
#ifndef COREAPP_LIBFILES_H
#define COREAPP_LIBFILES_H

#include "ctx.h"
#include "ops.h"

void libfiles_register(OpRegistry &r);

// T389: the job of files.copy, files.move and files.delete. The operation makes the work list and answers; the menu task drives the job (uiapp.cc tick, the operation files.step) and is the
// only one that calls these. libfiles_job: "Copying", "Moving", "Deleting", or null when none runs.
const char *libfiles_job();
bool libfiles_question(char *text, int n, bool *all);      // the job waits for an answer: the target is there already. *all: more than one file can be hit
void libfiles_answer(int a);                               // 0 no (that file is left out), 1 yes, 2 yes to all
extern const char *(*libfiles_busy)();                     // why no job may start now (what is open at the board), null: it may

#endif
