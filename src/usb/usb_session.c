#include "usb_session.h"

#include "hardware/structs/usb.h"
#include "pico/stdio/driver.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "tusb.h"
#include "device/usbd_pvt.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif
#include "serial_input.h"

static usb_profile_t profile;
static bool attached;

/* mce_common aborts an armed buffer before clearing its halt. TinyUSB
 * clears the busy flag only after the callback returns. */
static void restart_transfer(void *context) {
    uint8_t ep = (uint8_t)(uintptr_t)context;
    if (!attached || !tud_mounted() || !usbd_edpt_ready(0, ep))
        return;
#if USBGECKO_FTDI
    if (profile == USB_PROFILE_GECKO_FTDI) {
        usb_ftdi_restart_transfer(ep);
        return;
    }
#endif
    uint8_t instance = (ep & 0x7f) == 2 ? 0 : 1;
    if (ep & 0x80) {
        tud_cdc_n_write_flush(instance);
    } else {
        /* Re-arm OUT without consuming any buffered input. */
        uint8_t unused;
        tud_cdc_n_read(instance, &unused, 0);
    }
}

void mce_usb_halt_cleared(uint8_t rhport, uint8_t ep) {
    if (rhport != 0)
        return;
    /* CDC bulk pairs in usb_descriptors.c. MSC handles its own recovery. */
    bool restart = ep == 0x02 || ep == 0x82;
    if (profile == USB_PROFILE_GECKO)
        restart |= ep == 0x05 || ep == 0x85;
#if USBGECKO_FTDI
    if (profile == USB_PROFILE_GECKO_FTDI)
        restart = ep == 0x02 || ep == 0x81;
#endif
    if (restart)
        usbd_defer_func(restart_transfer, (void *)(uintptr_t)ep, false);
}

#define USB_DETACH_US 250000u     /* for the host to see the detach */
#define USB_STOPPED_US 50000u     /* frames come every 1 ms */
#define USB_SETUP_US 3000000u     /* from the host's first request until it has configured the device */
#define USB_SETUP_RETRIES 5u
#define USB_RECONNECT_US 2000000u /* at most this often */
/* Detached by watch_controller() until then, 0: not */
static uint64_t reconnect_at;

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

static void usb_connect(void) {
    tusb_init();
    tud_connect();
    attached = true;
}

void usb_session_init(void) {
    usb_connect();
    stdio_set_driver_enabled(&usb_stdio, true);
#if PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS
    absolute_time_t until = make_timeout_time_ms(PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS);
    while (!tud_cdc_connected() && !time_reached(until)) {
        usb_session_task();
        sleep_ms(1);
    }
#endif
}

/*
 * A packet corrupted by a hub (seen while another device on it connected) can
 * lock up the RP2040's USB controller: it receives nothing more, not even the
 * host's bus reset, until it is reset itself. Then the frame number stops,
 * right after a bit stuffing error or while the host uses the device. The
 * same packet can also cost the host its setup of the device, which some
 * hosts do not repeat. Both end in a reconnect.
 */
static void watch_controller(void) {
    static uint32_t last_frame;
    static uint64_t frame_at, setup_since, last_reconnect, last_call;
    static unsigned setup_retries;

    const uint64_t now = time_us_64();
    const uint32_t frame = usb_hw->sof_rd & USB_SOF_RD_BITS;
    /* The main loop was away (loading a card): start over */
    const bool paused = now - last_call >= USB_STOPPED_US;
    last_call = now;
    if (!attached || paused || frame != last_frame) {
        last_frame = frame;
        frame_at = now;
        usb_hw->sie_status = USB_SIE_STATUS_BIT_STUFF_ERROR_BITS; /* write 1 to clear */
    }
    /* tud_connected(): the host has begun */
    if (!attached || paused || !tud_connected() || tud_mounted())
        setup_since = now;
    if (tud_mounted())
        setup_retries = 0;

    const bool stopped = now - frame_at >= USB_STOPPED_US
        && ((tud_mounted() && !tud_suspended()) || (usb_hw->sie_status & USB_SIE_STATUS_BIT_STUFF_ERROR_BITS));
    const bool setup_failed = now - setup_since >= USB_SETUP_US && setup_retries < USB_SETUP_RETRIES;
    if (!(stopped || setup_failed) || now - last_reconnect < USB_RECONNECT_US)
        return;

    if (setup_failed)
        ++setup_retries;
    last_reconnect = now;
    attached = false;
    output_head = output_tail = 0;
    tud_disconnect();
    reconnect_at = now + USB_DETACH_US;
}

void usb_session_task(void) {
    if (reconnect_at) {
        /* No tud_task() meanwhile, see usb_session_disconnect() */
        if (time_us_64() < reconnect_at)
            return;
        reconnect_at = 0;
        tud_deinit(0);
        usb_connect();
    }
    tud_task();
    watch_controller();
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
    if (!attached && !reconnect_at) return;
    attached = false;
    reconnect_at = 0;
    output_head = output_tail = 0;
    tud_disconnect();
    /* Let the host observe the detach before the descriptors change. */
    sleep_ms(USB_DETACH_US / 1000u);
    /* Like sd2psXtd: the next profile starts from a fresh stack. Processing the
     * old endpoints' pending events here instead (CDC output still in flight)
     * made the RP2040 driver panic, which froze the device. */
    tud_deinit(0);
}

void usb_session_set_profile(usb_profile_t next) {
    if (attached && profile == next) return;
    usb_session_disconnect();
    profile = next;
    usb_connect();
}

usb_profile_t usb_session_profile(void) {
    return profile;
}
