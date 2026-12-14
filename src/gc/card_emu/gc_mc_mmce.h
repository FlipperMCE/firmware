#pragma once

#include <stdbool.h>

/* MMCE requests (0x8B) on the memory card's bus (gc_mc_mmce.c), Core 1 */

/* A 0x8B command; sector_ready: its block read INT came before it */
void gc_mc_mmce_cmd(bool sector_ready);
/* Answers the MMCE device ID (also the memory card probe without a card) */
void gc_mc_get_dev_id(void);

/* The card (re)starts: no block transfer, no pending INT */
void gc_mc_mmce_reset(void);
/* Whether the last INT was a block result for the next MMCE command; clears it */
bool gc_mc_mmce_take_sector_ready(void);
/* A block transfer is under way: the card stays on the bus */
bool gc_mc_mmce_block_busy(void);
/* Memory card commands reused the block read's DMA channels */
void gc_mc_mmce_dma_reused(void);

/* From the memory card (gc_memory_card.c) */
bool gc_mc_card_present(void);
void gc_mc_service_completion(void);
