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
	fm->add_root_entry(sd_dev);
	xTaskCreate(poll_sdcard, "SD Card Manager", configMINIMAL_STACK_SIZE, this, PRIO_BACKGROUND, &task_handle );
}

void SdCardManager :: poll()
{
	int	sense = sdio_sense(); // doesn't cost much time to do it every time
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
				fm->sendEventToObservers(eNodeUpdated, "/", sd_dev->get_name());
		    } else {
		    	sd_card->set_state(e_device_no_media);
				fm->sendEventToObservers(eNodeUpdated, "/", sd_dev->get_name());
		    }
		    break;

		case e_device_no_media:
		    if(sense & SD_CARD_DETECT) { // insertion
		    	sd_card->set_state(e_device_not_ready);
				fm->sendEventToObservers(eNodeUpdated, "/", sd_dev->get_name());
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
					fm->sendEventToObservers(eNodeUpdated, "/", sd_dev->get_name());
				}
			} else {
				err_told = false;
				sd_card->set_state(e_device_ready);
                sd_dev->attach_disk(512); // block size
				fm->sendEventToObservers(eNodeUpdated, "/", sd_dev->get_name());
			}
			}
			break;
		
		case e_device_ready:
			if(!(sense & SD_CARD_DETECT)) { // removal
				fm->sendEventToObservers(eNodeMediaRemoved, "/", sd_dev->get_name());
				sd_dev->detach_disk();
				sd_card->set_state(e_device_no_media);
				fm->invalidate(sd_dev);
			} else if(sd_card->is_dead()) { // T322: the driver gave the card up (it did not answer CMD12 and did not start again): the volume goes, the start is tried again
				fm->sendEventToObservers(eNodeMediaRemoved, "/", sd_dev->get_name());
				sd_dev->detach_disk();
				sd_card->set_state(e_device_error);
				err_ms = now_ms();
				err_told = true;
				fm->invalidate(sd_dev);
			}
			break;

		case e_device_error:
			if(!(sense & SD_CARD_DETECT)) { // removal
				fm->sendEventToObservers(eNodeMediaRemoved, "/", sd_dev->get_name());
				sd_dev->detach_disk();
				sd_card->set_state(e_device_no_media);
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
