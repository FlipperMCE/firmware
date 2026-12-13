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
void gc_mmceman_block_task(void);
void gc_mmceman_block_init(void);
/* SD sectors read and written for the host, and failed SD accesses */
void gc_mmceman_block_get_status(gc_mmceman_block_status_t *status);
void gc_mmceman_block_reset_status(void);

/* Both cores */
bool gc_mmceman_block_idle(void);
