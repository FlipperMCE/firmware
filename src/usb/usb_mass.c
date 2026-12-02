#include "usb_mass.h"

#include <stdio.h>

#include "device_mode.h"
#include "gc.h"
#include "gui.h"
#include "sd.h"
#include "serial_input.h"
#include "usb_session.h"
#include "usb_storage.h"

static enum {
    GC_RUNNING,
    STOPPING_CARD,
    USB_STORAGE,
    MOUNT_FAILED,
    REMOUNT_REQUESTED,
} state;

static uint32_t sectors; /* read while mounted: unmounting ends the card */

bool usb_mass_enter(void) {
    sectors = sd_sector_count();
    if (!sectors)
        return false;
    state = STOPPING_CARD;
    return true;
}

bool usb_mass_retry_mount(void) {
    if (state != MOUNT_FAILED)
        return false;
    state = REMOUNT_REQUESTED;
    return true;
}

static void back_to_gc(void) {
    state = GC_RUNNING;
    device_mode_set(DEVICE_MODE_MC);
}

static void remount_card(void) {
    usb_session_disconnect();
    serial_input_reset();
    bool mounted = gc_reclaim();
    usb_session_set_profile(USB_PROFILE_SERIAL);
    if (mounted) {
        /* Keep the current card and channel even when Card Restore is off. */
        gui_usb_storage_leave();
        gc_resume();
        back_to_gc();
    } else {
        gui_usb_storage_error();
        state = MOUNT_FAILED;
    }
}

static void start_export(void) {
    if (!usb_storage_begin(sectors)) {
        remount_card();
        return;
    }
    gui_usb_storage_activate();
    serial_input_reset();
    usb_session_set_profile(USB_PROFILE_STORAGE);
    state = USB_STORAGE;
}

static void stop_card(void) {
    switch (gc_release()) {
        case GC_HANDOFF_BUSY:
            return;
        case GC_HANDOFF_FAILED:
            puts("ERR memory card busy or not saved, staying in memory card mode");
            gui_usb_storage_denied();
            back_to_gc();
            return;
        case GC_HANDOFF_DONE:
            start_export();
            return;
    }
}

void usb_mass_task(void) {
    switch (state) {
        case GC_RUNNING:
            break;
        case STOPPING_CARD:
            stop_card();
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
}
