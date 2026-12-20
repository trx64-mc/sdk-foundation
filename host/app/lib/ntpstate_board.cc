// T331 P5 (#436): the board's NTP state - CFG_NETWORK_NTP_EN of the "Network Settings" store, as network_config.cc reads it.
#include "ntpstate.h"
#include "network_config.h"

bool ntp_state_now(void)
{
    return networkConfig.cfg->get_value(CFG_NETWORK_NTP_EN) != 0;
}

void ntp_state_set(bool on)
{
    networkConfig.cfg->set_value(CFG_NETWORK_NTP_EN, on ? 1 : 0);
    networkConfig.cfg->write();
    networkConfig.cfg->effectuate();
}
