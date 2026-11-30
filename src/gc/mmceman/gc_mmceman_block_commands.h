#ifndef GC_MMCEMAN_BLOCK_COMMANDS_H
#define GC_MMCEMAN_BLOCK_COMMANDS_H

#include <stdbool.h>
#include <stdint.h>

/* Core 1 */
bool gc_mmceman_block_request_read_sector(uint32_t sector, uint16_t count);
bool gc_mmceman_block_read_result(uint8_t **buffer);
bool gc_mmceman_block_next_read(void);
bool gc_mmceman_block_request_write_sector(uint32_t sector, uint16_t count);
bool gc_mmceman_block_write_data(void);
uint8_t *gc_mmceman_get_write_block(void);
void gc_mmceman_block_cancel(void);

/* Core 0 */
void gc_mmceman_block_task(void);
void gc_mmceman_block_init(void);

/* Both cores */
bool gc_mmceman_block_idle(void);

#endif
