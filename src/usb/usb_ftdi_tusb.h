#pragma once

/* The TinyUSB side of usb_ftdi.h: descriptors, vendor requests, class driver */
#include "usb_ftdi.h"

#include "tusb.h"
#include "device/usbd_pvt.h"

/* Descriptors (usb_descriptors.c) */
const uint8_t *usb_ftdi_device_descriptor(void);
const uint8_t *usb_ftdi_config_descriptor(void);
const char *usb_ftdi_string(uint8_t index); /* 1 manufacturer, 2 product, 3 serial */

/* Vendor requests to the device (usb_reset.c routes them here) */
bool usb_ftdi_control(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request);

/* Class driver, registered next to the reset interface (usb_reset.c) */
void usb_ftdi_drv_init(void);
void usb_ftdi_drv_reset(uint8_t rhport);
uint16_t usb_ftdi_drv_open(uint8_t rhport, tusb_desc_interface_t const *itf, uint16_t max_length);
bool usb_ftdi_drv_xfer(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes);
#define USB_FTDI_DRIVER                                                                    \
    {                                                                                      \
        .name = "FTDI", .init = usb_ftdi_drv_init, .reset = usb_ftdi_drv_reset,            \
        .open = usb_ftdi_drv_open, .control_xfer_cb = usb_ftdi_control, .xfer_cb = usb_ftdi_drv_xfer, \
        .sof = NULL,                                                                       \
    }
