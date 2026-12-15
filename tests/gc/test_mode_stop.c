/*
 * Leaving memory card mode (gc.c, card_stop()): the card leaves the bus at a
 * command boundary and is saved, or the switch is refused after
 * STOP_TIMEOUT_US and memory card mode stays. Core 1 and the card are stubs.
 */
#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "settings.h"

#define MMCEMAN_CMDS_SET_ACCESS_MODE 0xA
volatile uint8_t mmceman_cmd;
volatile uint8_t mmceman_mode;

static uint64_t now;
uint64_t time_us_64(void) { return now; }

static device_mode_t mode = DEVICE_MODE_MC, refused_target = DEVICE_MODE_COUNT;
device_mode_t settings_get_mode(bool current) { (void)current; return mode; }
void settings_set_mode(device_mode_t m) { mode = m; }
void settings_save_mode(void) {}
void gui_mode_refused(device_mode_t target) { refused_target = target; }
void gui_do_gc_card_switch(void) {}
void main_sleep_ms(unsigned ms) { (void)ms; }

/* The card: on the bus unless an exit was asked for and Core 1 let it go
 * (core1_free). Enter puts it back. */
static bool card_wanted = true, card_on = true, core1_free, storage_idle = true, close_ok = true;
static int exits, enters, closes;
bool gc_memory_card_exit(void) {
    exits++;
    card_wanted = false;
    if (core1_free)
        card_on = false;
    return !card_on;
}
void gc_memory_card_enter(void) {
    enters++;
    card_wanted = card_on = true;
}
void gc_memory_card_unload(void) {}
void gc_memory_card_main(void) {}
bool gc_mmceman_storage_idle(void) { return storage_idle; }
bool gc_cardman_close(void) { closes++; return close_ok; }

void gc_cardman_init(void) {}
void gc_cardman_open(void) {}
void gc_cardman_task(void) {}
void gc_cardman_request_reload(void) {}
bool gc_cardman_is_idle(void) { return true; }
bool gc_cardman_is_accessible(void) { return true; }
void gc_dirty_clear(void) {}
void gc_mc_data_interface_init(void) {}
void gc_mc_data_interface_task(void) {}
bool gc_mc_data_interface_write_occured(void) { return false; }
void gc_mmceman_task(void) {}
void gc_mmceman_ack(void) {}
void gc_mmceman_block_init(void) {}
void gc_mmceman_block_task(void) {}
void gc_mmceman_block_reset_status(void) {}
void gc_mmceman_block_set_exclusive(bool exclusive) { (void)exclusive; }
void multicore_launch_core1(void (*entry)(void)) { (void)entry; }
void multicore_reset_core1(void) {}
bool sd_unmount_checked(void) { return true; }
bool sd_sync_device(void) { return true; }
bool sd_remount(void) { return true; }

#include "../../src/gc.c"

static void reset(void) {
    now = 1000;
    mode = DEVICE_MODE_MC;
    refused_target = DEVICE_MODE_COUNT;
    card_wanted = card_on = true;
    core1_free = false;
    storage_idle = close_ok = true;
    exits = enters = closes = 0;
    stop_deadline = 0;
    stop_exiting = false;
}

/* Off the bus once Core 1 reaches a command boundary, then saved */
static void test_stop(void) {
    reset();
    mode = DEVICE_MODE_SDGECKO;
    assert(gc_card_task() && exits == 1 && !card_wanted && card_on);
    /* Its MMCE request keeps the storage busy: the exit stays asked for */
    storage_idle = false;
    now += 100000;
    assert(gc_card_task() && exits == 2);
    core1_free = true;
    assert(!gc_card_task() && !card_on && closes == 1 && enters == 0);
    assert(mode == DEVICE_MODE_SDGECKO && !stop_exiting && !stop_deadline);
}

/* The console keeps the card busy: refused after STOP_TIMEOUT_US, the card
 * is plugged back in and memory card mode selected again */
static void test_stop_timeout(void) {
    reset();
    mode = DEVICE_MODE_USBGECKO;
    assert(gc_card_task() && !card_wanted);
    now += STOP_TIMEOUT_US - 1;
    assert(gc_card_task() && enters == 0);
    now += 2;
    assert(gc_card_task() && enters == 1 && card_wanted && closes == 0);
    assert(mode == DEVICE_MODE_MC && refused_target == DEVICE_MODE_USBGECKO && !stop_exiting);
}

/* A card switch under way (storage not idle): no exit, and the refusal does
 * not plug in the card the switch closed */
static void test_stop_during_switch(void) {
    reset();
    storage_idle = false;
    card_wanted = card_on = false; /* the switch has it off the bus */
    mode = DEVICE_MODE_SDGECKO;
    assert(gc_card_task() && exits == 0);
    now += STOP_TIMEOUT_US + 1;
    assert(gc_card_task() && exits == 0 && enters == 0 && !card_wanted);
    assert(mode == DEVICE_MODE_MC && refused_target == DEVICE_MODE_SDGECKO);
}

/* The card cannot be saved: back on the bus, memory card mode stays */
static void test_stop_close_fails(void) {
    reset();
    core1_free = true;
    close_ok = false;
    mode = DEVICE_MODE_USB_STORAGE;
    assert(gc_card_task() && closes == 1 && enters == 1 && card_on);
    assert(mode == DEVICE_MODE_MC && refused_target == DEVICE_MODE_USB_STORAGE && !stop_exiting);
}

/* Memory card mode selected again while the exit waits: withdrawn */
static void test_stop_withdrawn(void) {
    reset();
    mode = DEVICE_MODE_SDGECKO;
    assert(gc_card_task() && !card_wanted);
    mode = DEVICE_MODE_MC;
    assert(gc_card_task() && enters == 1 && card_wanted && !stop_exiting && !stop_deadline);
    assert(gc_card_task() && enters == 1);
}

int main(void) {
    test_stop();
    test_stop_timeout();
    test_stop_during_switch();
    test_stop_close_fails();
    test_stop_withdrawn();
    return 0;
}
