#ifndef USBSCSI_H
#define USBSCSI_H

#include "usb_base.h"
#include "usb_device.h"
#include "usb_bot.h"
#include "blockdev.h"
#include "file_device.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"

struct t_cbw
{
    uint8_t  signature[4];
    uint32_t tag;
    uint32_t data_length;
    uint8_t  flags;
    uint8_t  lun;
    uint8_t  cmd_length;
    uint8_t  cmd[16];
};

#define CBW_IN  0x80
#define CBW_OUT 0x00

#define SCSI_UNUSABLE (-8)      // #540: the stick answered, but the sectors did not all come: the same command again, at most SCSI_TRIES times
#ifndef SCSI_TRIES
#define SCSI_TRIES 3            // T404 D2: tries of one sector command in all, after a transport error too
#endif

class UsbScsi;
class FileManager;

#ifndef BOOTLOADER
class UsbScsiDriver : public UsbDriver
{
	bool poll_enable;
	FileManager *file_manager;
	FileDevice *path_dev[16];
	UsbScsi *scsi_blk_dev[16];
	t_device_state state_copy[16];
	uint16_t poll_interval[16];
	bool media_seen[16];
	SemaphoreHandle_t mutex;
	
	int max_lun;
	int current_lun;
    int get_max_lun(UsbDevice *dev);
    uint16_t      reset_pending;    // T404 D2: the LUNs that have not answered since our last reset of the connection: a "power on or reset" sense is ours
    uint8_t       sense_asc;        // the additional sense code of the last REQUEST SENSE, 0 = none came
    TickType_t    failed_at[16];    // T404 D4: when a failed LUN failed or was last tried, and how long until the next try
    TickType_t    retry_wait[16];
    volatile int  users[16];        // T404: file tasks inside read(), write(), ioctl()
    bool          down_pending[16]; // a disk that could not be taken away yet
    volatile bool dead;             // deinstall() has begun
    bool          hurried;          // enumerated anew by the hub and no answer yet: short tries
    bool take_down(int lun);

    uint32_t      id;
    BotStick      stick;            // #540: what this stick's answers are worth (usb_bot.h)
    struct t_pipe bulk_in;
    struct t_pipe bulk_out;
    uint8_t       stat_resp[32];
    uint8_t       sense_data[32];
    struct t_cbw    cbw;

    UsbDriver *hub(void);           // T404 D9: the driver of the hub the device sits on, 0 = none
    void ask_port_reset(uint32_t wait);

    UsbDevice *device;
    UsbInterface *interface;
    UsbBase *host;
public:

    static UsbDriver *test_driver(UsbInterface *dev);
	UsbScsiDriver(UsbInterface *intf);
	~UsbScsiDriver();

	UsbDevice  *getDevice(void) { return device; }
	void install(UsbInterface *dev);
	void deinstall(UsbInterface *dev);
	void poll(void);

    int status_transport(int, int);
    virtual int  request_sense(int lun, bool debug = false, bool handle = false);
    // quick: a try after a reset of the connection, about 1 s and one retry per transfer
    virtual int  exec_command(int lun, int cmdlen, bool out, uint8_t *cmd, int resplen, uint8_t *response, bool debug = false, bool quick = false);
    virtual bool recover(void);     // T404 D1: false = nothing was done (the device is gone, or the bus is busy)
    bool take_attention(int lun);
    bool gone(void) { return dead || device->disabled; }
    void answered(int lun) { reset_pending &= ~(1 << lun); hurried = false; }
    void enter(int lun);
    void leave(int lun);
    bool busy(int lun) { return users[lun] > 0; }
    bool is_leaked(void) { return device->leaked; }
	void print_sense_error(uint8_t *);
};

// T404 D7: resets of the connection and the last USB error, for the bug report. Returns the length, 0 = nothing happened.
int usb_stats_text(char *out, int cap);
#endif

class UsbScsi : public BlockDevice
{
    bool       initialized;
    UsbScsiDriver *driver;
    bool       no_more;
    int        lun;
    int		   max_lun;
    int		   removable;
    uint32_t      capacity;
    int        block_size;
    int transfer(bool out, uint8_t *cmd, uint8_t *buf, int bytes, uint32_t sector);

    char	   name[16];
    char       disp_name[32];
    
public:
    UsbScsi(UsbScsiDriver *drv, int unit, int max_lun);
    ~UsbScsi();

    void reset(void);
    char *get_name(void) { return name; }
    char *get_disp_name(void) { return disp_name; }

    void inquiry(void);
	bool test_unit_ready(void);
    void retry_failed(void);        // T404 D4
    void handle_sense_error(uint8_t *);
    DRESULT read_capacity(uint32_t *num_blocks, uint32_t *block_size);

    DSTATUS init(void);
    DSTATUS status(void);
    DRESULT read(uint8_t *, uint32_t, int);
    DRESULT write(const uint8_t *, uint32_t, int);
    DRESULT ioctl(uint8_t, void *);

};

#endif
