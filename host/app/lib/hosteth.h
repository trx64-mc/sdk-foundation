// T328 D13: the Ethernet page's store, Gideon's "Ethernet Settings" (id 0x4E657477, network_interface.cc net_config: Use DHCP, Static IP / Netmask / Gateway / DNS), read and
// written as the WiFi store is (WifiNetCfg is the same five fields). set writes the store, saves it in host.cfg and applies it to the running interface: ConfigStore::effectuate()
// calls NetworkInterface::effectuate_settings(), which starts DHCP when it is not running, or stops it and sets the static address with the link up (network_interface.cc).
#ifndef HOST_HOSTETH_H
#define HOST_HOSTETH_H

#include "wifinet.h"

bool eth_net_cfg_get(WifiNetCfg *c);          // false: the store is not there (c is the defaults, DHCP on)
bool eth_net_cfg_set(const WifiNetCfg *c);    // false: no store, or host.cfg did not take it (hostwifi_cfg.cc; it writes the flash, so it is the host's library `flash`)

#endif
