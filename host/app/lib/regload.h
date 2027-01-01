// T239.4.2 D9: the host's half of registry.u2a (regapp.h) without the board: loads the app with the base's loader (coreapp/src/libload.h), checks that it
// matches the host, hands out its client, and takes everything back when the screen closes. The board gives the LibHost and the file (regaccess_board.cc);
// tests/hostapp/test_regload.cc runs the refusals and the open over a model of the heap. This file also holds the host's definitions of RegClient's methods
// that are not inline (regload.cc): each is one call into the app's table, so the host links no regclient.cc.
#ifndef HOST_REGLOAD_H
#define HOST_REGLOAD_H

#include "regapp.h"
#include "libload.h"
#include "ops.h"

// The lines F5 shows. Missing and not matching come after regfix_run (regfix.h) found no .txu that carries this host's registry app.
#define REGLOAD_MISSING  "Registry app missing - copy the host update (.txu) to txu/ on a card or stick, then open F5 again"
#define REGLOAD_MISMATCH "Registry app does not match this host - copy the host update (.txu) to txu/ on a card or stick, then open F5 again"
#define REGLOAD_NO_ROOM  "Not enough memory for the registry app - restart the board, then try again"

enum RegLoadFail { RLF_NONE, RLF_MISSING, RLF_MISMATCH, RLF_NO_ROOM };   // why the last open() gave no client

class RegLoad {
public:
    // The loader is made here: make a RegLoad inside a LibLoader::Use(0), so the loader the service functions reached before is the one again afterwards.
    explicit RegLoad(LibHost *host);
    ~RegLoad();
    // The client of the app in `file` (null: the file is not there), over `env`. Null with one line in why (REGLOAD_*) when it cannot be had; the loader's own
    // words go to env.log. A second open while one is open gives the same client.
    RegClient *open(LibSource *file, RcEnv &env, char *why, int whylen);
    void close();                                       // T407 E12: the client goes back to the heap; the image stays until this RegLoad goes
    bool loaded() const { return handle_ >= 0; }        // the application is there: the next open() reads no file
    bool live() const { return rc_ != 0; }
    RegLoadFail failed() const { return fail_; }         // the last open(): RLF_NONE when it gave a client
    uint32_t held() const;                              // the bytes of the host's heap the app holds now (image and blocks)
    void attached(const RegApp *app) { app_ = app; }    // RegHost::attach, while open() runs the app
    const RegApp *app() const { return rc_ ? app_ : 0; }
    LibLoader *loader() { return &ld_; }

private:
    OpRegistry reg_;
    LibLoader ld_;
    int handle_;
    const RegApp *app_;
    RegClient *rc_;
    RegLoadFail fail_;
    void drop();
};

void regload_attach(const RegApp *app);                 // RegHost::attach: the table goes to the RegLoad whose open() runs

#endif
