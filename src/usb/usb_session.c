#include "usb_session.h"

#include "pico/stdio/driver.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "tusb.h"
#include "device/dcd.h"

static usb_profile_t profile;
static bool attached;
/* Holds a complete maximum-length directory listing without polling from stdio. */
static char output_buffer[2048];
static unsigned output_head, output_tail;

/* Never poll TinyUSB from stdio: MSC callbacks may themselves print. */
static void usb_out(const char *buf, int length) {
    if (get_core_num() != 0 || !attached || !tud_cdc_connected()) return;
    while (length-- > 0) {
        unsigned next = (output_head + 1) % sizeof(output_buffer);
        if (next == output_tail) break;
        output_buffer[output_head] = *buf++;
        output_head = next;
    }
}

static int usb_in(char *buf, int length) {
    if (get_core_num() != 0 || !attached || !tud_cdc_connected()) return PICO_ERROR_NO_DATA;
    uint32_t count = tud_cdc_read(buf, (uint32_t)length);
    return count ? (int)count : PICO_ERROR_NO_DATA;
}

static stdio_driver_t usb_stdio = {
    .out_chars = usb_out,
    .in_chars = usb_in,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = true,
#endif
};

void usb_session_init(void) {
    tusb_init();
    attached = true;
    stdio_set_driver_enabled(&usb_stdio, true);
#if PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS
    absolute_time_t until = make_timeout_time_ms(PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS);
    while (!tud_cdc_connected() && !time_reached(until)) {
        usb_session_task();
        sleep_ms(1);
    }
#endif
}

void usb_session_task(void) {
    tud_task();
    if (!attached || !tud_cdc_connected()) {
        output_head = output_tail = 0;
        return;
    }
    while (output_tail != output_head && tud_cdc_write_available()) {
        tud_cdc_write_char(output_buffer[output_tail]);
        output_tail = (output_tail + 1) % sizeof(output_buffer);
    }
    tud_cdc_write_flush();
}

void usb_session_disconnect(void) {
    if (!attached) return;
    attached = false;
    output_head = output_tail = 0;
    tud_disconnect();
    /* Let the host observe the detach before the descriptors change. */
    sleep_ms(250);
    /* Drain pending events, close hardware endpoints, then reset class state. */
    dcd_int_disable(0);
    tud_task();
    dcd_edpt_close_all(0);
    dcd_event_bus_reset(0, TUSB_SPEED_FULL, false);
    tud_task();
    dcd_int_enable(0);
}

void usb_session_set_profile(usb_profile_t next) {
    if (attached && profile == next) return;
    usb_session_disconnect();
    profile = next;
    tud_connect();
    attached = true;
}

usb_profile_t usb_session_profile(void) {
    return profile;
}
