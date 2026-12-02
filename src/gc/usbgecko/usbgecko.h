#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * USB Gecko Mode: FlipperMCE answers the GameCube like a USB Gecko and
 * carries its byte stream over USB (usb_gecko.c), so console output, DOL
 * uploads and other USB Gecko tools work through the FlipperMCE. No memory
 * card or MMCE functionality is active in this mode.
 *
 * This is the card layer. Switching modes is done by gecko_mode.h.
 */

/*
 * Core 0. Starts Core 1, which reports the device as inserted. Core 1, PIO0
 * (one state machine, the whole instruction memory) must be free.
 */
void usbgecko_start(void);

/* Core 0. Stops Core 1 (the device reads as removed) and releases PIO0. */
void usbgecko_stop(void);

/* Device presence line low: reads as removed until usbgecko_start().
 * usbgecko_stop() leaves it low again. */
void usbgecko_report_removed(void);

/*
 * Core 0, the USB side of the byte stream:
 * usbgecko_read() takes up to max bytes the GameCube sent,
 * usbgecko_write() queues bytes for the GameCube and returns how many fit,
 * usbgecko_write_room() tells how many would.
 */
size_t usbgecko_read(uint8_t *data, size_t max);
size_t usbgecko_write(const uint8_t *data, size_t len);
size_t usbgecko_write_room(void);

/*
 * Exit command, a transfer like any USB Gecko command (16 bits, chip select
 * asserted). FlipperMCE then switches back to memory card mode. libogc2 uses
 * only the commands 0x9..0xF; a real USB Gecko ignores this one.
 */
#define USBGECKO_EXIT_CMD 0x8F4Du

/* Core 0: true once the GameCube sent the exit command (cleared by start). */
bool usbgecko_exit_requested(void);

typedef struct {
    uint32_t bytes_from_gc; /* GameCube -> USB */
    uint32_t bytes_to_gc;   /* USB -> GameCube */
} usbgecko_status_t;

/* Core 0: counters for the display */
void usbgecko_get_status(usbgecko_status_t *status);
