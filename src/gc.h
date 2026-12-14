#pragma once

#include <stdbool.h>

/* One-time setup shared by all modes (card manager, MMCE block layer) */
void gc_init(void);

/* Open the selected card (the GUI shows it loading) */
void gc_open_card(void);

/*
 * Memory card mode: Core 1 emulates the memory card and serves MMCE. It stops
 * at a command boundary once the console leaves the card alone.
 * MMCE exclusive mode: the console asked for raw access to the microSD. Core 1
 * keeps running; the card image is closed and the microSD unmounted until the
 * console gives it back, which reloads the card.
 */
void gc_card_init(void);
bool gc_card_task(void);
void gc_card_deinit(void);
void gc_exclusive_init(void);
bool gc_exclusive_task(void);
void gc_exclusive_deinit(void);
