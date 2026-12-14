#include "gc.h"

#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "pico/multicore.h"
#include "pico/time.h"
#include "gui.h"
#include "card_emu/gc_mc_data_interface.h"
#include "card_emu/gc_memory_card.h"
#include "gc_cardman.h"
#include "gc_dirty.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif
#include "settings.h"
#include "debug.h"

#if LOG_LEVEL_GC_MAIN == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GC_MAIN, level, fmt, ##x)
#endif

/* How long gc_release() keeps asking the memory card to stop */
#define RELEASE_TIMEOUT_US 3000000u

static bool running;
static uint64_t release_deadline;

void gc_open_card(void) {
    gui_do_gc_card_switch();
    gc_cardman_open();
}

void gc_init(void) {
    gc_mc_data_interface_init();
    gc_mmceman_block_init();
    gc_cardman_init();
#if USBGECKO_FTDI
    usb_ftdi_load(); /* before the menu: it offers the mode only with the file */
#endif
    gui_init();
}

void gc_start(void) {
    log(LOG_INFO, "starting in GC mode\n");

    gc_dirty_clear();
    /* The splash and initial card selection may write flash during startup. */
    gc_open_card();
    multicore_launch_core1(gc_memory_card_main);
    gc_memory_card_enter();
    running = true;
}

gc_handoff_t gc_release(void) {
    if (!release_deadline)
        release_deadline = time_us_64() + RELEASE_TIMEOUT_US;

    if (!gc_memory_card_exit()) {
        if (time_us_64() < release_deadline)
            return GC_HANDOFF_BUSY; /* the GameCube is busy with the card: try again */
        release_deadline = 0;
        log(LOG_ERROR, "%s: memory card stays busy\n", __func__);
        return GC_HANDOFF_FAILED;
    }
    release_deadline = 0;

    if (!gc_cardman_release_sd()) {
        log(LOG_ERROR, "%s: could not save the card and unmount\n", __func__);
        gc_memory_card_enter();
        return GC_HANDOFF_FAILED;
    }
    running = false;
    return GC_HANDOFF_DONE;
}

void gc_stop(void) {
    gc_memory_card_stop();
}

bool gc_reclaim(void) {
    if (!gc_cardman_reclaim_sd())
        return false;
    settings_load_sd();
    return true;
}

void gc_resume(void) {
    gc_open_card();
    gc_memory_card_enter();
    running = true;
}

void gc_task(void) {
    if (!running)
        return;

    gc_mmceman_task();
    gc_cardman_task();

    /* Not while a card switch has the card closed */
    if (gc_cardman_is_idle() && gc_cardman_is_accessible())
        gc_mc_data_interface_task();
    /* Also during a card switch: it waits for MMCE requests to finish */
    gc_mmceman_block_task();
}
