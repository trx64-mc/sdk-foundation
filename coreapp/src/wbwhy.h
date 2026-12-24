// Why a flush of the media is asked for (the log and the bench say it). The kernel names the reason when it lets a medium go (boot.cc, power.cc, engines.cc: media_writeback); the saves
// block (writeback.h) is what acts on it.
#ifndef COREAPP_WBWHY_H
#define COREAPP_WBWHY_H

enum WbWhy { WB_WHY_RESET, WB_WHY_EJECT, WB_WHY_CORE, WB_WHY_POWER, WB_WHY_MENU, WB_WHY_TIMER };

#endif
