// T358 D2, D8: the start of the settings block on the board (setloc.h): the SetIo over the FileManager, the same for the host application and for every core application. The pointer is read once, before the first
// settings file (fm_setloc_ensure is idempotent and every first reader calls it: host.cfg's io, the network drives' start), the medium is found by its serial number, and the state is kept.
#ifndef COREAPP_FM_SETIO_H
#define COREAPP_FM_SETIO_H

#include "setloc.h"

// The volumes of all drives (D15), in drive order: "SD", "USB1" for a medium that is one volume, "SD/Part2" for each usable partition of one that has several; the serial is that partition's.
int fm_volumes(SetVolume *v, int max);
// Forgets what the list keeps (the next call reads the media again). The list follows the file manager's attach and detach of a disk by itself; this is for a caller that changed a medium behind its back.
void fm_volumes_forget(void);
// Does the volume `name` ("SD", "USB1", "SD/Part2") exist, and what is its serial number. False: no medium in the drive, or none the file manager mounts. One implementation for the host, the cores and the updater.
bool fm_medium_serial(const char *name, uint32_t *serial);

// A hook the application sets before the first call: it brings up the USB hardware (idempotent). Called once when the pointer names a stick, before the wait for it, because the stick enumerates only after that.
void fm_setloc_set_usb_up(void (*usb_up)(void));

// The host sets it (before the first settings file): a stick that is not there at the first look is waited for up to SETLOC_WAIT_AUTO_MS with a picture and a countdown (setloc_start_wait_ui);
// a core application sets none and waits SETLOC_WAIT_USB_MS without one.
void fm_setloc_set_wait_ui(SetWaitUi *ui);

// Reads the pointer and waits for its medium (SD: 2 s, USB: 6 s, or the host's wait with its picture: 15 s at most); once. Logs what it found and how long it took. Returns the state.
SetState fm_setloc_ensure(void);
// The medium that was missing at the start, looked for again: true when it is there now (the caller says what that means, see setloc_poll).
bool fm_setloc_poll(void);
// The secret files of the settings block (D5) are registered with the file manager as private (filemanager.h add_private_file): done by fm_setloc_ensure and fm_setloc_poll; a program that moves the settings calls it again.
void fm_setloc_protect_secrets(void);
// The SetIo itself, for what moves files (F8, the installer: later steps).
SetIo &fm_setio(void);

#endif
