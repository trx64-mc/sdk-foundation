/*
 * sdcard_manager.h
 *
 *  Created on: Apr 6, 2010
 *      Author: Gideon
 */

#ifndef SDCARD_MANAGER_H_
#define SDCARD_MANAGER_H_

//#include "userinterface.h"
#include "filemanager.h"
#include "sd_card.h"
#include "file_device.h"
#include "FreeRTOS.h"
#include "task.h"

class SdCardManager //: public DeviceManager
{
	FileManager *fm;
	SdCard *sd_card;
	FileDevice *sd_dev;
	TaskHandle_t task_handle;
	uint32_t err_ms;   // T322: when the card went into e_device_error (ms); init is tried again SD_RETRY_MS later while the card is in
	bool     err_told; // the observers have been told about this error (a retry that fails again does not tell them again)
	uint32_t now_ms(void);
	void follow(int sense);                        // T415: "SD" is in the root listing only while the slot is not empty
	void tell(eFileManagerEventType e, int sense); // follow(), then the observers: who lists on the event sees the new listing
public:
	SdCardManager();
	~SdCardManager();

	void init(void);
	void poll(void);
};

extern SdCardManager sd_card_manager;

#endif /* SDCARD_MANAGER_H_ */
