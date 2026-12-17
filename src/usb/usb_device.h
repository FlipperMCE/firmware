#pragma once

#include "tusb.h"
#include "device/usbd_pvt.h"

#include "usb_session.h"

/* What the USB device is in one profile (usb_session.h): its descriptors and
 * anything it needs besides TinyUSB's CDC and MSC classes. Core 0. */
typedef struct {
    const uint8_t *(*device)(void);
    const uint8_t *(*config)(void);
    const char *(*string)(uint8_t index); /* NULL: no such string */
    /* A class driver besides picotool's reset interface, or NULL */
    const usbd_class_driver_t *driver;
    /* Vendor requests to the device, or NULL */
    bool (*vendor_control)(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request);
} usb_device_t;

/* The current profile's device (usb_descriptors.c) */
const usb_device_t *usb_device_current(void);

#if USBGECKO_FTDI
/* USB Gecko Mode as an FTDI device (usb_ftdi.c) */
extern const usb_device_t usb_ftdi_device;
#endif
