#include <stdio.h>
#include <string.h>
#include <stdlib.h>
extern "C" {
	#include "itu.h"
	#include "dump_hex.h"
}
#include "integer.h"
#include "usb_scsi.h"
#include "filemanager.h"
#include "FreeRTOS.h"
#include "task.h"
#include "endianness.h"

uint8_t c_scsi_getmaxlun[] = { 0xA1, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00 };
uint8_t c_scsi_reset[]     = { 0x21, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

// T404 D7: the log line of an error rolls out, this stays until the next restart
static struct { int resets; int errors; int cmd; uint32_t sector; int code; } usb_stats;

static void usb_note_error(int cmd, uint32_t sector, int code)
{
	usb_stats.errors++;
	usb_stats.cmd = cmd;
	usb_stats.sector = sector;
	usb_stats.code = code;
}

/*********************************************************************
/ The driver is the "bridge" between the system and the device
/ and necessary device objects
/*********************************************************************/
#ifndef BOOTLOADER

// tester instance
FactoryRegistrator<UsbInterface *, UsbDriver *> scsi_tester(UsbInterface :: getUsbDriverFactory(), UsbScsiDriver :: test_driver);

UsbScsiDriver :: UsbScsiDriver(UsbInterface *intf) : UsbDriver(intf)
{
	poll_enable = false;
	current_lun = 0;
	max_lun = 0;
	file_manager = FileManager :: getFileManager();
	mutex = xSemaphoreCreateMutex();
	interface = intf;
	device = intf->getParentDevice();
	host = device->host;
	id = 0x0D08F00F;
	memset(&stick, 0, sizeof(stick));
	reset_pending = 0;
	sense_asc = 0;
	memset(failed_at, 0, sizeof(failed_at));
	memset(retry_wait, 0, sizeof(retry_wait));
	memset((void *)users, 0, sizeof(users));
	memset(down_pending, 0, sizeof(down_pending));
	dead = false;
	hurried = false;
}

UsbScsiDriver :: ~UsbScsiDriver()
{
	vSemaphoreDelete(mutex);    // T404 D9: a stick that is enumerated anew must not cost a semaphore each time

}

UsbDriver *UsbScsiDriver :: test_driver(UsbInterface *intf)
{
	//printf("** Test UsbScsiDriver **\n");
/*
	if (dev->num_interfaces < 1)
		return 0;
*/
	UsbDevice *dev = intf->getParentDevice();
	//printf("Dev class: %d\n", dev->device_descr.device_class);
	if((dev->device_descr.device_class != 0x08)&&(dev->device_descr.device_class != 0x00)) {
		//printf("Device is not mass storage..\n");
		return 0;
	}

	if(intf->getInterfaceDescriptor()->interface_class != 0x08) {
		// printf("Interface class is not mass storage. [%b]\n", intf->getInterfaceDescriptor()->interface_class);
		return 0;
	}
	if(intf->getInterfaceDescriptor()->protocol != 0x50) {
		printf("USB Mass Storage Protocol is not bulk only. [%b]\n", intf->getInterfaceDescriptor()->protocol);
		return 0;
	}
//	if(dev->interface_descr.sub_class != 0x06) {
//		printf("SubClass is not transparent SCSI. [%b]\n", dev->interface_descr.sub_class);
//		return false;
//	}
	// printf("** Mass storage device found **\n");
	return new UsbScsiDriver(intf);
}

int UsbScsiDriver :: get_max_lun(UsbDevice *dev)
{
    uint8_t dummy_buffer[8];

    int i = dev->host->control_exchange(&dev->control_pipe,
                                   c_scsi_getmaxlun, 8,
                                   dummy_buffer, 8);

    if (i != 1 || dummy_buffer[0] > 15)    // no answer leaves the byte as it was; there are 16 LUNs at most
        return 0;

    //printf("Got %d bytes. Max lun: %b\n", i, dummy_buffer[0]);
    return (int)dummy_buffer[0];
}

void UsbScsiDriver :: install(UsbInterface *intf)
{
	UsbDevice *dev = interface->getParentDevice();
	printf("Installing '%s %s'\n", dev->manufacturer, dev->product);

	dev->set_configuration(dev->get_device_config()->config_value);

	dev->set_interface(interface->getInterfaceDescriptor()->interface_number,
			interface->getInterfaceDescriptor()->alternate_setting);

	max_lun = get_max_lun(dev);
	//printf("max lun = %d\n", max_lun);

	// Initialize standard command structures
	memset(&cbw, 0, sizeof(cbw));
    cbw.signature[0] = 0x55;
    cbw.signature[1] = 0x53;
    cbw.signature[2] = 0x42;
    cbw.signature[3] = 0x43;


    if(dev) {
        struct t_endpoint_descriptor *bin = interface->find_endpoint(0x82);
        struct t_endpoint_descriptor *bout = interface->find_endpoint(0x02);
    	host = dev->host;
    	device = dev;
    	host->initialize_pipe(&bulk_in, dev, bin);
    	host->initialize_pipe(&bulk_out, dev, bout);
    }

	// T404 D9: enumerated anew by the hub: the wait goes on where the last driver of this port left it, and until the stick answers every try is short
	uint32_t since = 0;
	const uint32_t wait = hub() ? hub()->port_retry_wait(device->parent_port, &since) : 0;
	hurried = (wait != 0);

	// create a block device for each LUN
	for(int i=0;i<=max_lun;i++) {
		scsi_blk_dev[i] = new UsbScsi(this, i, max_lun);
		scsi_blk_dev[i]->reset();
		path_dev[i] = new FileDevice(scsi_blk_dev[i], scsi_blk_dev[i]->get_name(), scsi_blk_dev[i]->get_disp_name());

		// path_dev[i]->attach();
		state_copy[i] = scsi_blk_dev[i]->get_state(); // returns unknown, most likely! :)
		//printf("*** LUN = %d *** Initial state = %d ***\n", i, state_copy[i]);
		uint16_t now = getMsTimer();
		now += 500 + (i * 100);
		poll_interval[i] = now;
		media_seen[i] = false;
		file_manager->add_root_entry(path_dev[i]);
	}
	for (int i = 0; wait && i <= max_lun; i++) {
		retry_wait[i] = wait;
		failed_at[i] = xTaskGetTickCount();      // from here: an install that took over a minute does not count as a quiet minute
	}
	current_lun = 0;
	// printf("Now enabling poll.\n");
	poll_enable = true;
}

void UsbScsiDriver :: deinstall(UsbInterface *intf)
{
	// T404: file tasks may be inside this driver. Nothing they use is freed unless they are all out; else it all stays (a leak, not a crash).
	dead = true;
	for (int i = 0; i <= max_lun; i++) {
		scsi_blk_dev[i]->set_state(e_device_failed);
	}
	const bool locked = file_manager->try_lock(pdMS_TO_TICKS(5000));
	bool free_all = locked;
	for (int i = 0; locked && i <= max_lun; i++) {
		printf("DeInstalling SCSI Lun %d\n", i);
		const bool idle = path_dev[i]->wait_idle(pdMS_TO_TICKS(5000));
		file_manager->invalidate(path_dev[i]);      // the order of a removal in poll(): no open file, no volume, no drive slot left behind
		if (idle && path_dev[i]->wait_idle(pdMS_TO_TICKS(5000))) {
			path_dev[i]->release_volume();
			path_dev[i]->detach_disk();
		} else {
			free_all = false;
		}
		file_manager->remove_root_entry(path_dev[i]);
	}
	if (locked) {
		file_manager->end_try_lock();
	}
	for (int t = 0; t < 1000; t++) {                // 10 s
		bool in = false;
		for (int i = 0; i <= max_lun; i++) {
			in = in || busy(i);
		}
		if (!in) {
			break;
		}
		vTaskDelay(pdMS_TO_TICKS(10));
	}
	for (int i = 0; i <= max_lun; i++) {
		free_all = free_all && !busy(i);
	}
	if (!free_all) {
		printf("USB SCSI: still in use, the device is not freed\n");
		device->leaked = true;      // the driver, its block devices and the device itself stay
		return;
	}
	for (int i = 0; i <= max_lun; i++) {
		delete path_dev[i];
		delete scsi_blk_dev[i];
	}
}

void UsbScsiDriver :: enter(int lun)
{
	taskENTER_CRITICAL();
	users[lun]++;
	taskEXIT_CRITICAL();
}

void UsbScsiDriver :: leave(int lun)
{
	taskENTER_CRITICAL();
	users[lun]--;
	taskEXIT_CRITICAL();
}

// T404: the disk of a LUN goes. false = a file task is in the way, nothing was freed: poll() tries again
bool UsbScsiDriver :: take_down(int lun)
{
	if (!file_manager->try_lock(pdMS_TO_TICKS(50))) {
		return false;
	}
	// first: invalidate() already frees the volumes of a partitioned disk
	bool done = !busy(lun) && path_dev[lun]->wait_idle(pdMS_TO_TICKS(50));
	if (done) {
		file_manager->invalidate(path_dev[lun]);
		done = path_dev[lun]->wait_idle(pdMS_TO_TICKS(50));
	}
	if (done) {
		file_manager->sendEventToObservers(eNodeMediaRemoved, "/", path_dev[lun]->get_name());
		path_dev[lun]->release_volume();    // unmounted: a disk that returns would otherwise take one more of the ten drive slots
		path_dev[lun]->detach_disk();
	}
	file_manager->end_try_lock();
	return done;
}

void UsbScsiDriver :: poll(void)
{
	const int c_intervals[] = { 10,    // unknown
								250,   // no media
								20,    // not ready
								500,   // ready
								500, // error
								500 }; // failed
	UsbScsi *blk;
	t_device_state old_state, new_state;

    uint32_t capacity, block_size;

    if (!poll_enable)
    	return;

    // poll intervals are meant to lower the unnecessary
	// traffic on the USB bus.
    uint16_t now = getMsTimer();
    uint16_t passed_time = now - poll_interval[current_lun];
    // T404: not while a file task is in a transfer of this LUN
    const bool due = !busy(current_lun) && passed_time >= c_intervals[int(state_copy[current_lun])];
    if(due) {

    	poll_interval[current_lun] = now;
		if (down_pending[current_lun]) {
			down_pending[current_lun] = !take_down(current_lun);
		}
	}
    if(due && !down_pending[current_lun]) {
		blk = scsi_blk_dev[current_lun];
		old_state = state_copy[current_lun];
		if (blk->get_state() != e_device_failed) {
			blk->test_unit_ready();
			if (blk->get_state() == e_device_failed) {
				blk->retry_failed();    // one reset and one more try before the disk is given up
			}
		} else if (old_state == e_device_failed && xTaskGetTickCount() - failed_at[current_lun] >= retry_wait[current_lun]) {
			// T404 D4: a failed device is tried again, after 2, 4, 8, 16 and then every 30 s
			const TickType_t waited = retry_wait[current_lun];
			blk->retry_failed();
			failed_at[current_lun] = xTaskGetTickCount();
			retry_wait[current_lun] *= 2;
			if (retry_wait[current_lun] > pdMS_TO_TICKS(30000)) {
				retry_wait[current_lun] = pdMS_TO_TICKS(30000);
			}
			// D9: the tries after 2, 4 and 8 s were in vain: from now on the port is reset after each try
			if (blk->get_state() == e_device_failed && waited >= pdMS_TO_TICKS(8000)) {
				ask_port_reset(retry_wait[current_lun]);
			}
		}
		if (busy(current_lun)) {
			return;                     // a transfer began meanwhile: looked at again when it is over
		}
		new_state = blk->get_state();
		state_copy[current_lun] = new_state;

		if (new_state == e_device_failed && old_state != e_device_failed) {
			TickType_t t = xTaskGetTickCount();
			// the wait is short again only after a minute without a failure: one bad sector does not make an endless change of gone and back
			if (!retry_wait[current_lun] || t - failed_at[current_lun] >= pdMS_TO_TICKS(60000)) {
				retry_wait[current_lun] = pdMS_TO_TICKS(2000);
			}
			failed_at[current_lun] = t;
		}

		if (
				((new_state == e_device_failed) && (old_state != e_device_failed)) ||
				(media_seen[current_lun] && (new_state==e_device_no_media))
				) { // removal!
			//printf("Media seen[%d]=%d and new_state=%d. old_state=%d.\n", current_lun, media_seen[current_lun], new_state, old_state);
			media_seen[current_lun] = false;
			down_pending[current_lun] = !take_down(current_lun);
		}

		if(new_state == e_device_ready && !down_pending[current_lun]) {
			if(!media_seen[current_lun]) {
				if(blk->read_capacity(&capacity, &block_size) == RES_OK) {
					printf("Path Dev %p %p. Current lun %d. BS = %d. CAP = %d\n", path_dev, path_dev[current_lun], current_lun, block_size, capacity);
					path_dev[current_lun]->attach_disk(int(block_size));
					media_seen[current_lun] = true;
				} else {
					blk->set_state(e_device_error);
				}
			}
		}

		if(old_state != new_state) {
			file_manager->sendEventToObservers(eNodeUpdated, "/", path_dev[current_lun]->get_name());
		}
    }

    // cycle through the luns
	if(current_lun >= max_lun)
		current_lun = 0;
	else
		++current_lun;
}
	
#endif

/*********************************************************************/
/* The actual block device object, working on a usb device
/*********************************************************************/
UsbScsi :: UsbScsi(UsbScsiDriver *drv, int unit, int ml)
{
	initialized = true;
	driver = drv;
    lun = unit;
    max_lun = ml;
    removable = 0;
    block_size = 512;
    capacity = 0;
    no_more = false;
}

UsbScsi :: ~UsbScsi()
{
}

void UsbScsi :: reset(void)
{
    
	set_state(e_device_unknown);

    vTaskDelay(100); // wait 0.5 seconds? Why?
    inquiry();
    driver->request_sense(lun, true, false);
}

int UsbScsiDriver :: status_transport(int timeout, int retries)
{
	uint32_t *signature = (uint32_t *)stat_resp;
	*signature = 0;
	int len = 0;

	len = host->bulk_in(&bulk_in, stat_resp, 13, timeout, retries);

	if (len == -9) {
		return -9;          // the bus was busy, not an answer of the device
	}
	if((len != 13)||(stat_resp[0] != 0x55)||(stat_resp[1] != 0x53)||(stat_resp[2] != 0x42)||(stat_resp[3] != 0x53)) {
		printf("Invalid status (len = %d, signature = %8x)..\n", len, *signature);
		return -1;
	}
    if (stat_resp[12]) {
        printf("USBS reports error?\n");
        dump_hex_relative(stat_resp, 13);
    }

	return (int)stat_resp[12]; // OK, or other error
}

// T404 D1: the reset recovery of the Bulk-Only standard. control_exchange also returns 0 when the status stage got no answer, so the next command is the judge.
bool UsbScsiDriver :: recover(void)
{
	if (gone()) {
		return false;       // pulled out, or being taken away
	}
	if (!xSemaphoreTake(mutex, 5000)) {
		return false;
	}
	c_scsi_reset[4] = interface->getInterfaceDescriptor()->interface_number;
	int rst = host->control_exchange(&device->control_pipe, c_scsi_reset, 8, NULL, 0);
	int in = -9, out = -9;
	if (rst != -9) {
		// DevEP has lost the direction bit of the endpoint address
		in = device->unstall_pipe((uint8_t)((bulk_in.DevEP & 0x0F) | 0x80));
	}
	if (in != -9) {
		out = device->unstall_pipe((uint8_t)(bulk_out.DevEP & 0x0F));
	}
	bool done = (out != -9);
	if (done) {
		bulk_in.Command = 0;    // both toggles
		bulk_out.Command = 0;
		reset_pending = 0xFFFF; // the reset is the whole device's: every LUN
		usb_stats.resets++;
	}
	xSemaphoreGive(mutex);
	printf("USB SCSI: reset of the connection %s (%d %d %d)\n", done ? "done" : "not done, the bus is busy", rst, in, out);
	return done;
}

UsbDriver *UsbScsiDriver :: hub(void)
{
	return device->parent ? device->parent->interfaces[0]->getDriver() : 0;
}

// T404 D9: the reset is the whole device's: not while another LUN of it (a card reader) has a medium that works
void UsbScsiDriver :: ask_port_reset(uint32_t wait)
{
	for (int i = 0; i <= max_lun; i++) {
		if (scsi_blk_dev[i]->get_state() == e_device_ready) {
			return;
		}
	}
	if (hub()) {
		hub()->reenumerate_port(device->parent_port, wait);
	}
}

bool UsbScsiDriver :: take_attention(int lun)
{
	if (sense_asc != 0x29 || !(reset_pending & (1 << lun))) {
		return false;
	}
	answered(lun);
	return true;
}

int usb_stats_text(char *out, int cap)
{
	if (cap > 0) {
		out[0] = 0;
	}
	if (!usb_stats.errors && !usb_stats.resets) {
		return 0;
	}
	snprintf(out, cap, "%d errors, %d resets of the connection; last: command %x, sector %u, code %d", usb_stats.errors, usb_stats.resets, usb_stats.cmd,
	         (unsigned)usb_stats.sector, usb_stats.code);
	return strlen(out);
}

int UsbScsiDriver :: request_sense(int lun, bool debug, bool handle)
{
    if (!xSemaphoreTake(mutex, 5000)) {
    	printf("UsbScsiDriver unavailable (SR).\n");
    	return -9;
    }

	cbw.tag = ++id;
    cbw.data_length = cpu_to_32le(18);
    cbw.flags = CBW_IN;
    cbw.lun = (uint8_t)lun;
    cbw.cmd_length = 6; // windows uses 12!
    cbw.cmd[0] = 0x03; // REQUEST SENSE
    cbw.cmd[1] = uint8_t(lun << 5);
    cbw.cmd[2] = 0; // reserved
    cbw.cmd[3] = 0; // reserved
    cbw.cmd[4] = 18; // allocated return length
    cbw.cmd[5] = 0; // control (?)

    for(int i=6;i<16;i++)
    	cbw.cmd[i] = 0;
    
    sense_asc = 0;
    int outResult = host->bulk_out(&bulk_out, &cbw, 31, hurried ? 8000 : 20000, hurried ? 1 : 5);
    if (outResult == -9) {
    	xSemaphoreGive(mutex);
        return -9;
    }
    if (outResult != 31) {
        printf("Request sense command could not be sent.\n");
    	xSemaphoreGive(mutex);
        return -11;
    }
    int len = hurried ? host->bulk_in(&bulk_in, sense_data, 18, 8000, 1) : host->bulk_in(&bulk_in, sense_data, 18);

    if(debug && sense_data[2] != 0x06 && sense_data[2] != 0x02) {
        print_sense_error(sense_data);
        printf(" - "); //%d bytes sense data returned: ", len);
        for(int i=0;i<len;i++) {
            printf("%b ", sense_data[i]);
        }
        printf(")\n");
    }

	int retval = status_transport(160, 1); // 20 ms, 1 retry

	if (len == 18) {
        sense_asc = sense_data[12];
        scsi_blk_dev[lun]->handle_sense_error(sense_data);
	}
	xSemaphoreGive(mutex);
	return retval;
}

void UsbScsi :: handle_sense_error(uint8_t *sense_data)
{
	if(!sense_data[2]) {
		set_state(e_device_ready);
	} else {
		switch(sense_data[12]) {
		case 0x28:  // becoming ready
			set_state(e_device_not_ready);
			break;
		case 0x04:  // not ready
			set_state(e_device_not_ready);
			break;
		case 0x3A:  // no media			
			set_state(e_device_no_media);
			break;
		case 0x25: // LUN not supported
			printf("Logical Unit not supported (%d).\n", lun);
			// set_state(e_device_ready);
			break;
		default:
			printf("Unhandled sense code %b/%b.\n", sense_data[2], sense_data[12]);
		}
	}
}

// >= 0 the bytes of the data phase; -7 the command failed (sense fetched), -9 the bus was busy, SCSI_UNUSABLE (T376); everything else is a transport error
int UsbScsiDriver :: exec_command(int lun, int cmdlen, bool out, uint8_t *cmd, int datalen, uint8_t *data, bool debug, bool quick)
{
    if (!xSemaphoreTake(mutex, 5000)) {
    	printf("UsbScsiDriver unavailable (EX).\n");
    	return -9;
    }

    quick = quick || hurried;
    cbw.tag = ++id;
    cbw.data_length = cpu_to_32le(datalen);
    cbw.flags = (out)?CBW_OUT:CBW_IN;
    cbw.lun = (uint8_t)lun;
    cbw.cmd_length = cmdlen;
    memcpy(&cbw.cmd[0], cmd, cmdlen);
    
    /* CBW PHASE */
    uint8_t *b = (uint8_t *)&cbw;
    if(debug) {
        printf("Command: ");
        for(int i=0;i<31;i++) {
            printf("%b ", b[i]);
        } printf("\n");
    }
    int len = 0;
    int retval = 0;
    int st = host->bulk_out(&bulk_out, &cbw, 31, quick ? 8000 : 20000, quick ? 1 : 5);
    if (st == -9) {
    	xSemaphoreGive(mutex);
    	return -9;
    }
    if(st != 31) { // out failed.. terminate.
    	printf("USB SCSI: Out failed... Terminate.\n");
    	if (st == -4) {
            printf("Stalled Command Phase. Unstalling Endpoint\n");
            device->unstall_pipe((uint8_t)(bulk_out.DevEP & 0xFF));
            bulk_out.Command = 0; // reset toggle
    	}
    	retval = -6;
    }

    if (retval) {
    	xSemaphoreGive(mutex);
    	return retval;
    }

    // Check if the command is INQUIRY
    int timeout = quick ? 8000 : 24000; // 1 or 3 seconds
    int retries = quick ? 1 : 5;
    if(cmd[0] == 0x12) {
        timeout = 8000; // 1000 ms
        retries = 3;
    }

    /* DATA PHASE */
    if((data)&&(datalen)) {
    	if(out) {
			len = host->bulk_out(&bulk_out, data, datalen, timeout, retries);
            if (len == -4) { // Stall
                printf("Stalled Data Phase. Unstalling Endpoint\n");
                device->unstall_pipe((uint8_t)(bulk_out.DevEP & 0xFF));
                bulk_out.Command = 0; // reset toggle
                xSemaphoreGive(mutex);
                return -4;
            }
            if (len != datalen) {   // the device still waits for data: no status to fetch
                printf("USB SCSI: %d of %d bytes sent\n", len, datalen);
                xSemaphoreGive(mutex);
                return (len == -9) ? -9 : -5;
            }
    	} else { // in
			len = host->bulk_in(&bulk_in, data, datalen, timeout, retries);
		    if (len == -4) { // Stall
                printf("Stalled Data Phase. Unstalling Endpoint\n");
                device->unstall_pipe((uint8_t)((bulk_in.DevEP & 0x0F) | 0x80));
                bulk_in.Command = 0; // reset toggle
                xSemaphoreGive(mutex);
                return -4;
		    }
		    if (len == -9) {
                xSemaphoreGive(mutex);
                return -9;
		    }
		}
	}

    retval = len;

    /* STATUS PHASE */
    st = status_transport(timeout, retries);

    // #540: "success" alone does not say that the sectors came; a short answer must not be taken for data
    bool unusable = false;
    if (st >= 0 && data && datalen && (cmd[0] == 0x28 || cmd[0] == 0x2A)) {
        int j = bot_answer(stat_resp, cbw.tag, !out, data, len, (uint32_t)datalen, &stick, [&](uint8_t *) {
            printf("USB SCSI: status of an earlier command\n");
            return status_transport(timeout, retries) >= 0;
        });
        st = stat_resp[12];
        unusable = j == BOT_SHORT && !(out && bot_write_counts(stat_resp, len, (uint32_t)datalen, SCSI_TRIES, &stick));
        if (j == BOT_SHORT) {
            printf("USB SCSI: status %d, %d of %d bytes, %d called missing\n", st, len, datalen, (int)bot_le32(stat_resp + 8));
        }
    } else if (st == 0 && cmd[0] == 0x25) {
        bot_learn_capacity(stat_resp, len, &stick);
    }

	xSemaphoreGive(mutex);
	if(st == 1) {
        printf("Command issued:\n");
        dump_hex_relative(&cbw, 31);
        printf("Bytes transferred: %d\n", len);
		request_sense(lun, true, true);
		retval = -7;
	}
	if(unusable && st != 1) {
		retval = SCSI_UNUSABLE;
	}
	if(st == 2) {
		retval = -1;    // phase error: the standard asks for a reset of the connection
	}
	if(st < 0) {
		retval = st;
	}
	return retval; // if response ok, return number of bytes read or written
}

void UsbScsi :: inquiry(void)
{
    uint32_t resp_buffer[64];
    uint8_t *response = (uint8_t *)resp_buffer;

    int len, i;

    driver->getDevice()->get_pathname(name, 13);
    // create file system name
    if (max_lun) { // more than one lun?
    	sprintf(name + strlen(name), "L%d", lun);
    }

    removable = 1;
    disp_name[31] = 0;
    strncpy(disp_name, driver->getDevice()->product, 31);

    uint8_t inquiry_command[6] = { 0x12, 0, 0, 0, 36, 0 };
    if((len = driver->exec_command(lun, 6, false, inquiry_command, 36, response, false)) < 0) {
        printf("Inquiry failed. %d\n", len);
    	//initialized = false; // don't try again
    	return;
    }

    removable = 0;
    if(response[1] & 0x80) {
    	//printf("Removable device!\n");
    	removable = 1;
    }
    response[36] = 0;
    printf("Device: %s %s\n", (char *)&response[8], (removable)?"(Removable)":"");
    
    // copy display name
    char n[40];
    int j=0;
    for(int i=8;i<16;i++)
    	n[j++] = (char)response[i];
    n[j++] = ' ';
    for(int i=16;i<32;i++)
    	n[j++] = (char)response[i];
    n[j++] = 0;

    // Which of the strings is more informative?
    if (strlen(n) > strlen(disp_name)) {
        strcpy(disp_name, n);
    }
}

bool UsbScsi :: test_unit_ready(void)
{
    uint8_t response[32];
    int len, i;

    if(!initialized)
        return false;

    if (no_more) {
        no_more = false;
        return (driver->request_sense(lun, false, true) > 0);
    }
    uint8_t test_ready_command[12] = { 0x00, uint8_t(lun << 5), 0, 0, 0, 0,
                                          0, 0, 0, 0, 0, 0 };
    int res = driver->exec_command(lun, 6, true, test_ready_command, 0, NULL, false);
    if (res == -7) {
		return true; // handled by sense
	}
	if (res == -9) {
		return get_state() == e_device_ready;   // busy: nothing is known about the device
	}
	if(res >= 0) {
		driver->answered(lun);
		set_state(e_device_ready);
		return true;
	}
	if (driver->busy(lun)) {
		return get_state() == e_device_ready;   // a transfer is under way: its own result decides
	}
	printf("ERROR Testing Unit.. %d\n", res);
	usb_note_error(0, 0, res);
	no_more = true;
	set_state(e_device_failed);
	return false;
}

// T404 D4: a failed device: reset the connection, then TEST UNIT READY. Any answer that changes the state ends the failure.
void UsbScsi :: retry_failed(void)
{
	if (!driver->recover()) {
		return;
	}
	no_more = false;
	uint8_t cmd[6] = { 0x00, uint8_t(lun << 5), 0, 0, 0, 0 };
	for (int i = 0; i < 2; i++) {
		int res = driver->exec_command(lun, 6, true, cmd, 0, NULL, false, true);
		if (res >= 0) {
			driver->answered(lun);
			set_state(e_device_ready);
			return;
		}
		if (res != -9) {
			usb_note_error(0, 0, res);
		}
		if (res != -7 || !driver->take_attention(lun)) {
			return;
		}
	}
}

// T404 D2: one sector command. After a transport error the connection is reset and the SAME command repeated, SCSI_TRIES in all (T376's unusable answer is one of them), no new try after 10 s.
int UsbScsi :: transfer(bool out, uint8_t *cmd, uint8_t *buf, int bytes, uint32_t sector)
{
	const TickType_t t0 = xTaskGetTickCount();
	bool quick = false;
	bool attention = false;
	int result = 0;
	for (int i = 0; i < SCSI_TRIES; i++) {
		if (i && driver->gone()) {
			break;              // pulled, or given up by the hub: no repeat
		}
		result = driver->exec_command(lun, 10, out, cmd, bytes, buf, false, quick);
		if (result == bytes) {
			driver->answered(lun);
			break;
		}
		if (result == -9) {
			break;
		}
		usb_note_error(cmd[0], sector, result);
		if (i + 1 >= SCSI_TRIES || xTaskGetTickCount() - t0 >= pdMS_TO_TICKS(10000)) {
			break;
		}
		if (result == -7) {     // the device answered: repeated only once, and only for the "reset occurred" that our own reset caused
			if (attention || !driver->take_attention(lun)) {
				break;
			}
			attention = true;
		} else if (!(out && result == SCSI_UNUSABLE)) {     // a write called short had all its bytes taken: the same again, no reset (T376)
			if (!driver->recover()) {
				break;
			}
			quick = true;
		}
	}
	return result;
}

DRESULT UsbScsi :: read_capacity(uint32_t *num_blocks, uint32_t *blk_size)
{
    uint8_t buf[8];
    
    if(!initialized)
        return RES_NOTRDY;

	if(get_state() != e_device_ready)
        return RES_NOTRDY;

    uint8_t read_cap_command[] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    // printf("Read capacity.\n");
    int stat = driver->exec_command(lun, 10, false, read_cap_command, 8, (uint8_t *)buf, false);
    
    if(stat >= 0) {
    	*num_blocks = LD_DWORD_BE(&buf[0]);
        ++(*num_blocks);
        *blk_size = LD_DWORD_BE(&buf[4]);
        // printf("Block Size: %d. Num Blocks: %d\n", *blk_size, *num_blocks);
        this->block_size = int(*blk_size);
        this->capacity   = *num_blocks;

        if ((this->block_size < 0) || (this->block_size > 4096)) {
            return RES_PARERR;
        }
        return RES_OK;
    } else { // command failed
        printf("Read capacity failed.\n");
        return RES_ERROR;
    }
}

// #ifndef BOOTLOADER
#if 0
const char *sense_strings[] = {
 "No sense",
 "Recovered error",
 "Not ready",
 "Medium error",
 "Hardware error",
 "Illegal request",
 "Unit attention",
 "Data protect",
 "Blank check",
 "Vendor-specific",
 "Copy aborted",
 "Aborted command",
 "Equal",
 "Volume overflow",
 "Miscompare" };

struct t_sense_code
{
    uint8_t major, minor;
    const char *string;
};

struct t_sense_code sense_codes[] = {
    { 0x00, 0x00, "No additional sense information" },
    { 0x00, 0x01, "Filemark detected" },
    { 0x00, 0x02, "End-of-partitions/medium detected" },
    { 0x00, 0x03, "Setmark detected" },
    { 0x00, 0x04, "Beginning of partition/medium detected" },
    { 0x00, 0x05, "End-of-data detected" },
    { 0x00, 0x06, "I/O process terminated" },
    { 0x00, 0x11, "Audio play operation in progress" },
    { 0x00, 0x12, "Audio play operation paused" },
    { 0x00, 0x13, "Audio play operation successfully completed" },
    { 0x00, 0x14, "Audio play operation stopped due to error" },
    { 0x00, 0x15, "No current audio status to return" },
    { 0x01, 0x00, "No index/sector signal" },
    { 0x02, 0x00, "No seek complete" },
    { 0x03, 0x00, "Peripheral device write fault" },
    { 0x03, 0x01, "No write current" },
    { 0x03, 0x02, "Excessive write errors" },
    { 0x04, 0x00, "Logical unit not ready, cause not reportable" },
    { 0x04, 0x01, "Logical unit in process of becoming ready" },
    { 0x04, 0x02, "Logical unit not ready, initializing command required" },
    { 0x04, 0x03, "Logical unit not ready, manual intervention required" },
    { 0x04, 0x04, "Logical unit not ready, format in progress" },
    { 0x05, 0x00, "Logical unit does not respond to selection" },
    { 0x06, 0x00, "Reference position found" },
    { 0x07, 0x00, "Multiple peripheral devices selected" },
    { 0x08, 0x00, "Logical unit communication failure" },
    { 0x08, 0x01, "Logical unit communication time-out" },
    { 0x08, 0x02, "Logical unit communication parity error" },
    { 0x09, 0x00, "Track following error" },
    { 0x09, 0x01, "Tracking servo failure" },
    { 0x09, 0x02, "Focus servo failure" },
    { 0x09, 0x03, "Spindle servo failure" },
    { 0x0a, 0x00, "Error log overflow" },
    { 0x0c, 0x00, "Write error" },
    { 0x0c, 0x01, "Write error recovered with auto reallocation" },
    { 0x0c, 0x02, "Write error auto reallocation failed" },
    { 0x10, 0x00, "ID crc or ecc error" },
    { 0x11, 0x00, "Unrecovered read error" },
    { 0x11, 0x01, "Read retries exhausted" },
    { 0x11, 0x02, "Error too long to correct" },
    { 0x11, 0x03, "Multiple read errors" },
    { 0x11, 0x04, "Unrecovered read error�auto reallocate failed" },
    { 0x11, 0x05, "l-ec uncorrectable error" },
    { 0x11, 0x06, "circ unrecovered error" },
    { 0x11, 0x07, "Data resynchronization error" },
    { 0x11, 0x08, "Incomplete block read" },
    { 0x11, 0x09, "No gap found" },
    { 0x11, 0x0a, "Miscorrected error" },
    { 0x11, 0x0b, "Unrecovered read error�recommend reassignment" },
    { 0x11, 0x0c, "Unrecovered read error�recommend rewrite the data" },
    { 0x12, 0x00, "Address mark not found for ID field" },
    { 0x13, 0x00, "Address mark not found for data field" },
    { 0x14, 0x00, "Recorded entity not found" },
    { 0x14, 0x01, "Record not found" },
    { 0x14, 0x02, "Filemark or setmark not found" },
    { 0x14, 0x03, "End-of-data not found" },
    { 0x14, 0x04, "Block sequence error" },
    { 0x15, 0x00, "Random positioning error" },
    { 0x15, 0x01, "Mechanical positioning error" },
    { 0x15, 0x02, "Positioning error detected by read of medium" },
    { 0x16, 0x00, "Data synchronization mark error" },
    { 0x17, 0x00, "Recovered data with no error correction applied" },
    { 0x17, 0x01, "Recovered data with retries" },
    { 0x17, 0x02, "Recovered data with positive head offset" },
    { 0x17, 0x03, "Recovered data with negative head offset" },
    { 0x17, 0x04, "Recovered data with retries and/or circ applied" },
    { 0x17, 0x05, "Recovered data using previous sector ID" },
    { 0x17, 0x06, "Recovered data without ecc�data auto-reallocated" },
    { 0x17, 0x07, "Recovered data without ecc�recommend reassignment" },
    { 0x17, 0x08, "Recovered data without ecc�recommend rewrite" },
    { 0x18, 0x00, "Recovered data with error correction applied" },
    { 0x18, 0x01, "Recovered data with error correction and retries applied" },
    { 0x18, 0x02, "Recovered data�data auto-reallocated" },
    { 0x18, 0x03, "Recovered data with circ" },
    { 0x18, 0x04, "Recovered data with lec" },
    { 0x18, 0x05, "Recovered data�recommend reassignment" },
    { 0x18, 0x06, "Recovered data�recommend rewrite" },
    { 0x19, 0x00, "Defect list error" },
    { 0x19, 0x01, "Defect list not available" },
    { 0x19, 0x02, "Defect list error in primary list" },
    { 0x19, 0x03, "Defect list error in grown list" },
    { 0x1a, 0x00, "Parameter list length error" },
    { 0x1b, 0x00, "Synchronous data transfer error" },
    { 0x1c, 0x00, "Defect list not found" },
    { 0x1c, 0x01, "Primary defect list not found" },
    { 0x1c, 0x02, "Grown defect list not found" },
    { 0x1d, 0x00, "Miscompare during verify operation" },
    { 0x1e, 0x00, "Recovered ID with ecc" },
    { 0x20, 0x00, "Invalid command operation code" },
    { 0x21, 0x00, "Logical block address out of range" },
    { 0x21, 0x01, "Invalid element address" },
    { 0x22, 0x00, "Illegal function" },
    { 0x24, 0x00, "Invalid field in cdb" },
    { 0x25, 0x00, "Logical unit not supported" },
    { 0x26, 0x00, "Invalid field in parameter list" },
    { 0x26, 0x01, "Parameter not supported" },
    { 0x26, 0x02, "Parameter value invalid" },
    { 0x26, 0x03, "Threshold parameters not supported" },
    { 0x27, 0x00, "Write protected" },
    { 0x28, 0x00, "Not ready to ready transition (medium may have changed)" },
    { 0x28, 0x01, "Import or export element assessed" },
    { 0x29, 0x00, "Power on, reset, or bus device reset occurred" },
    { 0x2a, 0x00, "Parameters changed" },
    { 0x2a, 0x01, "Mode parameters changed" },
    { 0x2a, 0x02, "Log parameters changed" },
    { 0x2b, 0x00, "Copy cannot execute since host cannot disconnect" },
    { 0x2c, 0x00, "Command sequence error" },
    { 0x2c, 0x01, "Too many windows specified" },
    { 0x2f, 0x00, "Commands cleared by another initiator" },
    { 0x30, 0x00, "Incompatible medium installed" },
    { 0x30, 0x01, "Cannot read medium�unknown format" },
    { 0x30, 0x02, "Cannot read medium�incompatible format" },
    { 0x30, 0x03, "Cleaning cartridge installed" },
    { 0x31, 0x00, "Medium format corrupted" },
    { 0x32, 0x00, "No defect spare location available" },
    { 0x32, 0x01, "Defect list update failure" },
    { 0x33, 0x00, "Tape length error" },
    { 0x36, 0x00, "Ribbon, ink, or tower failure" },
    { 0x37, 0x00, "Rounded parameter" },
    { 0x39, 0x00, "Saving parameters not supported" },
    { 0x3a, 0x00, "Medium not present" },
    { 0x3b, 0x00, "Sequential positioning error" },
    { 0x3b, 0x01, "Tape position error at beginning-of-medium" },
    { 0x3b, 0x02, "Tape position error at end-of-medium" },
    { 0x3b, 0x03, "Tape or electronic vertical forms unit not ready" },
    { 0x3b, 0x04, "Slew failure" },
    { 0x3b, 0x05, "Paper jam" },
    { 0x3b, 0x06, "Failed to sense top-of-form" },
    { 0x3b, 0x07, "Failed to sense bottom-of-form" },
    { 0x3b, 0x08, "Reposition error" },
    { 0x3b, 0x09, "Read past end of medium" },
    { 0x3b, 0x0a, "Read past beginning of medium" },
    { 0x3b, 0x0b, "Position past end of medium" },
    { 0x3b, 0x0c, "Position past beginning of medium" },
    { 0x3b, 0x0d, "Medium destination element full" },
    { 0x3b, 0x0e, "Medium source element empty" },
    { 0x3d, 0x00, "Invalid bits in identify message" },
    { 0x3e, 0x00, "Logical unit has not self-configured yet" },
    { 0x3f, 0x00, "Target operation conditions have changed" },
    { 0x3f, 0x01, "Microcode has been changed" },
    { 0x3f, 0x02, "Changed operating definition" },
    { 0x3f, 0x03, "Inquiry data has changed" },
    { 0x40, 0x00, "RAM failure" },
    { 0x41, 0x00, "Data path failure" },
    { 0x42, 0x00, "Power-on or self-test failure" },
    { 0x43, 0x00, "Message error" },
    { 0x44, 0x00, "Internal target failure" },
    { 0x45, 0x00, "Select or reselect failure" },
    { 0x46, 0x00, "Unsuccessful soft reset" },
    { 0x47, 0x00, "SCSI parity error" },
    { 0x48, 0x00, "Initiator detected error message received" },
    { 0x49, 0x00, "Invalid message error" },
    { 0x4a, 0x00, "Command phase error" },
    { 0x4b, 0x00, "Data phase error" },
    { 0x4c, 0x00, "Logical unit failed self-configuration" },
    { 0x4e, 0x00, "Overlapped commands attempted" },
    { 0x50, 0x00, "Write append error" },
    { 0x50, 0x01, "Write append position error" },
    { 0x50, 0x02, "Position error related to timing" },
    { 0x51, 0x00, "Erase failure" },
    { 0x52, 0x00, "Cartridge fault" },
    { 0x53, 0x00, "Media load or eject failed" },
    { 0x53, 0x01, "Unload tape failure" },
    { 0x53, 0x02, "Medium removal prevented" },
    { 0x54, 0x00, "SCSI to host system interface failure" },
    { 0x55, 0x00, "System resource failure" },
    { 0x57, 0x00, "Unable to recover table of contents" },
    { 0x58, 0x00, "Generation does not exist" },
    { 0x59, 0x00, "Updated block read" },
    { 0x5A, 0x00, "Operator request or state change input (unspecified)" },
    { 0x5A, 0x01, "Operator medium removal request" },
    { 0x5A, 0x02, "Operator selected write protect" },
    { 0x5A, 0x02, "Operator selected write permit" },
    { 0x5B, 0x00, "Log exception" },
    { 0x5B, 0x01, "Threshold condition met" },
    { 0x5B, 0x02, "Log counter at maximum" },
    { 0x5B, 0x03, "Log list codes exhausted" },
    { 0x5C, 0x00, "RPL status change" },
    { 0x5C, 0x01, "Spindles synchronized" },
    { 0x5C, 0x02, "Spindles not synchronized" },
    { 0x60, 0x00, "Lamp failure" },
    { 0x61, 0x00, "Video acquisition error" },
    { 0x61, 0x01, "Unable to acquire video" },
    { 0x61, 0x02, "Out of focus" },
    { 0x62, 0x00, "Scan head positioning error" },
    { 0x63, 0x00, "End of user area encountered on this track" },
    { 0x64, 0x00, "Illegal mode for this track" },
	{ 0xFF, 0xFF, "End of list" } };

 
void UsbScsiDriver :: print_sense_error(uint8_t *sd)
{
	printf("Sense code: %b (%s)\n", sd[2], sense_strings[sd[2]] );
	for(int i=0; sense_codes[i].major != 0xFF; i++) {
		if((sense_codes[i].major == sd[12]) &&
		   (sense_codes[i].minor == sd[13])) {
		   printf("%s\n", sense_codes[i].string);
		   break;
		}
	}
}
#else
void UsbScsiDriver :: print_sense_error(uint8_t *sd)
{
	printf("Sense code: %b, (%b.%b)", sd[2], sd[12], sd[13]);
}
#endif

//=================================================
// Public Functions
//=================================================

DSTATUS UsbScsi :: init(void)
{
    if(!initialized)
        return STA_NODISK;
    
    //reset();
    
    return 0;
}

DSTATUS UsbScsi :: status(void)
{
    if(!initialized)
        return STA_NODISK;
    return RES_OK;
}

// T404: a file task inside the driver: poll() leaves the LUN alone, deinstall() frees nothing
struct UsbUse
{
    UsbScsiDriver *d;
    int lun;
    UsbUse(UsbScsiDriver *drv, int l) : d(drv), lun(l) { d->enter(lun); }
    ~UsbUse() { d->leave(lun); }
};

DRESULT UsbScsi :: read(uint8_t *buf, uint32_t sector, int num_sectors)
{
    if(!initialized)
        return RES_NOTRDY;

    UsbUse use(driver, lun);
	if(get_state() != e_device_ready)
        return RES_NOTRDY;

        // printf("Read USB sector: %d (%d).\n", sector, num_sectors);

	uint8_t read_10_command[] = { 0x28, uint8_t(lun << 5), 0,0,0,0, 0x00, 0, 0, 0 };
    read_10_command[8] = (uint8_t)num_sectors;
    read_10_command[7] = (uint8_t)(num_sectors >> 8);
    
    int len, stat_len;

    ioWrite8(ITU_USB_BUSY, 1);

    ST_DWORD_BE(&read_10_command[2], sector);
        
	int result = transfer(false, read_10_command, buf, block_size*num_sectors, sector);
	if (result != block_size*num_sectors) {
		ioWrite8(ITU_USB_BUSY, 0);
		printf("USB READ ERROR: Sector %d. Return: %d\n", sector, result);
		if (result != -9) {
			set_state(e_device_failed);
		}
		return RES_ERROR;
	}

	ioWrite8(ITU_USB_BUSY, 0);
    return RES_OK;
}

DRESULT UsbScsi :: write(const uint8_t *buf, uint32_t sector, int num_sectors)
{
    if(!initialized)
        return RES_NOTRDY;

    UsbUse use(driver, lun);
	if(get_state() != e_device_ready)
        return RES_NOTRDY;

    uint8_t write_10_command[] = { 0x2A, uint8_t(lun << 5), 0,0,0,0, 0x00, 0, 0, 0 };
    write_10_command[8] = (uint8_t)num_sectors;
    write_10_command[7] = (uint8_t)(num_sectors >> 8);
    
    int len, stat_len;

    ioWrite8(ITU_USB_BUSY, 1);

    //printf("USB: Writing %d sectors from %d.\n", num_sectors, sector);
	ST_DWORD_BE(&write_10_command[2], sector);

	len = transfer(true, write_10_command, (uint8_t *)buf, block_size*num_sectors, sector);
	if(len != block_size*num_sectors) {
		printf("USB WRITE ERROR: Sector %d. Return: %d\n", sector, len);
		ioWrite8(ITU_USB_BUSY, 0);
		if (len != -9) {
			set_state(e_device_failed);
		}
		return RES_ERROR;
	}
	ioWrite8(ITU_USB_BUSY, 0);
    return RES_OK;
}

DRESULT UsbScsi :: ioctl(uint8_t command, void *pdata)
{
    uint32_t *data = (uint32_t *)pdata;
    uint32_t dummy;
    DRESULT res;
    UsbUse use(driver, lun);

    switch(command) {
        case GET_SECTOR_COUNT:
            res = read_capacity(data, &dummy);
            return res;
        case GET_SECTOR_SIZE:
            return read_capacity(&dummy, data);
        case CTRL_SYNC:
            break;
        default:
            printf("IOCTL %d.\n", command);
            return RES_PARERR;
    }
    return RES_OK;

}
