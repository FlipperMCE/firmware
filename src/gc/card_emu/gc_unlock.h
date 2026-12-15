#ifndef GC_UNLOCK_H
#define GC_UNLOCK_H

#include <stdint.h>
#include <stdbool.h>

// Function declarations
void mc_unlock(void);
void mc_unlock_stage_0(uint32_t address);
bool mc_unlock_update_flash_id(void);

#endif /* GC_UNLOCK_H */