#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t blocks_read;
    uint32_t blocks_written;
    uint32_t errors;
} gc_mmceman_block_status_t;

/* Core 1 */
bool gc_mmceman_block_request_read_sector(uint32_t sector, uint16_t count);
bool gc_mmceman_block_read_result(uint8_t **buffer);
bool gc_mmceman_block_next_read(void);
bool gc_mmceman_block_request_write_sector(uint32_t sector, uint16_t count);
bool gc_mmceman_block_write_data(void);
uint8_t *gc_mmceman_block_write_buffer(void);
void gc_mmceman_block_cancel(void);

/* Core 0 */
/* True if it read or wrote a sector for the console */
bool gc_mmceman_block_task(void);
void gc_mmceman_block_init(void);
/* SD sectors read and written for the host, and failed SD accesses */
void gc_mmceman_block_get_status(gc_mmceman_block_status_t *status);
void gc_mmceman_block_reset_status(void);

/* Both cores */
bool gc_mmceman_block_idle(void);

/* MMCE exclusive mode: the console has the raw microSD, writes allowed.
 * Set by Core 0 (gc.c) before it acknowledges the access mode request. */
extern volatile bool gc_mmceman_block_exclusive;
static inline bool gc_mmceman_block_is_exclusive(void) {
    return gc_mmceman_block_exclusive;
}
static inline void gc_mmceman_block_set_exclusive(bool exclusive) {
    gc_mmceman_block_exclusive = exclusive;
}
