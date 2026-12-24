// T358 D4: the core application's access for setloc.h: a SetIo over the CoreFs (fsif.h). The board's CoreFs refuses a write under /flash (fsif.h), so a core reads its settings through
// this and the save of a MOVE file lies where the pointer says. A CoreFs cannot tell "not there" from "not readable" in load(): every failure is -1 (the callers of a core only ask n > 0).
#ifndef COREAPP_SETLOC_COREFS_H
#define COREAPP_SETLOC_COREFS_H

#include "setloc.h"
#include "fsif.h"

class SetIoCoreFs : public SetIo {
    CoreFs *fs_;
public:
    explicit SetIoCoreFs(CoreFs *fs) : fs_(fs) { }
    int read(const char *path, char *buf, int max) override { return fs_ ? fs_->load(path, buf, (uint32_t)max) : -1; }
    int read_at(const char *path, uint32_t off, void *buf, int n) override
    {
        CoreFile *f = fs_ ? fs_->open(path, false) : 0;
        if (!f) {
            return -1;
        }
        bool ok = f->read(off, buf, (uint32_t)n);
        fs_->close(f);
        return ok ? n : -1;
    }
    bool write(const char *dir, const char *name, const void *buf, int len) override
    {
        char p[SETLOC_PATH_MAX * 2];
        if (!fs_ || snprintf(p, sizeof(p), "%s/%s", dir, name) >= (int)sizeof(p)) {
            return false;
        }
        fs_->mkdir(dir);
        return fs_->save(p, buf, (uint32_t)len);
    }
    bool exists(const char *path) override { uint64_t sz; bool d; return fs_ && fs_->stat(path, &sz, &d); }
    bool remove(const char *path) override { return fs_ && fs_->remove(path); }
};

#endif
