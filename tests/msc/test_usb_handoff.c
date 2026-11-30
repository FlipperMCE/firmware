#include "usb_mass.h"
#include "gc_cardman.h"
#include "settings.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static bool worker_running = true, exi_idle = true, console_raw, dirty, pending_mmce;
static bool mounted = true, card_open = true, usb_raw, attached = true, ejected;
static bool cache_ok = true, close_ok = true, unmount_ok = true, remount_ok = true;
static unsigned card_opens, settings_loads, denials, mount_errors;

bool gc_mmceman_storage_idle(void) {
    return mounted && card_open && !console_raw && !pending_mmce && !dirty;
}

bool gc_memory_card_try_exit(void) {
    assert(worker_running && mounted && card_open && !usb_raw);
    if (!exi_idle || pending_mmce)
        return false;

    worker_running = false;
    return true;
}

void gc_memory_card_enter(void) {
    assert(!worker_running && mounted && card_open && !usb_raw);
    worker_running = true;
}

bool gc_cardman_close(bool unmount) {
    assert(unmount && !worker_running && mounted && card_open && !usb_raw);
    if (dirty || !cache_ok || !close_ok || !unmount_ok)
        return false;

    card_open = false;
    mounted = false;
    return true;
}

void settings_load_sd(void) {
    assert(!worker_running && mounted && !card_open && !usb_raw && !attached);
    ++settings_loads;
}

void gc_open_card(void) {
    assert(!worker_running && mounted && !card_open && !usb_raw);
    assert(settings_loads == card_opens + 1);
    ++card_opens;
    card_open = true;
}

uint32_t sd_sector_count(void) { assert(!worker_running && mounted); return 16; }
bool sd_sync_device(void) { assert(!worker_running && !mounted && !attached && !usb_raw); return true; }
bool sd_remount(void) {
    assert(!worker_running && !mounted && !attached && !usb_raw);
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
    assert(sectors == 16 && !worker_running && !mounted && !card_open && !usb_raw);
    usb_raw = true;
    return true;
}
bool usb_storage_ejected(void) { return ejected; }
void usb_storage_end(void) { assert(usb_raw && ejected); usb_raw = ejected = false; }

void gui_task(void) {}
void oled_task(void) {}
void gui_activate_usb_storage(void) { assert(usb_raw && !worker_running); }
void gui_usb_storage_denied(void) { ++denials; }
void gui_usb_storage_error(void) { assert(!mounted && !worker_running); ++mount_errors; }
void gui_leave_usb_storage(void) { assert(mounted && !worker_running); }

static void request_and_stop(void) {
    assert(usb_mass_request() && usb_mass_busy());
    assert(worker_running);
    usb_mass_task();
    assert(!worker_running && mounted && card_open && !usb_raw);
}

static void assert_running(void) {
    assert(!usb_mass_busy() && worker_running && mounted && card_open && !usb_raw);
}

static void fail_close_or_unmount(void) {
    request_and_stop();
    usb_mass_task();
    assert_running();
    assert(card_opens == 0 && settings_loads == 0);
}

int main(void) {
    console_raw = true;
    assert(!usb_mass_request());
    console_raw = false;

    exi_idle = false;
    assert(usb_mass_request());
    usb_mass_task();
    assert_running();
    assert(denials == 1);
    exi_idle = true;

    assert(usb_mass_request());
    pending_mmce = true;
    usb_mass_task();
    assert(pending_mmce);
    assert_running();
    assert(denials == 2);
    pending_mmce = false;

    request_and_stop();
    dirty = true;
    usb_mass_task();
    assert(dirty);
    assert_running();
    assert(denials == 3);
    dirty = false;

    request_and_stop();
    cache_ok = false;
    usb_mass_task();
    assert_running();
    assert(denials == 4);
    cache_ok = true;

    close_ok = false;
    fail_close_or_unmount();
    close_ok = true;
    unmount_ok = false;
    fail_close_or_unmount();
    unmount_ok = true;

    request_and_stop();
    usb_mass_task();
    assert(usb_raw && !mounted && !card_open && !worker_running);

    attached = false;
    usb_mass_task();
    assert(usb_raw && !worker_running && !mounted && !usb_mass_retry_mount());

    attached = true;
    ejected = true;
    remount_ok = false;
    usb_mass_task();
    assert(!usb_raw && !mounted && !card_open && !worker_running && mount_errors == 1);
    assert(settings_loads == 0);

    assert(!usb_mass_request() && usb_mass_retry_mount());
    remount_ok = true;
    usb_mass_task();
    assert_running();

    request_and_stop();
    usb_mass_task();
    ejected = true;
    usb_mass_task();
    assert_running();

    assert(settings_loads == 2 && card_opens == 2);
    puts("USB storage handoff tests passed");
}
