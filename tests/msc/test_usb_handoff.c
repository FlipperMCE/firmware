/* device_mode's lifecycle with USB storage: requests, deferred switches, the
 * removal time, refusals and the remount after the eject. The other modes are
 * mocks; the loop is left with longjmp once the script has run. */
#include "device_mode.h"
#include "gc.h"
#include "gecko_mode.h"
#include "usb_mass.h"
#include "usb_session.h"

#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>

static uint64_t now;
uint64_t time_us_64(void) { return now += 1000; }

/* Memory card (Core 1), filesystem and USB profile */
static bool card_running, mounted = true, usb_raw, ejected;
static bool console_busy, stop_fails, begin_ok = true, to_exclusive, from_exclusive;
static unsigned remount_failures, card_inits, card_deinits, settings_loads, refusals, errors, starts;
static uint64_t card_stopped_at;
static usb_profile_t profile = USB_PROFILE_SERIAL;

static bool card_init(void) {
    assert(mounted && !usb_raw && profile == USB_PROFILE_SERIAL);
    if (!card_running) {
        device_mode_wait_removed();
        assert(!card_stopped_at || now - card_stopped_at >= 1000000);
        card_running = true;
        ++card_inits;
    }
    return true;
}
static bool card_task(void) {
    if (to_exclusive) {
        to_exclusive = false;
        device_mode_next(DEVICE_MODE_MMCE_EXCLUSIVE);
        return false;
    }
    if (device_mode_requested() == DEVICE_MODE_MC)
        return true;
    if (stop_fails) {
        device_mode_cancel();
        return true;
    }
    return console_busy; /* stops at a command boundary */
}
static void card_deinit(void) {
    if (device_mode_requested() == DEVICE_MODE_MMCE_EXCLUSIVE)
        return;
    card_running = false;
    card_stopped_at = now;
    ++card_deinits;
}
const run_mode_t gc_card_mode = {"Memory Card", true, card_init, card_task, card_deinit};

static bool exclusive_init(void) { assert(card_running); mounted = false; return true; }
static bool exclusive_task(void) {
    if (!from_exclusive)
        return true;
    from_exclusive = false;
    mounted = true;
    device_mode_next(DEVICE_MODE_MC);
    return false;
}
static void exclusive_deinit(void) {}
const run_mode_t gc_exclusive_mode = {"MMCE Exclusive", true, exclusive_init, exclusive_task, exclusive_deinit};

static bool gecko_init(void) {
    assert(!card_running);
    device_mode_wait_removed();
    assert(now - card_stopped_at >= 1000000);
    return true;
}
static bool gecko_task(void) { return device_mode_requested() == device_mode_get(); }
static void gecko_deinit(void) { card_stopped_at = now; }
const run_mode_t sdgecko_mode = {"SDGecko", false, gecko_init, gecko_task, gecko_deinit};
const run_mode_t usbgecko_mode = {"USB Gecko", false, gecko_init, gecko_task, gecko_deinit};

uint32_t sd_sector_count(void) { return mounted ? 16 : 0; }
bool sd_unmount_checked(void) { assert(mounted && !card_running); mounted = false; return true; }
bool sd_sync_device(void) { return true; }
bool sd_remount(void) {
    assert(!mounted && !usb_raw);
    if (remount_failures) {
        --remount_failures;
        return false;
    }
    return mounted = true;
}
void settings_load_sd(void) { assert(mounted); ++settings_loads; }
void serial_input_reset(void) {}
void usb_session_set_profile(usb_profile_t p) {
    assert((p == USB_PROFILE_STORAGE) == usb_raw);
    profile = p;
}
void usb_session_disconnect(void) { assert(!usb_raw); }

bool usb_storage_begin(uint32_t sectors) {
    assert(sectors == 16 && !card_running && !mounted && !usb_raw);
    usb_raw = begin_ok;
    return begin_ok;
}
bool usb_storage_ejected(void) { return ejected; }
void usb_storage_end(void) { assert(usb_raw && ejected); usb_raw = ejected = false; }

void gui_mode_switching(device_mode_t target) { (void)target; }
void gui_mode_started(device_mode_t mode) { (void)mode; ++starts; }
void gui_mode_error(const char *text) { (void)text; assert(!mounted); ++errors; }
void gui_mode_refused(device_mode_t target) { assert(target == DEVICE_MODE_USB_STORAGE); ++refusals; }

static bool settled(device_mode_t mode) {
    return !device_mode_switching() && device_mode_get() == mode;
}
static void assert_memory_card(void) {
    assert(settled(DEVICE_MODE_MC) && card_running && mounted && !usb_raw && profile == USB_PROFILE_SERIAL);
}

