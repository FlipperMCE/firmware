#pragma once

#include <stdbool.h>

/* One-time setup shared by all modes (card manager, GUI) */
void gc_init(void);
/* Open the selected card and start memory card emulation on Core 1 */
void gc_start(void);
/* Memory card mode, every main loop iteration; nothing while another mode
 * has the microSD */
void gc_task(void);
void gc_open_card(void);

/*
 * Handing the microSD to another mode and back. gc_release() stops the memory
 * card at a command boundary, saves the card and unmounts; call it until it is
 * no longer GC_HANDOFF_BUSY. On GC_HANDOFF_FAILED memory card mode goes on.
 * Afterwards Core 1 waits for gc_resume(), or gc_stop() gives Core 1 and PIO0
 * to the other mode and gc_start() begins again. gc_reclaim() mounts the
 * microSD again before either.
 */
typedef enum { GC_HANDOFF_BUSY, GC_HANDOFF_FAILED, GC_HANDOFF_DONE } gc_handoff_t;
gc_handoff_t gc_release(void);
void gc_stop(void);
bool gc_reclaim(void);
void gc_resume(void);
