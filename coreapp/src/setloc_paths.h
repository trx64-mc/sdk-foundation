// T358 D4: the literal folders and the paths of the files that STAY in the flash (setloc.h owns them; this header only holds the words, with no include, so a program with its own libc
// (the network drive library, the recovery program) can take them). A MOVE file has no literal path: ask setloc.h.
#ifndef COREAPP_SETLOC_PATHS_H
#define COREAPP_SETLOC_PATHS_H

#define SETLOC_FLASH       "/Flash"
#define SETLOC_FLASH_TRX   "/Flash/trx"          // the host's own folder in the flash
#define SETLOC_TRX         "trx"                 // the folder on any medium a MOVE file lies in: "our /trx folder with everything there" (Alex)
#define SETLOC_POINTER     "settings.ptr"        // the pointer's file, in SETLOC_FLASH_TRX
#define SETLOC_CACHES      "caches"              // T407: the folder in the MultiCore folder whose files are made again when they are gone
#define SETLOC_TOUR_DIR    "tours"               // SETLOC_TRX/tours: one <name>.toml per tour (wizard.h)

// The path of a STAY file, whole, for a string built at compile time (a log line, a member's name). A MOVE or SECRET file has no such macro.
#define SETLOC_RECOVERY_APP    SETLOC_FLASH_TRX "/hostrecovery.app"   // the recovery program's copy of the host: the start takes it when the host does not start (recovery.cc)
#define SETLOC_RECOVERY_NEW    SETLOC_FLASH_TRX "/hostrecovery.new"
#define SETLOC_RECOVERY_STAMP  SETLOC_FLASH_TRX "/hostrecovery.stm"
#define SETLOC_REGISTRY_APP    SETLOC_FLASH_TRX "/registry.u2a"       // a member of the .txu: the updater writes it, with the host it belongs to
#define SETLOC_NETDRIVES_APP   SETLOC_FLASH_TRX "/netdrives.u2a"


#endif
