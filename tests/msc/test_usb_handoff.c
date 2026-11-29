#include "usb_mass.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

volatile uint8_t mmceman_cmd;

static uint64_t now;
static bool park_requested, parked, console_raw, dirty, load_complete = true;
static bool mounted = true, card_open = true, usb_raw, attached = true, ejected;
static bool cache_ok = true, close_ok = true, unmount_ok = true, remount_ok = true;
static unsigned card_opens;

uint64_t time_us_64(void) { return now; }

bool gc_mmceman_storage_idle(void) {
    return mounted && card_open && !console_raw && !mmceman_cmd && !dirty;
}
bool gc_mmceman_block_get_sd_mode(void) { return console_raw; }
bool gc_mmceman_block_idle(void) { return !console_raw; }

void gc_memory_card_request_usb_pause(bool pause) { park_requested = pause; }
bool gc_memory_card_usb_paused(void) { return parked; }
bool gc_dirty_empty(void) { assert(parked); return !dirty; }
void gc_mc_data_interface_task(void) { assert(parked && mounted && card_open && !usb_raw); }
bool gc_cardman_is_idle(void) { return load_complete; }
void gc_cardman_task(void) { assert(parked && mounted && card_open && !usb_raw); }

bool gc_cardman_close_synced(void) {
    assert(parked && mounted && card_open && !dirty && !usb_raw);
    card_open = false;
    return close_ok;
}
void gc_cardman_open(void) {
    assert(parked && mounted && !card_open && !usb_raw);
    ++card_opens;
    card_open = true;
    load_complete = false;
}

uint32_t sd_sector_count(void) { assert(parked && mounted); return 16; }
bool sd_sync_cache(void) { assert(parked && mounted && !dirty && !usb_raw); return cache_ok; }
bool sd_unmount_checked(void) {
    assert(parked && mounted && !card_open && !usb_raw);
    if (unmount_ok)
        mounted = false;
    return unmount_ok;
}
bool sd_sync_device(void) { assert(parked && !mounted && !attached && !usb_raw); return true; }
bool sd_remount(void) {
    assert(parked && !mounted && !attached && !usb_raw);
    mounted = remount_ok;
    return remount_ok;
}

void serial_input_reset(void) {}
void usb_session_set_mass(bool mass) {
    assert(mass == usb_raw);
    attached = true;
}
void usb_session_disconnect(void) { assert(!usb_raw); attached = false; }

bool usb_storage_begin(uint32_t sectors) {
    assert(sectors == 16 && parked && !mounted && !card_open && !usb_raw);
    usb_raw = true;
    return true;
}
bool usb_storage_ejected(void) { return ejected; }
void usb_storage_end(void) { assert(usb_raw && ejected); usb_raw = ejected = false; }

static void request_and_park(void) {
    assert(usb_mass_request() && usb_mass_busy() && park_requested);
    usb_mass_task();
    assert(mounted && card_open && !usb_raw);
    parked = true;
    usb_mass_task();
}

static void finish_resume(void) {
    assert(!park_requested && !usb_raw && usb_mass_busy());
    parked = false;
    usb_mass_task();
    assert(!usb_mass_busy() && mounted && card_open);
}

static void fail_close_or_unmount(void) {
    unsigned before = card_opens;
    request_and_park();
    usb_mass_task();
    assert(usb_mass_busy() && park_requested && mounted && !usb_raw && card_opens == before + 1);
    usb_mass_task();
    assert(park_requested);
    load_complete = true;
    usb_mass_task();
    finish_resume();
}

int main(void) {
    console_raw = true;
    assert(!usb_mass_request());
    console_raw = false;

    assert(usb_mass_request());
    now += 250001;
    usb_mass_task();
    finish_resume();

    assert(usb_mass_request());
    mmceman_cmd = 1;
    usb_mass_task();
    assert(mmceman_cmd == 1);
    mmceman_cmd = 0;
    finish_resume();

    request_and_park();
    dirty = true;
    usb_mass_task();
    assert(park_requested && mounted && !usb_raw);
    now += 1000001;
    usb_mass_task();
    assert(dirty);
    finish_resume();
    dirty = false;

    request_and_park();
    cache_ok = false;
    usb_mass_task();
    finish_resume();
    cache_ok = true;

    close_ok = false;
    fail_close_or_unmount();
    close_ok = true;
    unmount_ok = false;
    fail_close_or_unmount();
    unmount_ok = true;

    request_and_park();
    usb_mass_task();
    assert(usb_raw && !mounted && !card_open && parked);
    attached = false;
    usb_mass_task();
    assert(usb_raw && park_requested && !mounted && !usb_mass_retry_mount());
    attached = true;
    ejected = true;
    usb_mass_task();
    assert(!usb_raw && !mounted && !card_open);

    remount_ok = false;
    usb_mass_task();
    assert(park_requested && attached && !mounted && !card_open);
    assert(!usb_mass_request() && usb_mass_retry_mount());
    /* Retrying may have reopened CDC. Keep it disconnected until the mount attempt. */
    remount_ok = true;
    usb_mass_task();
    assert(park_requested && mounted && card_open);
    load_complete = true;
    usb_mass_task();
    finish_resume();

    puts("USB storage handoff tests passed");
}
