#include "sdgecko_mode.h"

#include <stdio.h>

#include "device_mode.h"
#include "gc.h"
#include "gui.h"
#include "sd.h"
#include "sdgecko/sdgecko.h"
#include "settings.h"

#include "pico/time.h"

/* How long the card reads as removed on a switch: the GameCube only
 * re-initialises a device after it has seen it disappear. */
#define REMOVAL_US        1000000u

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

/* The card reads as removed from now on: the stopped mode left its presence
 * line low. */
static void start_removal(void) {
    since = time_us_64();
}

/* Filesystem is back: run the memory card again */
static void start_memory_card(void) {
    settings_set_sdgecko_mode(false);
    gc_start(); /* opens the card (GUI shows the loading screen), starts Core 1 */
    state = MC_RUNNING;
    device_mode_set(DEVICE_MODE_MC);
}

static void start_sdgecko(void) {
    settings_set_sdgecko_mode(true); /* flash write while Core 1 is off */
    if (!sdgecko_start()) {
        puts("ERR SD card unusable for SDGecko Mode");
        gui_sdgecko_error("SD card unusable");
        sdgecko_report_removed();
        start_removal();
        state = gc_reclaim() ? LEAVE_WAIT : LEAVE_REMOUNT;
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
        return;
    }
    device_mode_set(DEVICE_MODE_SDGECKO);
    gui_sdgecko_switching();
    sdgecko_report_removed(); /* nothing has driven it since power-on */
    start_removal();
    if (!sd_unmount_checked()) {
        puts("ERR SD card busy, starting as memory card");
        start_memory_card();
        return;
    }
    state = ENTER_WAIT;
}

bool sdgecko_mode_enter(void) {
    gui_sdgecko_switching();
    state = ENTER_STOP_MC;
    return true;
}

bool sdgecko_mode_leave(void) {
    if (state != SDGECKO_RUNNING)
        return false;
    leave_requested = true;
    return true;
}

bool sdgecko_mode_running(void) {
    return state == SDGECKO_RUNNING;
}

static void stop_memory_card(void) {
    switch (gc_release()) {
        case GC_HANDOFF_BUSY:
            return;
        case GC_HANDOFF_FAILED:
            puts("ERR memory card busy or not saved, staying in memory card mode");
            gui_sdgecko_refused();
            state = MC_RUNNING;
            device_mode_set(DEVICE_MODE_MC);
            return;
        case GC_HANDOFF_DONE:
            gc_stop(); /* Core 1 and PIO0 for SDGecko Mode */
            start_removal();
            state = ENTER_WAIT;
            return;
    }
}

void sdgecko_mode_task(void) {
    switch (state) {
        case MC_RUNNING:
            break;
        case ENTER_STOP_MC:
            stop_memory_card();
            break;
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
                start_removal();
                state = LEAVE_REMOUNT;
            }
            break;
        case LEAVE_REMOUNT:
            /* Retried until the card answers again; the GUI shows why */
            if (gc_reclaim()) {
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
}
