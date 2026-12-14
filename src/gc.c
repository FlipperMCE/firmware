#include "gc.h"

#include <stdio.h>

#include "card_emu/gc_mc_data_interface.h"
#include "card_emu/gc_memory_card.h"
#include "gc_cardman.h"
#include "gc_dirty.h"
#include "gui.h"
#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "pico/multicore.h"
#include "pico/time.h"
#include "sd.h"
#include "settings.h"

/* How long a requested switch waits for the console to leave the card alone */
#define STOP_TIMEOUT_US 3000000u

static bool card_running; /* Core 1 runs the memory card emulation */
static uint64_t stop_deadline;

void gc_open_card(void) {
    gui_do_gc_card_switch();
    gc_cardman_open();
}

void gc_init(void) {
    gc_mc_data_interface_init();
    gc_mmceman_block_init();
    gc_cardman_init();
}

/* Both modes, every main loop pass */
static void gc_service(void) {
    gc_mmceman_task();
    gc_cardman_task();

    /* Not while a card switch has the card closed */
    if (gc_cardman_is_idle() && gc_cardman_is_accessible())
        gc_mc_data_interface_task();
    /* Also during a card switch: it waits for MMCE requests to finish */
    gc_mmceman_block_task();
}

/* The console's access mode request (MMCE Set Access Mode), if any:
 * 1 exclusive, 0 shared, -1 none. Core 1 waits until it is acknowledged. */
static int access_mode_request(void) {
    if (mmceman_cmd != MMCEMAN_CMDS_SET_ACCESS_MODE)
        return -1;
    atomic_thread_fence(memory_order_acquire);
    return mmceman_mode ? 1 : 0;
}

/* ----------------------------------------------------------- memory card */

static bool card_init(void) {
    if (card_running) {
        /* Back from exclusive mode: the card reloads like on a card switch
         * (off the bus, opened, back with INT), which libogc2 waits for */
        gc_cardman_request_reload();
        gc_mmceman_ack();
        return true;
    }

    settings_set_start_mode(DEVICE_MODE_MC); /* flash write: Core 1 not running yet */
    device_mode_wait_removed();
    gc_dirty_clear();
    gc_open_card();
    multicore_launch_core1(gc_memory_card_main);
    gc_memory_card_enter();
    card_running = true;
    return true;
}

/* Another mode was requested: true once Core 1 stopped at a command boundary
 * and the card is saved. Gives up after STOP_TIMEOUT_US. */
static bool card_stop(void) {
    if (!stop_deadline)
        stop_deadline = time_us_64() + STOP_TIMEOUT_US;

    if (gc_mmceman_storage_idle() && gc_memory_card_exit()) {
        if (gc_cardman_close()) {
            stop_deadline = 0;
            return true;
        }
        puts("ERR could not save the card");
        gc_memory_card_enter();
    } else if (time_us_64() < stop_deadline) {
        return false; /* the console is busy with the card: try again */
    }

    stop_deadline = 0;
    puts("ERR memory card busy or not saved, staying in memory card mode");
    device_mode_cancel();
    return false;
}

static bool card_task(void) {
    gc_service();

    switch (access_mode_request()) {
        case 1:
            /* Once the console's writes are saved */
            if (gc_mc_data_interface_write_occured())
                break;
            if (gc_cardman_close()) {
                device_mode_next(DEVICE_MODE_MMCE_EXCLUSIVE);
                return false;
            }
            puts("ERR could not save the card, no exclusive access");
            gc_mmceman_ack(); /* refused: Core 1 sends no INT */
            break;
        case 0:
            gc_mmceman_ack(); /* shared already */
            break;
        default:
            break;
    }

    if (device_mode_requested() == DEVICE_MODE_MC) {
        stop_deadline = 0;
        return true;
    }
    return !card_stop();
}

static void card_deinit(void) {
    if (device_mode_requested() == DEVICE_MODE_MMCE_EXCLUSIVE)
        return; /* Core 1 keeps answering the console */
    gc_memory_card_stop(); /* Core 1 and PIO0 for the next mode */
    card_running = false;
}

const run_mode_t gc_card_mode = {
    .name = "Memory Card",
    .keeps_card = true,
    .init = card_init,
    .task = card_task,
    .deinit = card_deinit,
};

/* --------------------------------------------------------- MMCE exclusive */

static bool exclusive_init(void) {
    if (!sd_unmount_checked()) {
        puts("ERR SD card busy, no exclusive access");
        return false; /* memory card mode acknowledges: no INT */
    }
    gc_mmceman_block_reset_status();
    gc_mmceman_block_set_exclusive(true);
    gc_mmceman_ack();
    return true;
}

static bool exclusive_task(void) {
    gc_service();

    switch (access_mode_request()) {
        case 0:
            if (sd_sync_device() && sd_remount()) {
                device_mode_next(DEVICE_MODE_MC);
                return false;
            }
            puts("ERR SD remount failed, staying in exclusive mode");
            gc_mmceman_ack();
            break;
        case 1:
            gc_mmceman_ack(); /* exclusive already */
            break;
        default:
            break;
    }
    return true;
}

static void exclusive_deinit(void) {
    gc_mmceman_block_set_exclusive(false);
}

const run_mode_t gc_exclusive_mode = {
    .name = "MMCE Exclusive",
    .keeps_card = true,
    .init = exclusive_init,
    .task = exclusive_task,
    .deinit = exclusive_deinit,
};
