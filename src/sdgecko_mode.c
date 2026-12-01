#include "sdgecko_mode.h"

#include <stdio.h>

#include "card_emu/gc_memory_card.h"
#include "debug.h"
#include "gc.h"
#include "gc_cardman.h"
#include "gui.h"
#include "input.h"
#include "mmceman/gc_mmceman.h"
#include "oled.h"
#include "sd.h"
#include "sdgecko/sdgecko.h"
#include "settings.h"
#if FLIPPERMCE_USB_MSC
#include "usb_mass.h"
#endif

#include "hardware/gpio.h"
#include "pico/time.h"

/* How long the card reads as removed on a switch: the GameCube only
 * re-initialises a device after it has seen it disappear. */
#define REMOVAL_US        1000000u
/* How long to keep asking the memory card to stop at a command boundary */
#define MC_EXIT_TIMEOUT_US 3000000u

static enum {
    MC_RUNNING,
    ENTER_STOP_MC,     /* memory card stops at a command boundary */
    ENTER_WAIT,        /* card reported removed, filesystem unmounted */
    SDGECKO_RUNNING,
    LEAVE_REMOUNT,     /* SDGecko stopped, card removed; filesystem back */
    LEAVE_WAIT,
} state;

static uint64_t since;          /* start of the current state */
static bool leave_requested;

/* Card presence line (high = inserted). Only called while neither mode
 * drives it. */
static void report_removed(void) {
    gpio_init(PIN_SENSE);
    gpio_put(PIN_SENSE, 0);
    gpio_set_dir(PIN_SENSE, GPIO_OUT);
    since = time_us_64();
}

/* The switch did not happen; memory card mode goes on */
static void enter_refused(const char *message) {
    puts(message);
    gui_sdgecko_refused();
}

/* Filesystem is back: run the memory card again */
static void start_memory_card(void) {
    settings_set_sdgecko_mode(false);
    gc_start(); /* opens the card (GUI shows the loading screen), starts Core 1 */
    state = MC_RUNNING;
}

/* The microSD belongs to Core 0 again with its filesystem unmounted */
static bool remount(void) {
    if (!sd_sync_device() || !sd_remount())
        return false;
    settings_load_sd();
    return true;
}

static void start_sdgecko(void) {
    settings_set_sdgecko_mode(true); /* flash write while Core 1 is off */
    if (!sdgecko_start()) {
        puts("ERR SD card unusable for SDGecko Mode");
        gui_sdgecko_error("SD card unusable");
        report_removed();
        state = remount() ? LEAVE_WAIT : LEAVE_REMOUNT;
        return;
    }
    puts("SDGecko Mode: running");
    gui_sdgecko_activate();
    leave_requested = false;
    state = SDGECKO_RUNNING;
}

void sdgecko_mode_boot(void) {
    if (!settings_get_sdgecko_mode()) {
        gc_start();
        state = MC_RUNNING;
        return;
    }
    gui_sdgecko_switching();
    report_removed();
    if (!sd_unmount_checked()) {
        puts("ERR SD card busy, starting as memory card");
        start_memory_card();
        return;
    }
    state = ENTER_WAIT;
}

bool sdgecko_mode_request(bool sdgecko) {
    if (sdgecko) {
        if (state != MC_RUNNING || !gc_mmceman_storage_idle())
            return false;
#if FLIPPERMCE_USB_MSC
        if (usb_mass_busy())
            return false;
#endif
        gui_sdgecko_switching();
        since = time_us_64();
        state = ENTER_STOP_MC;
        return true;
    }
    if (state != SDGECKO_RUNNING)
        return false;
    leave_requested = true;
    return true;
}

bool sdgecko_mode_active(void) {
    /* While the memory card is asked to stop, gc_task keeps serving it so
     * that a pending MMCE operation can complete. */
    return state != MC_RUNNING && state != ENTER_STOP_MC;
}

bool sdgecko_mode_is_mc(void) {
    return state == MC_RUNNING;
}

bool sdgecko_mode_running(void) {
    return state == SDGECKO_RUNNING;
}

static void stop_memory_card(void) {
    if (!gc_memory_card_exit()) {
        if (time_us_64() - since < MC_EXIT_TIMEOUT_US)
            return; /* the GameCube is busy with the card: try again */
        /* Nothing was stopped */
        enter_refused("ERR memory card busy, staying in memory card mode");
        state = MC_RUNNING;
        return;
    }
    report_removed(); /* the memory card is off the bus from here */
    if (!gc_cardman_close(true)) {
        enter_refused("ERR could not save the memory card, staying in memory card mode");
        gc_memory_card_enter();
        state = MC_RUNNING;
        return;
    }
    gc_memory_card_stop();
    state = ENTER_WAIT;
}

void sdgecko_mode_task(void) {
    switch (state) {
        case MC_RUNNING:
            return;
        case ENTER_STOP_MC:
            stop_memory_card(); /* gc_task runs the GUI meanwhile */
            return;
        case ENTER_WAIT:
            if (time_us_64() - since >= REMOVAL_US)
                start_sdgecko();
            break;
        case SDGECKO_RUNNING:
            sdgecko_task();
            if (leave_requested || sdgecko_exit_requested()) {
                puts(leave_requested ? "SDGecko Mode: leaving" : "SDGecko Mode: exit command from the GameCube");
                gui_sdgecko_switching();
                sdgecko_stop(); /* card reads as removed from here */
                report_removed();
                state = LEAVE_REMOUNT;
            }
            break;
        case LEAVE_REMOUNT:
            /* Retried until the card answers again; the GUI shows why */
            if (remount()) {
                state = LEAVE_WAIT;
            } else if (time_us_64() - since >= REMOVAL_US) {
                gui_sdgecko_error("SD remount failed");
                since = time_us_64();
            }
            break;
        case LEAVE_WAIT:
            if (time_us_64() - since >= REMOVAL_US)
                start_memory_card();
            break;
    }

    /* gc_task does this in memory card mode */
    gui_task();
    input_task();
    oled_task();
}
