// T239.6 D10: the network settings of the Wi-Fi page are stored (the store's write goes to the flash): only the host's Wi-Fi flows call this, so it is the host's library and not the base's (wifinet.cc keeps the
// reads and the connection). The store is the one wifinet.cc reads (wifi_net_cfg_get).
#include "wifinet.h"
#include "config.h"
#include "hostcfg.h"
#include "network_interface.h"
#include "hosteth.h"
#include <string.h>

// The five fields into the store, saved in host.cfg and applied to the running interface. The answer is the save's: hostcfg_save says whether the section
// landed in host.cfg (ConfigStore::write gives no answer), so a page that says "(saved)" says it only when it is true. The interface takes the values either way.
static bool put(ConfigStore *s, const WifiNetCfg *c)
{
    s->set_value(CFG_NET_DHCP_EN, c->dhcp ? 1 : 0);
    s->set_string(CFG_NET_IP, c->ip);
    s->set_string(CFG_NET_NETMASK, c->netmask);
    s->set_string(CFG_NET_GATEWAY, c->gateway);
    s->set_string(CFG_NET_DNS, c->dns);
    const bool saved = hostcfg_save(s);
    if (saved) {
        s->set_need_flash_write(false);
    }
    s->effectuate();
    return saved;
}

bool wifi_net_cfg_set(const WifiNetCfg *c)
{
    ConfigStore *s = ConfigManager::getConfigManager()->find_store((uint32_t)0x57494649);
    return s && put(s, c);
}

// T328 D13: the same for the cable's store ("Ethernet Settings"). The read is here with the write so that the host has both of the store in one place.
static ConfigStore *eth_store()
{
    return ConfigManager::getConfigManager()->find_store((uint32_t)0x4E657477);
}

bool eth_net_cfg_get(WifiNetCfg *c)
{
    memset(c, 0, sizeof(*c));
    ConfigStore *s = eth_store();
    if (!s) {
        c->dhcp = true;
        return false;
    }
    c->dhcp = s->get_value(CFG_NET_DHCP_EN) != 0;
    strncpy(c->ip, s->get_string(CFG_NET_IP), sizeof(c->ip) - 1);
    strncpy(c->netmask, s->get_string(CFG_NET_NETMASK), sizeof(c->netmask) - 1);
    strncpy(c->gateway, s->get_string(CFG_NET_GATEWAY), sizeof(c->gateway) - 1);
    strncpy(c->dns, s->get_string(CFG_NET_DNS), sizeof(c->dns) - 1);
    return true;
}

bool eth_net_cfg_set(const WifiNetCfg *c)
{
    ConfigStore *s = eth_store();
    return s && put(s, c);
}
