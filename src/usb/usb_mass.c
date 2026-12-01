#include "usb_mass.h"

#include <stdio.h>

#include "card_emu/gc_memory_card.h"
#include "gc.h"
#include "gc_cardman.h"
#include "gui.h"
#include "mmceman/gc_mmceman.h"
#include "oled.h"
#include "sd.h"
#include "sdgecko_mode.h"
#include "serial_input.h"
#include "settings.h"
#include "usb_session.h"
#include "usb_storage.h"

static enum {
    GC_RUNNING,
    STORAGE_REQUESTED,
    FLUSHING_CARD,
    USB_STORAGE,
    MOUNT_FAILED,
    REMOUNT_REQUESTED,
} state;

bool usb_mass_busy(void) {
    return state != GC_RUNNING;
}

bool usb_mass_request(void) {
    if (usb_mass_busy() || !sdgecko_mode_is_mc() || !gc_mmceman_storage_idle())
        return false;

    state = STORAGE_REQUESTED;
    return true;
}

bool usb_mass_retry_mount(void) {
    if (state != MOUNT_FAILED)
        return false;
    state = REMOUNT_REQUESTED;
    return true;
}

static void deny_handoff(const char *message) {
    puts(message);
    gui_usb_storage_denied();
    state = GC_RUNNING;
}

static void reopen_card(void) {
    /* Keep the current card and channel even when Card Restore is off. */
    gui_leave_usb_storage();
    gc_open_card();
    gc_memory_card_enter();
    state = GC_RUNNING;
}

static void remount_card(void) {
    usb_session_disconnect();
    serial_input_reset();
    bool mounted = sd_sync_device() && sd_remount();
    if (mounted)
        settings_load_sd();
    usb_session_set_mass(false);
    if (mounted) {
        reopen_card();
    } else {
        gui_usb_storage_error();
        state = MOUNT_FAILED;
    }
}

static void start_export(void) {
    uint32_t sectors = sd_sector_count();
    if (sectors == 0 || !gc_cardman_close(true)) {
        gc_memory_card_enter();
        deny_handoff("ERR could not persist the card and hand off the SD");
        return;
    }
    if (!usb_storage_begin(sectors)) {
        remount_card();
        return;
    }
    gui_activate_usb_storage();
    serial_input_reset();
    usb_session_set_mass(true);
    state = USB_STORAGE;
}

void usb_mass_task(void) {
    switch (state) {
        case GC_RUNNING:
            return;
        case STORAGE_REQUESTED:
            if (gc_memory_card_try_exit()) {
                state = FLUSHING_CARD;
            } else {
                deny_handoff("ERR EXI did not become idle");
            }
            break;
        case FLUSHING_CARD:
            start_export();
            break;
        case USB_STORAGE:
            if (usb_storage_ejected()) {
                usb_storage_end();
                remount_card();
            }
            break;
        case REMOUNT_REQUESTED:
            remount_card();
            break;
        case MOUNT_FAILED:
            break;
    }

    if (usb_mass_busy()) {
        gui_task();
        oled_task();
    }
}
