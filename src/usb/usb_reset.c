/* picotool's reset interface, as in the SDK's USB stdio (which FlipperMCE
 * replaces with its own descriptors when USB storage is enabled): reboot into
 * BOOTSEL or into the application on request. 1200 baud on the CDC port also
 * reboots into BOOTSEL. */
#include "device/usbd_pvt.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/usb_reset_interface.h"
#include "tusb.h"
#if USBGECKO_FTDI
#include "usb_ftdi_tusb.h"
#include "usb_session.h"
#endif

static uint8_t reset_interface = 0xff;

static void reset_driver_init(void) {
    reset_interface = 0xff;
}

static void reset_driver_reset(uint8_t rhport) {
    (void)rhport;
    reset_interface = 0xff;
}

static uint16_t reset_driver_open(uint8_t rhport, tusb_desc_interface_t const *itf, uint16_t max_length) {
    (void)rhport;
    if (itf->bInterfaceClass != TUSB_CLASS_VENDOR_SPECIFIC || itf->bInterfaceSubClass != RESET_INTERFACE_SUBCLASS
        || itf->bInterfaceProtocol != RESET_INTERFACE_PROTOCOL || itf->bNumEndpoints || max_length < itf->bLength)
        return 0;
    reset_interface = itf->bInterfaceNumber;
    return itf->bLength;
}

static bool reset_driver_control(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    (void)rhport;
    if (request->wIndex != reset_interface || request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_INTERFACE)
        return false;
    if (stage != CONTROL_STAGE_SETUP)
        return true;

    if (request->bRequest == RESET_REQUEST_BOOTSEL) {
        int gpio = (request->wValue & 0x100) ? request->wValue >> 9u : -1;
        rom_reset_usb_boot_extra(gpio, request->wValue & 0x7f, (request->wValue & 0x200) != 0);
    }
    if (request->bRequest == RESET_REQUEST_FLASH) {
        watchdog_reboot(0, 0, 100);
        return true;
    }
    return false;
}

static bool reset_driver_xfer(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) {
    (void)rhport;
    (void)ep_addr;
    (void)result;
    (void)xferred_bytes;
    return false;
}

static usbd_class_driver_t const drivers[] = {
    {
        .name = "RESET",
        .init = reset_driver_init,
        .reset = reset_driver_reset,
        .open = reset_driver_open,
        .control_xfer_cb = reset_driver_control,
        .xfer_cb = reset_driver_xfer,
        .sof = NULL,
    },
#if USBGECKO_FTDI
    USB_FTDI_DRIVER,
#endif
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count) {
    *driver_count = sizeof(drivers) / sizeof(drivers[0]);
    return drivers;
}

#if USBGECKO_FTDI
/* TinyUSB hands every vendor request here; FTDI drivers address the device */
bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    return usb_session_profile() == USB_PROFILE_GECKO_FTDI && usb_ftdi_control(rhport, stage, request);
}
#endif

void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *coding) {
    /* Only on the command port: USB Gecko tools may pick any rate */
    if (itf == 0 && coding->bit_rate == 1200)
        rom_reset_usb_boot_extra(-1, 0, false);
}
