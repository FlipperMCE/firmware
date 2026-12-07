#include "device_mode.h"
#include "gc.h"
#include "usb_mass.h"
#include "usb_session.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

/* Memory card (Core 1), filesystem, card image and USB profile as the
 * handoff sees them. */
static bool worker_running = true, mounted = true, card_open = true, usb_raw, attached = true, ejected;
static bool console_busy, release_fails, remount_ok = true, begin_ok = true;
static unsigned release_busy, card_opens, settings_loads, denials, mount_errors;

bool gc_mmceman_storage_idle(void) { return !console_busy; }
bool gecko_mode_enter(device_mode_t target) { (void)target; return true; }
bool gecko_mode_leave(void) { return false; }

gc_handoff_t gc_release(void) {
    assert(worker_running && mounted && card_open && !usb_raw);
    if (release_busy) {
        --release_busy;
        return GC_HANDOFF_BUSY;
    }
    if (release_fails)
        return GC_HANDOFF_FAILED;
    worker_running = card_open = mounted = false;
    return GC_HANDOFF_DONE;
}

bool gc_reclaim(void) {
    assert(!worker_running && !mounted && !card_open && !attached && !usb_raw);
    mounted = remount_ok;
    settings_loads += remount_ok;
    return remount_ok;
}

void gc_resume(void) {
    assert(!worker_running && mounted && !card_open && !usb_raw);
    worker_running = card_open = true;
    ++card_opens;
}

uint32_t sd_sector_count(void) { return mounted ? 16 : 0; }
void serial_input_reset(void) {}
void usb_session_set_profile(usb_profile_t profile) {
    assert((profile == USB_PROFILE_STORAGE) == usb_raw);
    attached = true;
}
void usb_session_disconnect(void) { assert(!usb_raw); attached = false; }

bool usb_storage_begin(uint32_t sectors) {
    assert(sectors == 16 && !worker_running && !mounted && !card_open && !usb_raw);
    usb_raw = begin_ok;
    return begin_ok;
}
bool usb_storage_ejected(void) { return ejected; }
void usb_storage_end(void) { assert(usb_raw && ejected); usb_raw = ejected = false; }

void gui_usb_storage_activate(void) { assert(usb_raw && !worker_running); }
void gui_usb_storage_denied(void) { ++denials; }
void gui_usb_storage_error(void) { assert(!mounted && !worker_running); ++mount_errors; }
void gui_usb_storage_leave(void) { assert(mounted && !worker_running); }

static void assert_memory_card(void) {
    assert(device_mode_get() == DEVICE_MODE_MC && worker_running && mounted && card_open && !usb_raw);
}

static void enter_storage(void) {
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    assert(device_mode_get() == DEVICE_MODE_USB_STORAGE && worker_running);
    usb_mass_task();
    assert(usb_raw && !worker_running && !mounted && !card_open);
}

int main(void) {
    /* Nothing starts while the console uses the card */
    console_busy = true;
    assert(!device_mode_request(DEVICE_MODE_USB_STORAGE));
    assert_memory_card();
    console_busy = false;

    /* The memory card stops after a few attempts */
    release_busy = 2;
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    usb_mass_task();
    usb_mass_task();
    assert(worker_running && device_mode_get() == DEVICE_MODE_USB_STORAGE);
    usb_mass_task();
    assert(usb_raw && !worker_running);

    /* One mode at a time; the drive has to be ejected first */
    assert(!device_mode_request(DEVICE_MODE_SDGECKO));
    assert(!device_mode_request(DEVICE_MODE_MC));
    ejected = true;
    usb_mass_task();
    assert_memory_card();
    assert(card_opens == 1 && settings_loads == 1);

    /* The memory card does not stop: memory card mode goes on */
    release_fails = true;
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    usb_mass_task();
    assert_memory_card();
    assert(denials == 1);
    release_fails = false;

    /* The remount after the eject fails until it is retried */
    enter_storage();
    attached = false;
    usb_mass_task();
    assert(usb_raw && !usb_mass_retry_mount());
    attached = true;
    ejected = true;
    remount_ok = false;
    usb_mass_task();
    assert(!usb_raw && !mounted && !worker_running && mount_errors == 1);
    assert(device_mode_get() == DEVICE_MODE_USB_STORAGE);
    remount_ok = true;
    assert(device_mode_request(DEVICE_MODE_MC));
    usb_mass_task();
    assert_memory_card();

    /* The export does not start: the card comes back */
    begin_ok = false;
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    usb_mass_task();
    assert_memory_card();
    begin_ok = true;

    assert(card_opens == 3 && settings_loads == 3);
    puts("USB storage handoff tests passed");
}