static unsigned mark;

/* Each step waits for its condition (the loop and the switches call
 * service() in between), then acts */
static bool s_busy_console(void) {
    assert_memory_card();
    console_busy = true;
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    assert(!device_mode_request(DEVICE_MODE_SDGECKO)); /* one switch at a time */
    mark = 0;
    return true;
}
static bool s_console_done(void) {
    /* The card keeps running while the console uses it */
    assert(device_mode_get() == DEVICE_MODE_MC && card_running);
    if (++mark < 5)
        return false;
    console_busy = false;
    return true;
}
static bool s_storage(void) {
    if (!settled(DEVICE_MODE_USB_STORAGE))
        return false;
    assert(usb_raw && !mounted && !card_running && profile == USB_PROFILE_STORAGE);
    /* The drive has to be ejected first */
    assert(!device_mode_request(DEVICE_MODE_SDGECKO));
    assert(!device_mode_request(DEVICE_MODE_MC));
    remount_failures = 3;
    ejected = true;
    return true;
}
static bool s_back(void) {
    if (!settled(DEVICE_MODE_MC))
        return false;
    assert_memory_card();
    assert(card_inits == 2 && settings_loads == 1 && errors == 0);
    /* The card cannot stop: the request is withdrawn */
    stop_fails = true;
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    return true;
}
static bool s_refused(void) {
    if (device_mode_switching())
        return false;
    assert_memory_card();
    assert(refusals == 1 && card_inits == 2);
    stop_fails = false;
    /* The remount keeps failing for a while: shown, then retried */
    remount_failures = 20; /* about 2 s */
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    return true;
}
static bool s_eject_again(void) {
    if (!settled(DEVICE_MODE_USB_STORAGE))
        return false;
    ejected = true;
    return true;
}
static bool s_remounted(void) {
    if (!settled(DEVICE_MODE_MC))
        return false;
    assert_memory_card();
    assert(errors == 1 && settings_loads == 2 && card_inits == 3);
    /* The export does not start: the card comes back */
    begin_ok = false;
    mark = starts;
    assert(device_mode_request(DEVICE_MODE_USB_STORAGE));
    return true;
}
static bool s_not_started(void) {
    if (device_mode_switching() || starts == mark)
        return false;
    assert_memory_card();
    assert(card_inits == 4 && settings_loads == 3);
    begin_ok = true;
    assert(device_mode_request(DEVICE_MODE_SDGECKO));
    return true;
}
static bool s_gecko(void) {
    if (!settled(DEVICE_MODE_SDGECKO))
        return false;
    /* USB storage from the memory card only; exclusive access from the console only */
    assert(!device_mode_request(DEVICE_MODE_USB_STORAGE));
    assert(!device_mode_request(DEVICE_MODE_MMCE_EXCLUSIVE));
    assert(device_mode_request(DEVICE_MODE_MC));
    return true;
}
static bool s_card_again(void) {
    if (!settled(DEVICE_MODE_MC))
        return false;
    assert_memory_card();
    assert(card_inits == 5);
    to_exclusive = true;
    return true;
}
static bool s_exclusive(void) {
    if (!settled(DEVICE_MODE_MMCE_EXCLUSIVE))
        return false;
    /* The card kept running; only the console leaves exclusive access */
    assert(card_running && card_deinits == 4 && !mounted);
    assert(!device_mode_request(DEVICE_MODE_MC));
    assert(!device_mode_request(DEVICE_MODE_SDGECKO));
    mark = (unsigned)(now / 1000);
    from_exclusive = true;
    return true;
}
static bool s_done(void) {
    if (!settled(DEVICE_MODE_MC))
        return false;
    assert_memory_card();
    assert(card_inits == 5 && card_deinits == 4);
    assert(now / 1000 - mark < 100); /* no removal wait */
    return true;
}

static bool (*const steps[])(void) = {
    s_busy_console, s_console_done, s_storage, s_back, s_refused, s_eject_again,
    s_remounted, s_not_started, s_gecko, s_card_again, s_exclusive, s_done,
};
static unsigned step;
static jmp_buf out;

static void service(void) {
    assert(now < 60000000ull); /* the script does not get stuck */
    if (steps[step]() && ++step == sizeof steps / sizeof *steps)
        longjmp(out, 1);
}

int main(void) {
    if (!setjmp(out))
        device_mode_run(DEVICE_MODE_USB_STORAGE, service); /* starts as memory card */
    assert(step == sizeof steps / sizeof *steps);
    puts("USB storage handoff tests passed");
}
