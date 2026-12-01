#pragma once

/* One-time setup shared by all modes (card manager, GUI) */
void gc_init(void);
/* Open the selected card and start memory card emulation on Core 1 */
void gc_start(void);
void gc_task(void);
void gc_open_card(void);
