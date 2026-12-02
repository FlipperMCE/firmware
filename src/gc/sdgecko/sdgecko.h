#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * SDGecko Mode: FlipperMCE emulates an SD Gecko (SD card in SPI mode on EXI)
 * backed by the raw sectors of its own microSD card. No memory card or MMCE
 * functionality is active in this mode.
 *
 * This is the card layer. Switching between memory card mode and SDGecko
 * Mode (settings, filesystem, memory card hand-over, GUI) is done by
 * sdgecko_mode.h.
 */

/*
 * Core 0. The SD card must be initialised and its filesystem unmounted:
 * the GameCube owns the raw sectors from now on. Prepares the emulated card
 * and starts Core 1, which reports the card as inserted. Core 1, PIO0 (all
 * of it), two state machines on PIO1 and two DMA channels must be free.
 * Returns false if the SD card cannot be used.
 */
bool sdgecko_start(void);

/*
 * Core 0. Lets a block write in progress finish, then stops Core 1 (it
 * reports the card as removed first) and releases PIO and DMA again.
 */
void sdgecko_stop(void);

/* Core 0: service writes, prefetch and debug output while running. */
void sdgecko_task(void);

/*
 * Exit command, sent by the GameCube like any SD command (CS asserted,
 * 6 bytes, MSB first), works in any card state:
 *
 *   0x7E 0x46 0x4D 0x4D 0x43 0x2F      CMD62, argument "FMMC", CRC7
 *
 * The card answers R1 = 0x00 (0x01 before initialisation); FlipperMCE then
 * switches back to memory card mode. CMD62 is reserved for manufacturers;
 * libogc2 and Swiss never send it, and a real card answers "illegal
 * command". Any other argument is rejected the same way.
 */
#define SDGECKO_EXIT_CMD 62u
#define SDGECKO_EXIT_ARG 0x464D4D43u /* "FMMC" */

/* Core 0: true once the host sent the exit command (cleared by start). */
bool sdgecko_exit_requested(void);

/* Card presence line low: the device reads as removed until sdgecko_start().
 * sdgecko_stop() leaves it low again. */
void sdgecko_report_removed(void);

typedef struct {
    uint32_t sectors;        /* emulated capacity in 512-byte sectors */
    uint32_t blocks_read;
    uint32_t blocks_written;
    uint32_t write_errors;
} sdgecko_status_t;

/* Core 0: counters for the display, valid while running */
void sdgecko_get_status(sdgecko_status_t *status);
