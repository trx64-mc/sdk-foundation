// The base's side of the group `svc` (svc_local.h, T324 D10): a request is built as the network's reader builds it and handed to the function the network's routes call.
// The core gives rest_serve (rest.h rest_local_svc), the host webnet_serve (webnet.h webnet_local_svc).
#ifndef COREAPP_SVCLOCAL_H
#define COREAPP_SVCLOCAL_H

#include "httpreq.h"
#include "svc_local.h"

struct UicService;
struct UicClient;

struct LocalPort {
    void *user;
    int (*serve)(void *user, const HttpReq &q, char *out, int cap);        // the whole response of a ready request; -1: it does not fit
    int (*serve_bad)(const HttpReq &q, char *out, int cap);                // ... of one that did not become ready
    UicService *(*service)(void);                                          // the UI service, null while there is none
    int out_max;                                                           // the network's response buffer: the pages of a list are as long as there
};

class LocalSvc {
public:
    explicit LocalSvc(const LocalPort &p) : port_(p), client_(0), owner_(0) { }
    void set_user(void *user) { port_.user = user; }
    virtual int request(const char *method, const char *address, const char *body, char *out, int cap, int *status);
    virtual int event(int owner, char *out, int cap);                              // owner: the image that asks (libload.cc)
    virtual void drop(int owner);                                                  // the image goes: its events end

private:
    void close();
    LocalPort port_;
    UicClient *client_;                                                    // one application at a time has events
    int owner_;
};

// Every `yes` of a JSON object's text, or of a form or query, is made into a value that is none (svc_take_yes), in place.
void svclocal_no_yes(char *text);

#endif
