#include "usb_mass.h"

#include <stdio.h>

#include "card_emu/gc_mc_data_interface.h"
#include "card_emu/gc_memory_card.h"
#include "gc_cardman.h"
#include "gc_dirty.h"
#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "pico/time.h"
#include "sd.h"
#include "serial_input.h"
#include "usb_session.h"
#include "usb_storage.h"
#if WITH_GUI
#include "gui.h"
#include "oled.h"
#endif

static enum {
    GC_RUNNING,
    PARKING_EXI,
    FLUSHING_CARD,
    EXPORTING_SD,
    REMOUNTING_SD,
    MOUNT_FAILED,
    LOADING_CARD,
    RESUMING_EXI,
} state;
static uint64_t deadline;

bool usb_mass_busy(void) {
    return state != GC_RUNNING;
}

bool usb_mass_request(void) {
    if (usb_mass_busy() || !gc_mmceman_storage_idle() || gc_memory_card_usb_paused())
        return false;

    deadline = time_us_64() + 250000;
    gc_memory_card_request_usb_pause(true);
    state = PARKING_EXI;
    return true;
}

bool usb_mass_retry_mount(void) {
    if (state != MOUNT_FAILED)
        return false;
    state = REMOUNTING_SD;
    return true;
}

static void cancel_handoff(const char *message) {
    puts(message);
#if WITH_GUI
    gui_usb_storage_denied();
#endif
    gc_memory_card_request_usb_pause(false);
    state = RESUMING_EXI;
}

static void load_card(void) {
    /* Card manager still holds the original selection, even with Card Restore off. */
#if WITH_GUI
    gui_leave_usb_storage();
#endif
    gc_cardman_open();
    state = LOADING_CARD;
}

static void start_export(void) {
    uint32_t sectors = sd_sector_count();
    if (sectors == 0 || !sd_sync_cache()) {
        cancel_handoff("ERR could not sync the card for USB storage");
        return;
    }
    if (!gc_cardman_close_synced() || !sd_unmount_checked()) {
        puts("ERR SD handoff failed; reloading the card");
        load_card();
        return;
    }
    if (!usb_storage_begin(sectors)) {
        state = REMOUNTING_SD;
        return;
    }
#if WITH_GUI
    gui_activate_usb_storage();
#endif
    serial_input_reset();
    usb_session_set_mass(true);
    state = EXPORTING_SD;
}

void usb_mass_task(void) {
    switch (state) {
        case GC_RUNNING:
            return;
        case PARKING_EXI:
            /* A pending EXI command wins the handoff race. Let GC service it. */
            if (gc_mmceman_block_get_sd_mode() || mmceman_cmd || time_us_64() >= deadline) {
                cancel_handoff("ERR EXI did not become idle");
            } else if (gc_memory_card_usb_paused()) {
                if (mmceman_cmd || gc_mmceman_block_get_sd_mode() || !gc_mmceman_block_idle()) {
                    cancel_handoff("ERR EXI request is pending");
                } else {
                    deadline = time_us_64() + 1000000;
                    state = FLUSHING_CARD;
                }
            }
            break;
        case FLUSHING_CARD:
            if (gc_dirty_empty())
                start_export();
            else if (time_us_64() >= deadline)
                cancel_handoff("ERR pending card writes could not be flushed");
            else
                gc_mc_data_interface_task();
            break;
        case EXPORTING_SD:
            if (usb_storage_ejected()) {
                usb_storage_end();
                state = REMOUNTING_SD;
            }
            break;
        case REMOUNTING_SD: {
            usb_session_disconnect();
            serial_input_reset();
            bool mounted = sd_sync_device() && sd_remount();
            usb_session_set_mass(false);
            if (mounted) {
                load_card();
            } else {
#if WITH_GUI
                gui_usb_storage_error();
#endif
                state = MOUNT_FAILED;
            }
            break;
        }
        case MOUNT_FAILED:
            break;
        case LOADING_CARD:
            gc_cardman_task();
            if (gc_cardman_is_idle()) {
                gc_memory_card_request_usb_pause(false);
                state = RESUMING_EXI;
            }
            break;
        case RESUMING_EXI:
            if (!gc_memory_card_usb_paused())
                state = GC_RUNNING;
            break;
    }

#if WITH_GUI
    if (usb_mass_busy()) {
        gui_task();
        oled_task();
    }
#endif
}
