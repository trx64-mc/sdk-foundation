// The machine behind the host's applications (hostapps.h): the FreeRTOS heap, the instruction cache sweep and the call into a placed image, the tasks, the clock, the
// network and the files over the FileManager (coreapp/src/fm_fs.cc). Board code.
#ifndef HOST_HOSTAPPS_BOARD_H
#define HOST_HOSTAPPS_BOARD_H

#include "hostapps.h"

LibHost *hostapps_libhost(void);             // a new LibHost of the board for a loader of its own (the registry app, regaccess_board.cc): one per loader

// The host's applications, made once; the four calls are the screen's.
void hostapps_board_init(void (*note)(const char *text, bool bad), void (*ended)(const char *file), void (*host_action)(const char *path, int what),
                        void (*text_screen)(bool on));

#endif
