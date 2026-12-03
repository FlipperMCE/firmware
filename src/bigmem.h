#pragma once

#include <inttypes.h>
#include <stdint.h>

#define CACHE_SIZE  512 * 45

/* Memory card mode: which sectors of the card image in the PSRAM still have
 * to go to the microSD */
typedef struct {
    uint16_t dirty_heap[8 * 1024 * 1024 / 512];
    uint8_t dirty_map[8 * 1024 * 1024 / 512 / 8];
} bigmem_gc_t;

/* USB Gecko Mode */
typedef struct {
    uint8_t to_gc[4096], from_gc[4096]; /* usbgecko.c rings */
    uint8_t ftdi_in[512], ftdi_out[512]; /* usb_ftdi.c packets */
} bigmem_usbgecko_t;

/*
 * Memory the modes share: only one of them runs at a time. The memory card
 * is stopped in the gecko modes, its dirty map empty, and cleared again when
 * it starts (gc_dirty_clear()).
 */
typedef union {
    bigmem_gc_t gc;
    bigmem_usbgecko_t usbgecko;
    uint64_t sdgecko[sizeof(bigmem_gc_t) / 8]; /* laid out in sdgecko_internal.h */
} bigmem_t;

extern bigmem_t bigmem;
extern uint8_t cache[CACHE_SIZE];
