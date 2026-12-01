#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PIN_MC_CONNECTED PIN_SENSE





void gc_memory_card_main(void);
void gc_memory_card_enter(void);
bool gc_memory_card_exit(void);
void gc_memory_card_stop(void);
#if FLIPPERMCE_USB_MSC
bool gc_memory_card_try_exit(void);
#endif
