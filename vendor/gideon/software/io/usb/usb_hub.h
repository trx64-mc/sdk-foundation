#ifndef USB_HUB_H
#define USB_HUB_H

#include "usb_base.h"
#include "usb_device.h"

class UsbHubDriver : public UsbDriver
{
    int  port_in_reset;
    bool irq_stopped;
    static bool reset_busy;
    int  num_ports;
    int  power_on_time;
    int  hub_current;
    bool individual_power_switch;
    bool individual_overcurrent;
    bool compound;

    int  irq_transaction;
    struct t_pipe ipipe;

    int  reset_timeout;
    uint8_t buf[64];
    uint8_t dummy[16];
    uint32_t alignment;
    volatile uint8_t irq_data[64];

    UsbBase   *host;
    UsbDevice *device;
    UsbDevice *children[7];

    // T404 D9: a port whose stick did not come back (usb_scsi.cc). The wait survives here: the driver of the stick does not.
    uint8_t  again[7];         // PORT_AGAIN_..
    uint32_t again_wait[7];    // ticks, 0 = never asked
    uint32_t again_at[7];      // when it was asked for, the reset issued or the try found to be in vain

    void handle_irqdata(void);
    void handle_again(void);
public:
	static UsbDriver *test_driver(UsbInterface *intf);

	UsbHubDriver(UsbInterface *intf);
	~UsbHubDriver();

	void disable(void);
	void install(UsbInterface *intf);
	void deinstall(UsbInterface *intf);
	void poll(void);
	void pipe_error(int pipe);
	void reset_port(int port);
	void reenumerate_port(int port, uint32_t wait);
	uint32_t port_retry_wait(int port, uint32_t *since);

	void interrupt_handler();

	UsbDevice *getChild(int index) {
		if (index < 0) {
			return 0;
		}
		if (index > 6) {
			return 0;
		}
		return children[index];
	}
};

#endif
