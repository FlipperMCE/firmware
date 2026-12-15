#include "usb_device.h"

#include "pico/unique_id.h"
#include "pico/usb_reset_interface.h"

/* Match the SDK CDC VID/PID; use a distinct PID for the storage profile and
 * a distinct device release for the USB Gecko one, so hosts that cache
 * descriptors see each profile as its own device. Indexed by usb_profile_t. */
static const tusb_desc_device_t devices[] = {
    { sizeof(tusb_desc_device_t), TUSB_DESC_DEVICE, 0x0200, TUSB_CLASS_MISC,
      MISC_SUBCLASS_COMMON, MISC_PROTOCOL_IAD, 64, 0x2e8a, 0x000a, 0x0100, 1, 2, 3, 1 },
    { sizeof(tusb_desc_device_t), TUSB_DESC_DEVICE, 0x0200, TUSB_CLASS_MISC,
      MISC_SUBCLASS_COMMON, MISC_PROTOCOL_IAD, 64, 0x2e8a, 0x000b, 0x0100, 1, 5, 3, 1 },
    { sizeof(tusb_desc_device_t), TUSB_DESC_DEVICE, 0x0200, TUSB_CLASS_MISC,
      MISC_SUBCLASS_COMMON, MISC_PROTOCOL_IAD, 64, 0x2e8a, 0x000a, 0x0101, 1, 7, 3, 1 },
};

/* picotool's reset interface (usb_reset.c), like the SDK's USB stdio */
#define RESET_DESCRIPTOR(itf) \
    9, TUSB_DESC_INTERFACE, itf, 0, 0, TUSB_CLASS_VENDOR_SPECIFIC, \
    RESET_INTERFACE_SUBCLASS, RESET_INTERFACE_PROTOCOL, 6

#define CDC_LENGTH (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + 9)
#define MASS_LENGTH (CDC_LENGTH + TUD_MSC_DESC_LEN)
#define GECKO_LENGTH (CDC_LENGTH + TUD_CDC_DESC_LEN)
static const uint8_t cdc_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 3, 0, CDC_LENGTH, 0, 250),
    TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, 64),
    RESET_DESCRIPTOR(2),
};
static const uint8_t mass_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 4, 0, MASS_LENGTH, 0, 250),
    TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, 64),
    RESET_DESCRIPTOR(2),
    TUD_MSC_DESCRIPTOR(3, 0, 0x03, 0x83, 64),
};
/* USB Gecko Mode: the GameCube's byte stream on a second serial port */
static const uint8_t gecko_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 5, 0, GECKO_LENGTH, 0, 250),
    TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, 64),
    RESET_DESCRIPTOR(2),
    TUD_CDC_DESCRIPTOR(3, 8, 0x84, 8, 0x05, 0x85, 64),
};
static const char *string(uint8_t index) {
    static char serial[PICO_UNIQUE_BOARD_ID_SIZE_BYTES * 2 + 1];
    static const char *const strings[] = {
        NULL, "FlipperMCE", "FlipperMCE Serial", serial, "Serial", "FlipperMCE SD Storage", "Reset",
        "FlipperMCE USB Gecko", "USB Gecko",
    };
    if (!serial[0])
        pico_get_unique_board_id_string(serial, sizeof(serial));
    return index < sizeof(strings) / sizeof(strings[0]) ? strings[index] : NULL;
}

static const uint8_t *serial_device(void) { return (const uint8_t *)&devices[USB_PROFILE_SERIAL]; }
static const uint8_t *storage_device(void) { return (const uint8_t *)&devices[USB_PROFILE_STORAGE]; }
static const uint8_t *gecko_device(void) { return (const uint8_t *)&devices[USB_PROFILE_GECKO]; }
static const uint8_t *serial_config(void) { return cdc_config; }
static const uint8_t *storage_config(void) { return mass_config; }
static const uint8_t *gecko_config_desc(void) { return gecko_config; }

/* Indexed by usb_profile_t */
static const usb_device_t *const profiles[] = {
    &(const usb_device_t){serial_device, serial_config, string, NULL, NULL},
    &(const usb_device_t){storage_device, storage_config, string, NULL, NULL},
    &(const usb_device_t){gecko_device, gecko_config_desc, string, NULL, NULL},
#if USBGECKO_FTDI
    &usb_ftdi_device,
#endif
};

const usb_device_t *usb_device_current(void) {
    return profiles[usb_session_profile()];
}

const uint8_t *tud_descriptor_device_cb(void) {
    return usb_device_current()->device();
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return usb_device_current()->config();
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    static uint16_t desc[32];
    if (index == 0) {
        desc[0] = (TUSB_DESC_STRING << 8) | 4;
        desc[1] = 0x0409;
        return desc;
    }
    const char *str = usb_device_current()->string(index);
    if (!str)
        return NULL;
    unsigned len = 0;
    while (len < 31 && str[len]) {
        desc[len + 1] = (uint8_t)str[len];
        ++len;
    }
    desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * len + 2));
    return desc;
}
