/*
 * Leaving memory card mode (gc.c, card_stop()): the card leaves the bus and is
 * saved, or the switch is refused after STOP_TIMEOUT_US and memory card mode
 * stays. Core 1 and the card are stubs.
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

/* The card: gc_memory_card_exit() returns once it is off the bus */
static bool card_on = true, storage_idle = true, close_ok = true;
static int exits, enters, closes;
void gc_memory_card_exit(void) {
    assert(card_on);
    exits++;
    card_on = false;
}
void gc_memory_card_enter(void) {
    enters++;
    card_on = true;
}
void gc_memory_card_unload(void) {}
void gc_memory_card_main(void) {}
bool gc_mmceman_storage_idle(void) { return storage_idle; }
bool gc_cardman_close(void) { assert(!card_on); closes++; return close_ok; }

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
bool gc_mmceman_block_task(void) { return false; }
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
    card_on = storage_idle = close_ok = true;
    exits = enters = closes = 0;
    stop_deadline = 0;
}

/* Off the bus and saved, once the console leaves the card alone */
static void test_stop(void) {
    reset();
    mode = DEVICE_MODE_SDGECKO;
    storage_idle = false;
    assert(gc_card_task() && exits == 0);
    now += STOP_TIMEOUT_US - 1;
    storage_idle = true;
    assert(!gc_card_task() && !card_on && exits == 1 && closes == 1 && enters == 0);
    assert(mode == DEVICE_MODE_SDGECKO && !stop_deadline);
}

/* The console keeps using the card, or a card switch is under way: refused
 * after STOP_TIMEOUT_US, memory card mode selected again. The card stays as
 * it is: the switch plugs it in. */
static void test_stop_timeout(void) {
    for (int switching = 0; switching <= 1; ++switching) {
        reset();
        storage_idle = false;
        card_on = !switching;
        mode = DEVICE_MODE_USBGECKO;
        assert(gc_card_task());
        now += STOP_TIMEOUT_US - 1;
        assert(gc_card_task() && mode == DEVICE_MODE_USBGECKO);
        now += 2;
        assert(gc_card_task() && exits == 0 && enters == 0 && closes == 0);
        assert(mode == DEVICE_MODE_MC && refused_target == DEVICE_MODE_USBGECKO && !stop_deadline);
    }
}

/* The card cannot be saved: back on the bus, memory card mode stays */
static void test_stop_close_fails(void) {
    reset();
    close_ok = false;
    mode = DEVICE_MODE_USB_STORAGE;
    assert(gc_card_task() && closes == 1 && enters == 1 && card_on);
    assert(mode == DEVICE_MODE_MC && refused_target == DEVICE_MODE_USB_STORAGE && !stop_deadline);
}

/* Memory card mode selected again meanwhile: the next request waits anew */
static void test_stop_withdrawn(void) {
    reset();
    storage_idle = false;
    mode = DEVICE_MODE_SDGECKO;
    assert(gc_card_task() && stop_deadline);
    mode = DEVICE_MODE_MC;
    assert(gc_card_task() && !stop_deadline && card_on && exits == 0);
}

int main(void) {
    test_stop();
    test_stop_timeout();
    test_stop_close_fails();
    test_stop_withdrawn();
    return 0;
}
