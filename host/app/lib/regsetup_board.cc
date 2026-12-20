// T239.4.2 S30: the board side of regsetup.h - the store [Registry] of /Flash/trx/host.cfg (the T163 store, as [Input] in hostsetup_board.cc).
#include "regsetup.h"
#include "config.h"
#include "hostcfg.h"
#include "init_function.h"

#define CFG_REGISTRY_TEST 0x01
enum { TEST_OFF = 0, TEST_ON };
static const char *test_items[] = { "Off", "On" };

static struct t_cfg_definition registry_config[] = {
    { CFG_REGISTRY_TEST, CFG_TYPE_ENUM, "Show test entries", "%s", test_items, TEST_OFF, TEST_ON, TEST_OFF },
    { CFG_TYPE_END,      CFG_TYPE_END,  "",                  "",   NULL,       0,        0,       0 }
};

class HostRegistryConfig : ConfigurableObject {
public:
    void init()
    {
        cfg = ConfigManager :: getConfigManager()->register_store(0x48535420, "Registry", registry_config, this);
        cfg->set_effectuated();
    }
    bool show_test() { return cfg && cfg->get_value(CFG_REGISTRY_TEST) == TEST_ON; }
    bool set(bool on)
    {
        if (!cfg) {
            return false;
        }
        int old = cfg->get_value(CFG_REGISTRY_TEST);
        cfg->set_value(CFG_REGISTRY_TEST, on ? TEST_ON : TEST_OFF);
        bool ok = hostcfg_save(cfg);
        if (ok) {
            cfg->set_need_flash_write(false);
        } else {
            cfg->set_value(CFG_REGISTRY_TEST, old);             // not saved: the list keeps what host.cfg says (the row and the note say it failed)
        }
        return ok;
    }
};

static HostRegistryConfig hostRegistryConfig;
InitFunction init_hostregistrycfg("Host registry setting", [](void *, void *) { hostRegistryConfig.init(); }, NULL, NULL, 21);

bool rs_show_test(void) { return hostRegistryConfig.show_test(); }
bool rs_show_test_set(bool on) { return hostRegistryConfig.set(on); }
