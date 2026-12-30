// T389 D3, 3.2: what the base says about its own operations, and the lists a client can ask a core for.
#ifndef COREAPP_OPDESC_H
#define COREAPP_OPDESC_H

#include "svc.h"
#include "appops.h"      // core_lists_cart_port

// Tells the service the descriptions of the base's operations (opdesc.cc) and the lists (svclists.cc).
void core_describe();

extern const SvcList core_lists[];
extern const int core_nlists;

#endif
