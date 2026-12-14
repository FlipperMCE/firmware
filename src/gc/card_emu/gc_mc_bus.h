#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "pico.h"

/*
 * The memory card's EXI bus (gc_mc_bus.c), Core 1: PIO0, its DMA channels
 * and the deselect IRQ, which ends a transaction (`reset`, gc_mc_internal.h).
 * Byte access for the handlers is in gc_mc_internal.h.
 */

/* Takes PIO0, the DMA channels, IO_IRQ_BANK0 and INT; gives them back */
void gc_mc_bus_init(void);
void gc_mc_bus_deinit(void);

/* Serve the bus, with the presence line as given; stop serving it */
void gc_mc_bus_start(bool present);
void gc_mc_bus_stop(void);
/* Off the bus at once, between commands (exit) */
void gc_mc_bus_halt(void);

/* Per-byte access (gc_mc_handler_done(), gc_mc_begin_transaction(),
 * gc_mc_receive_byte(), gc_mc_respond(), ...) is inline, in gc_mc_internal.h */
/* Waits for the deselect: the handler reads no more */
void gc_mc_wait_for_deselect(void);

/* Starts DMA channels while the transaction lasts */
bool gc_mc_start_dma_mask(uint32_t channels);
/* The write channel takes the next count bytes from the host into dst */
void gc_mc_capture(uint8_t *dst, uint count);
/* Drops what is queued for the host */
void gc_mc_unqueue_writer(void);

/* INT once, after the deselect (a raise still waiting covers this one) */
void gc_mc_raise_interrupt(void);
