#include "usb_gecko.h"

#include "psram.h"
#include "usb_session.h"
#include "usbgecko/usbgecko.h"
#include "tusb.h"

/* The second serial port of the USB Gecko profile */
#define GECKO_ITF 1
#define CHUNK 64u

/*
 * GameCube output while no terminal has the port open goes to a ring in the
 * PSRAM, which nothing else uses in this mode, and reaches the terminal first
 * once it opens the port. When the ring is full the oldest bytes go, so the
 * GameCube never waits for a terminal. Core 0 only.
 */
#define BACKLOG_SIZE (8u << 20)

static uint32_t backlog_head, backlog_tail; /* byte counts, wrap at 2^32 */

static uint32_t backlog_used(void) {
    return backlog_head - backlog_tail;
}

static void backlog_put(const uint8_t *data, uint32_t len) {
    while (len) {
        const uint32_t at = backlog_head % BACKLOG_SIZE;
        uint32_t n = BACKLOG_SIZE - at;
        if (n > len)
            n = len;
        psram_write(at, (void *)data, n);
        backlog_head += n;
        data += n;
        len -= n;
    }
    if (backlog_used() > BACKLOG_SIZE)
        backlog_tail = backlog_head - BACKLOG_SIZE;
}

/* Up to max bytes from the backlog, oldest first */
static uint32_t backlog_get(uint8_t *data, uint32_t max) {
    const uint32_t at = backlog_tail % BACKLOG_SIZE;
    uint32_t n = backlog_used();
    if (n > max)
        n = max;
    if (n > BACKLOG_SIZE - at)
        n = BACKLOG_SIZE - at;
    psram_read(at, data, n);
    backlog_tail += n;
    return n;
}

/* The port: the second CDC interface, or the FTDI device */
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#define FTDI (usb_session_profile() == USB_PROFILE_GECKO_FTDI)
#define PORT(cdc, ftdi) (FTDI ? (ftdi) : (cdc))
#else
#define PORT(cdc, ftdi) (cdc)
#endif

static bool port_connected(void) {
    return PORT(tud_cdc_n_connected(GECKO_ITF), usb_ftdi_connected());
}
static uint32_t port_write_available(void) {
    return PORT(tud_cdc_n_write_available(GECKO_ITF), usb_ftdi_write_available());
}
static void port_write(const uint8_t *data, uint32_t len) {
    (void)PORT(tud_cdc_n_write(GECKO_ITF, data, len), usb_ftdi_write(data, len));
}
static void port_flush(void) {
    (void)PORT(tud_cdc_n_write_flush(GECKO_ITF), (usb_ftdi_flush(), 0u));
}
static uint32_t port_read_available(void) {
    return PORT(tud_cdc_n_available(GECKO_ITF), usb_ftdi_read_available());
}
static uint32_t port_read(uint8_t *data, uint32_t max) {
    return PORT(tud_cdc_n_read(GECKO_ITF, data, max), usb_ftdi_read(data, max));
}

static bool gecko_profile(void) {
    const usb_profile_t profile = usb_session_profile();
    return profile == USB_PROFILE_GECKO || profile == USB_PROFILE_GECKO_FTDI;
}

void usb_gecko_reset(void) {
    backlog_head = backlog_tail = 0;
}

void usb_gecko_task(void) {
    if (!gecko_profile())
        return;

    uint8_t buf[CHUNK];
    size_t n;
    if (!port_connected()) {
        /* GameCube -> backlog */
        while ((n = usbgecko_read(buf, sizeof(buf))) != 0)
            backlog_put(buf, (uint32_t)n);
    } else {
        /* GameCube -> USB: the backlog first, then live data */
        while (port_write_available() >= sizeof(buf)) {
            n = backlog_used() ? backlog_get(buf, sizeof(buf)) : usbgecko_read(buf, sizeof(buf));
            if (!n)
                break;
            port_write(buf, (uint32_t)n);
        }
    }
    port_flush();

    /* USB -> GameCube, as far as the ring has room */
    size_t room;
    while ((room = usbgecko_write_room()) != 0 && port_read_available()) {
        n = port_read(buf, room < sizeof(buf) ? (uint32_t)room : sizeof(buf));
        usbgecko_write(buf, n);
    }
}

bool usb_gecko_connected(void) {
    return gecko_profile() && port_connected();
}

uint32_t usb_gecko_backlog(void) {
    return backlog_used();
}
