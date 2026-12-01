#include "gc.h"

#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "pico/multicore.h"
#include "gui.h"
#include "input.h"
#include "oled.h"
#include "card_emu/gc_mc_data_interface.h"
#include "card_emu/gc_memory_card.h"
#include "gc_cardman.h"
#include "debug.h"

#if LOG_LEVEL_GC_MAIN == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GC_MAIN, level, fmt, ##x)
#endif

void gc_open_card(void) {
    gui_do_gc_card_switch();
    gc_cardman_open();
}

void gc_init(void) {
    gc_mc_data_interface_init();
    gc_mmceman_block_init();
    gc_cardman_init();
    gui_init();
}

void gc_start(void) {
    log(LOG_INFO, "starting in GC mode\n");

    /* The splash and initial card selection may write flash during startup. */
    gc_open_card();
    multicore_launch_core1(gc_memory_card_main);
    gc_memory_card_enter();
}

void gc_task(void) {
    gc_mmceman_task();
    gc_cardman_task();
    gui_task();
    input_task();
    oled_task();

    if (gc_cardman_is_idle()) {
        gc_mc_data_interface_task();
        gc_mmceman_block_task();
    } else if (gc_cardman_is_sd_mode()) {
        gc_mmceman_block_task();
    }
}
