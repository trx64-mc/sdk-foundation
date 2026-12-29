// What the boot menu checks of an entry (T101 S10, T115 section 7, T284). Pure code: the file system comes through StartFs, so the bench
// counts every byte read and every call and the board runs the same code over the FileManager (hostui.cc).
//
// A .cor that is no large core is a partial core of 0.3.x and is refused (EC_PARTIAL). A large .cor and a .cfw are entries of their own (hc_is_full, cfw.cc);
// of these only the directory entry is read here (startcheck_firmware).
//   at START startcheck_entry: the package header (cor_probe: manifest). No part is read, no directory is listed, nothing is searched for.
#ifndef HOST_STARTCHECK_H
#define HOST_STARTCHECK_H

#include <stdint.h>
#include "bootcfg.h"
#include "cor.h"

struct FileStat {
    uint32_t size;
    uint32_t mtime;           // FAT date << 16 | time
};

class StartFs {
public:
    virtual ~StartFs() { }
    virtual bool stat(const char *path, FileStat *st) = 0;
    virtual CorSource *open(const char *path) = 0;     // NULL = cannot open; the caller deletes it
    virtual int list(const char *dir) = 0;             // a directory listing. NEVER called by the start check; it is here so the bench can prove that
};

enum EntryCheck {
    EC_OK,            // size and mtime are the ones stored
    EC_CHANGED,       // the file is not what the entry stored
    EC_MISSING,       // no such file
    EC_BAD,           // not a package (or unreadable)
    EC_PARTIAL,       // T284 S3: a partial core of 0.3.x: this host starts large cores only
    EC_UNCHECKED,     // an entry from an older boot.cfg: no mtime stored yet (startcheck_migrate stores size and mtime once)
    EC_LARGE,         // a large core: the firmware way (startcheck_firmware) goes on with it
    EC_UNREAD         // the file is there and could not be read: a card that is just coming up, or a bad one
};

// What a .cor entry is, in ONE look: whether the file is there and which kind it is come from the same open. Two looks can contradict each other while the card comes up, and a good
// core was refused at power-on that way (found by DarkUni, 2026-12-26). ci receives the header (name and version of a partial core), st the directory entry. Reads the
// header and the manifest, nothing else. EC_MISSING, EC_LARGE, EC_PARTIAL (a partial core of 0.3.x), EC_UNREAD or EC_BAD (not a package).
EntryCheck startcheck_entry(const BootEntry &e, StartFs &fs, CorInfo &ci, FileStat &st);

// A .cfw entry or a large .cor (its content is parsed by cfw.cc, not here): only the directory entry. EC_OK, EC_CHANGED, EC_MISSING or EC_UNCHECKED.
EntryCheck startcheck_firmware(const BootEntry &e, StartFs &fs, FileStat &st);

// An entry without mtime: size and mtime of the file are stored (no hash, no header digest). True if the entry now carries the fields; false leaves it as it was.
bool startcheck_migrate(BootEntry &e, StartFs &fs);

#endif
