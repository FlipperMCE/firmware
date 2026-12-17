#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The computer's side of USB Gecko Mode: a byte stream like tud_cdc_n_*().
 * Connected: a program on the computer has the port open. */
typedef struct {
    bool (*connected)(void);
    uint32_t (*write_available)(void);
    uint32_t (*write)(const uint8_t *data, uint32_t len);
    void (*flush)(void);
    uint32_t (*read_available)(void);
    uint32_t (*read)(uint8_t *data, uint32_t max);
} usb_gecko_port_t;

/* The second serial port of USB_PROFILE_GECKO (usb_gecko_cdc.c) */
extern const usb_gecko_port_t usb_gecko_cdc_port;
