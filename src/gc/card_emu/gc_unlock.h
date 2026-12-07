#ifndef GC_UNLOCK_H
#define GC_UNLOCK_H

#include <stdint.h>

// Function declarations
void mc_unlock_continue(void);
void mc_unlock_start(uint32_t address);

#endif /* GC_UNLOCK_H */