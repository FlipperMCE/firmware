#include "usb_session.h"

#include "pico/stdio/driver.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "tusb.h"
#include "serial_input.h"

static usb_profile_t profile;
static bool attached;
/* Holds a complete maximum-length directory listing without polling from stdio. */
static char output_buffer[2048];
static unsigned output_head, output_tail;

/* Never poll TinyUSB from stdio: MSC callbacks may themselves print. */
static void put_out(char c) {
    unsigned next = (output_head + 1) % sizeof(output_buffer);
    if (next == output_tail) return;
    output_buffer[output_head] = c;
    output_head = next;
}

static void usb_out(const char *buf, int length) {
    if (get_core_num() != 0 || !attached || !tud_cdc_connected()) return;
    /* Output that is not the command interface's own starts on a new line */
    if (length > 0 && serial_input_prompt_interrupt()) {
        put_out('\r');
        put_out('\n');
    }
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

bool usb_session_terminal_connected(void) {
    return attached && tud_cdc_connected();
}

void usb_session_drain(unsigned room) {
    const uint64_t deadline = time_us_64() + 500000;
    while (usb_session_terminal_connected() && time_us_64() < deadline) {
        unsigned used = (output_head + sizeof(output_buffer) - output_tail) % sizeof(output_buffer);
        if (sizeof(output_buffer) - 1 - used >= room)
            return;
        usb_session_task();
    }
}

void usb_session_disconnect(void) {
    if (!attached) return;
    attached = false;
    output_head = output_tail = 0;
    tud_disconnect();
    /* Let the host observe the detach before the descriptors change. */
    sleep_ms(250);
    /* Like sd2psXtd: the next profile starts from a fresh stack. Processing the
     * old endpoints' pending events here instead (CDC output still in flight)
     * made the RP2040 driver panic, which froze the device. */
    tud_deinit(0);
}

void usb_session_set_profile(usb_profile_t next) {
    if (attached && profile == next) return;
    usb_session_disconnect();
    profile = next;
    tusb_init();
    tud_connect();
    attached = true;
}

usb_profile_t usb_session_profile(void) {
    return profile;
}
