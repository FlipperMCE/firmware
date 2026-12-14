#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PIN_MC_CONNECTED PIN_SENSE

void gc_memory_card_main(void);
void gc_memory_card_start(void);
bool gc_memory_card_exit(void);
bool gc_memory_card_unplug(void);
void gc_memory_card_plug(void);
void gc_memory_card_stop(void);
