// The write-back service for libraries as the kernel sees it (T239.3 D51, svc_wb.h; T354 step 2): the group api->wb (libsvc.cc) answers through this interface, and the loader (libload.cc) drops the medium of a released image
// through it. The saves block implements it (writeback.cc); an application without the block has none: LibLoader::set_wb is not called and every call of the group answers SVCWB_E_NOSERVICE.
#ifndef COREAPP_WBSVC_H
#define COREAPP_WBSVC_H

#include "ctx.h"
#include "svc_wb.h"

// A file of a library's writer (svc_wb.h): the base's CoreFile behind a handle; valid during the writer's call.
struct SvcWbFile {
    CoreFile *f;
};

// The owner is the slot LibLoader::owner_at names (a loaded image's code: that image; a linked library's: the calling task's scope);
// the medium a library registers is the service's one medium, so the base's own drivers and the libraries exclude each other.
class WbLibSvc {
public:
    virtual ~WbLibSvc() { }
    virtual int add(int owner, const SvcWbMedium *m) = 0;
    virtual int remove(int owner) = 0;
    virtual int write_now(int owner, char *msg, int msglen) = 0;
    virtual int pending(int owner) = 0;
    virtual void mark(uint32_t off, uint32_t len) = 0;         // of the library's medium only; callable from the interrupt
    virtual void mark_aux() = 0;
    virtual void drop_owner(int owner) = 0;                    // the image goes: Auto writes what is pending, then the medium is dropped
};

#endif
