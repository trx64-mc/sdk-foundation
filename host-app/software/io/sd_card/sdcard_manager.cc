/*
 * sdcard_manager.cc
 *
 *  Created on: Apr 6, 2010
 *      Author: Gideon
 */
#include "itu.h"
#include "dump_hex.h"
#include "sdcard_manager.h"

SdCardManager sd_card_manager;

static void poll_sdcard(void *param)
{
	SdCardManager *sdm = (SdCardManager *)param;
	while(1) {
		sdm->poll();
		vTaskDelay(20);
	}
}

SdCardManager :: SdCardManager(void)
{
	err_ms = 0;
	err_told = false;
	fm = FileManager :: getFileManager();
	init();
}

uint32_t SdCardManager :: now_ms(void)
{
	return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

SdCardManager :: ~SdCardManager()
{
	vTaskDelete(task_handle);
	fm->remove_root_entry(sd_dev);
	delete sd_dev;
	delete sd_card;
}

void SdCardManager :: init()
{
	sd_card = new SdCard; // block device
	sd_dev = new FileDevice(sd_card, "SD", "SD Card");
	follow(0); // before the first poll: not listed
	fm->add_root_entry(sd_dev);
	xTaskCreate(poll_sdcard, "SD Card Manager", configMINIMAL_STACK_SIZE, this, PRIO_BACKGROUND, &task_handle );
}

// T415: the entry "SD" of the root listing is hidden while the slot is empty. A card that is in and does not answer stays listed; "/SD" opens by its path either way.
void SdCardManager :: follow(int sense)
{
	const t_device_state s = sd_card->get_state();
	FileInfo *info = sd_dev->get_file_info();
	if (s == e_device_no_media || (s == e_device_unknown && !(sense & SD_CARD_DETECT))) {
		info->attrib |= AM_HID;
	} else {
		info->attrib &= ~AM_HID;
	}
}

void SdCardManager :: tell(eFileManagerEventType e, int sense)
{
	follow(sense);
	fm->sendEventToObservers(e, "/", sd_dev->get_name());
}

void SdCardManager :: poll()
{
	int	sense = sdio_sense(); // doesn't cost much time to do it every time
	follow(sense); // and on every round: a probe() that ran across a removal writes the attribute
	switch(sd_card->get_state()) {
		case e_device_unknown: // boot state
		    if(sense & SD_CARD_DETECT) {
				DSTATUS ist = sd_card->init(); // initialize card
				if(ist & SD_STA_LOCKED) // the lock of the card was not free (another task is busy with it): the card was not looked at, ask again
					break;
				if(ist) {
					sd_card->set_state(e_device_error);
					err_ms = now_ms();
					err_told = true;
				} else { // initial insertion
					sd_card->set_state(e_device_ready);
                    sd_dev->attach_disk(512); // block size
				}
				tell(eNodeUpdated, sense);
		    } else {
		    	sd_card->set_state(e_device_no_media);
				tell(eNodeUpdated, sense);
		    }
		    break;

		case e_device_no_media:
		    if(sense & SD_CARD_DETECT) { // insertion
		    	sd_card->set_state(e_device_not_ready);
				tell(eNodeUpdated, sense);
		    }
		    break;

		case e_device_not_ready:
			vTaskDelay(50);
			{
			DSTATUS ist = sd_card->init(); // initialize card
			if(ist & SD_STA_LOCKED) // not the card's fault: the state stays, the next poll tries again
				break;
			if(ist) {
				sd_card->set_state(e_device_error);
				err_ms = now_ms();
				if(!err_told) { // a retry that fails again is not news
					err_told = true;
					tell(eNodeUpdated, sense);
				}
			} else {
				err_told = false;
				sd_card->set_state(e_device_ready);
                sd_dev->attach_disk(512); // block size
				tell(eNodeUpdated, sense);
			}
			}
			break;
		
		case e_device_ready:
			if(!(sense & SD_CARD_DETECT)) { // removal
				sd_card->set_state(e_device_no_media);
				tell(eNodeMediaRemoved, sense);
				sd_dev->detach_disk();
				fm->invalidate(sd_dev);
			} else if(sd_card->is_dead()) { // T322: the driver gave the card up (it did not answer CMD12 and did not start again): the volume goes, the start is tried again
				sd_card->set_state(e_device_error);
				tell(eNodeMediaRemoved, sense);
				sd_dev->detach_disk();
				err_ms = now_ms();
				err_told = true;
				fm->invalidate(sd_dev);
			}
			break;

		case e_device_error:
			if(!(sense & SD_CARD_DETECT)) { // removal
				sd_card->set_state(e_device_no_media);
				tell(eNodeMediaRemoved, sense);
				sd_dev->detach_disk();
				fm->invalidate(sd_dev);
				err_told = false;
			} else if(now_ms() - err_ms >= SD_RETRY_MS) { // T322: the way back without taking the card out: init again every few seconds while it is in
				sd_card->set_state(e_device_not_ready);
			}
			break;
			
		default:
			sd_card->set_state(e_device_unknown);
	}
}
