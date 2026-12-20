// T239.4.2 S30: the registry client's stored setting, in host.cfg [Registry] as the host's other settings are (hostsetup.h, [Input] and [Start]). The board side is
// regsetup_board.cc; tests/hostapp/test_hostcfg.cc runs it on the real ConfigManager.
#ifndef HOST_REGSETUP_H
#define HOST_REGSETUP_H

// "Show test entries" (F8 tab 4 Registries; T239.4.2 D6): Off in a new installation and in a host.cfg without [Registry].
bool rs_show_test(void);
// Sets it and writes host.cfg; false when the write did not land (the value stays as it was).
bool rs_show_test_set(bool on);

#endif
