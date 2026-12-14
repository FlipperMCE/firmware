#include "usb_gecko.h"

#include "psram.h"
#include "usbgecko.h"

#include <stddef.h>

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

static const usb_gecko_port_t *port; /* NULL: not in USB Gecko Mode */

void usb_gecko_start(const usb_gecko_port_t *p) {
    backlog_head = backlog_tail = 0;
    port = p;
}

void usb_gecko_stop(void) {
    port = NULL;
}

void usb_gecko_task(void) {
    if (!port)
        return;

    uint8_t buf[CHUNK];
    size_t n;
    if (!port->connected()) {
        /* GameCube -> backlog */
        while ((n = usbgecko_read(buf, sizeof(buf))) != 0)
            backlog_put(buf, (uint32_t)n);
    } else {
        /* GameCube -> USB: the backlog first, then live data */
        while (port->write_available() >= sizeof(buf)) {
            n = backlog_used() ? backlog_get(buf, sizeof(buf)) : usbgecko_read(buf, sizeof(buf));
            if (!n)
                break;
            port->write(buf, (uint32_t)n);
        }
    }
    port->flush();

    /* USB -> GameCube, as far as the ring has room */
    size_t room;
    while ((room = usbgecko_write_room()) != 0 && port->read_available()) {
        n = port->read(buf, room < sizeof(buf) ? (uint32_t)room : sizeof(buf));
        usbgecko_write(buf, n);
    }
}

bool usb_gecko_connected(void) {
    return port && port->connected();
}

uint32_t usb_gecko_backlog(void) {
    return backlog_used();
}
