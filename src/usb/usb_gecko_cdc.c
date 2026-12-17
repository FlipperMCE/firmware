#include "usb_gecko_port.h"

#include "tusb.h"

/* USB_PROFILE_GECKO's second CDC interface (usb_descriptors.c) */
#define GECKO_ITF 1

static bool connected(void) {
    return tud_cdc_n_connected(GECKO_ITF);
}
static uint32_t write_available(void) {
    return tud_cdc_n_write_available(GECKO_ITF);
}
static uint32_t write(const uint8_t *data, uint32_t len) {
    return tud_cdc_n_write(GECKO_ITF, data, len);
}
static void flush(void) {
    tud_cdc_n_write_flush(GECKO_ITF);
}
static uint32_t read_available(void) {
    return tud_cdc_n_available(GECKO_ITF);
}
static uint32_t read(uint8_t *data, uint32_t max) {
    return tud_cdc_n_read(GECKO_ITF, data, max);
}

const usb_gecko_port_t usb_gecko_cdc_port = {
    connected, write_available, write, flush, read_available, read,
};
