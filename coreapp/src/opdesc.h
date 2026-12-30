// T389 D3, 3.2: what the base says about its own operations, and the lists a client can ask a core for.
#ifndef COREAPP_OPDESC_H
#define COREAPP_OPDESC_H

#include "svc.h"

// Tells the service the descriptions of the base's operations (opdesc.cc) and the lists (svclists.cc).
void core_describe();

extern const SvcList core_lists[];
extern const int core_nlists;

// The running core has the cartridge port: the list `apps` leaves out an application that needs it where this is false (AppIndex::set_cart_port has the same value).
extern bool core_lists_cart_port;

#endif
