#include "gc.h"

#include <stdio.h>

#include "card_emu/gc_mc_data_interface.h"
#include "card_emu/gc_memory_card.h"
#include "gc_cardman.h"
#include "gc_dirty.h"
#include "gui.h"
#include "main.h"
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
static bool stop_exiting; /* card_stop() asked the card off the bus */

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

static uint64_t card_stopped_at; /* 0: Core 1 has not stopped since power-on */
static bool exclusive_running;

void gc_card_init(void) {
    if (card_running) {
        /* Back from exclusive mode: the card reloads like on a card switch
         * (off the bus, opened, back with INT), which libogc2 waits for */
        gc_cardman_request_reload();
        gc_mmceman_ack();
        return;
    }

    settings_save_mode(); /* flash write: Core 1 not running yet */
    /* Off the bus long enough for the console to see the card again */
    if (card_stopped_at) {
        const uint64_t since_ms = (time_us_64() - card_stopped_at) / 1000u;
        if (since_ms < MODE_REMOVAL_MS)
            main_sleep_ms(MODE_REMOVAL_MS - (unsigned)since_ms);
    }
    gc_dirty_clear();
    gc_open_card();
    multicore_launch_core1(gc_memory_card_main);
    gc_memory_card_enter();
    card_running = true;
}

/* Another mode was selected: true once the card is off the bus (unplugged
 * at a command boundary) and saved. Gives up after STOP_TIMEOUT_US, plugs the
 * card back in and selects memory card mode again. */
static bool card_stop(void) {
    if (!stop_deadline)
        stop_deadline = time_us_64() + STOP_TIMEOUT_US;

    /* Not during a card switch: it plugs the next card in itself */
    if (gc_mmceman_storage_idle())
        stop_exiting = true;
    if (stop_exiting && gc_memory_card_exit()) {
        if (gc_cardman_close()) {
            stop_deadline = 0;
            stop_exiting = false;
            return true;
        }
        puts("ERR could not save the card");
    } else if (time_us_64() < stop_deadline) {
        return false; /* the console is busy with the card: try again */
    }

    stop_deadline = 0;
    if (stop_exiting)
        gc_memory_card_enter(); /* withdraws the exit */
    stop_exiting = false;
    puts("ERR memory card busy or not saved, staying in memory card mode");
    const device_mode_t target = settings_get_mode(true);
    settings_set_mode(DEVICE_MODE_MC);
    gui_mode_refused(target);
    return false;
}

bool gc_card_task(void) {
    gc_service();

    switch (access_mode_request()) {
        case 1:
            /* Once the console's writes are saved */
            if (gc_mc_data_interface_write_occured())
                break;
            if (gc_cardman_close()) {
                settings_set_mode(DEVICE_MODE_MMCE_EXCLUSIVE);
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

    if (settings_get_mode(true) == DEVICE_MODE_MC) {
        stop_deadline = 0;
        if (stop_exiting)
            gc_memory_card_enter(); /* memory card mode selected again */
        stop_exiting = false;
        return true;
    }
    return !card_stop();
}

void gc_card_deinit(void) {
    if (settings_get_mode(true) == DEVICE_MODE_MMCE_EXCLUSIVE)
        return; /* Core 1 keeps answering the console */
    /* Core 1 and PIO0 for the next mode */
    multicore_reset_core1();
    gc_memory_card_unload();
    card_running = false;
    card_stopped_at = time_us_64();
}

/* --------------------------------------------------------- MMCE exclusive */

void gc_exclusive_init(void) {
    if (!sd_unmount_checked()) {
        puts("ERR SD card busy, no exclusive access");
        /* Memory card mode reloads the card and acknowledges: no INT */
        settings_set_mode(DEVICE_MODE_MC);
        return;
    }
    gc_mmceman_block_reset_status();
    gc_mmceman_block_set_exclusive(true);
    gc_mmceman_ack();
    exclusive_running = true;
}

bool gc_exclusive_task(void) {
    if (!exclusive_running)
        return false;
    gc_service();

    switch (access_mode_request()) {
        case 0:
            if (sd_sync_device() && sd_remount()) {
                settings_set_mode(DEVICE_MODE_MC);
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
    return settings_get_mode(true) == DEVICE_MODE_MMCE_EXCLUSIVE;
}

void gc_exclusive_deinit(void) {
    gc_mmceman_block_set_exclusive(false);
    exclusive_running = false;
}
