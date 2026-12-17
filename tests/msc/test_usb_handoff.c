/* The main loop (main.c) with USB storage: requests, switches, refusals and
 * the remount after the eject. The other modes are mocks that follow the
 * same rules as gc.c and gecko_mode.c; the loop is left with longjmp once
 * the script has run. */
#include "gc.h"
#include "gecko_mode.h"
#include "gui.h"
#include "main.h"
#include "usb_mass.h"
#include "usb_session.h"

#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "hardware/structs/bus_ctrl.h"

int firmware_main(void);

static uint64_t now;
uint64_t time_us_64(void) { return now += 1000; }

/* Settings: the selected mode */
static device_mode_t selected = DEVICE_MODE_MC;
device_mode_t settings_get_mode(bool current) { return current ? selected : DEVICE_MODE_MC; }
void settings_set_mode(device_mode_t mode) { selected = mode; }
void settings_save_mode(void) {}

/* Memory card (Core 1), filesystem and USB profile */
static bool card_running, mounted = true, usb_raw, ejected;
static bool console_busy, stop_fails, begin_ok = true, to_exclusive, from_exclusive;
static unsigned remount_failures, card_inits, card_deinits, settings_loads, refusals, errors, starts;
static usb_profile_t profile = USB_PROFILE_SERIAL;

void gc_card_init(void) {
    assert(mounted && !usb_raw && profile == USB_PROFILE_SERIAL);
    if (!card_running) {
        card_running = true;
        ++card_inits;
    }
}
bool gc_card_task(void) {
    if (to_exclusive) {
        to_exclusive = false;
        settings_set_mode(DEVICE_MODE_MMCE_EXCLUSIVE);
        return false;
    }
    if (selected == DEVICE_MODE_MC)
        return true;
    if (stop_fails) {
        const device_mode_t target = selected;
        settings_set_mode(DEVICE_MODE_MC);
        gui_mode_refused(target);
        return true;
    }
    return console_busy; /* stops at a command boundary */
}
void gc_card_deinit(void) {
    if (selected == DEVICE_MODE_MMCE_EXCLUSIVE)
        return;
    card_running = false;
    ++card_deinits;
}

void gc_exclusive_init(void) { assert(card_running); mounted = false; }
bool gc_exclusive_task(void) {
    if (!from_exclusive)
        return selected == DEVICE_MODE_MMCE_EXCLUSIVE;
    from_exclusive = false;
    mounted = true;
    settings_set_mode(DEVICE_MODE_MC);
    return false;
}
void gc_exclusive_deinit(void) {}

void sdgecko_mode_init(void) { assert(!card_running); }
void usbgecko_mode_init(void) { assert(!card_running); }
bool gecko_mode_task(void) { return selected == main_mode_running(); }
void gecko_mode_deinit(void) {}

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
void settings_init(void) {}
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

void gui_init(void) {}
void gui_task(void) {}
void gui_mode_switching(device_mode_t target) { (void)target; }
void gui_mode_started(device_mode_t mode) { (void)mode; ++starts; }
void gui_mode_error(const char *text) { (void)text; assert(!mounted); ++errors; }
void gui_mode_refused(device_mode_t target) { assert(target == DEVICE_MODE_USB_STORAGE); ++refusals; }

/* Hardware start-up in main() */
bus_ctrl_hw_t bus_ctrl_hw_mock = {.priority_ack = 1};
const char *flippermce_version = "test", *flippermce_variant = "test";
void input_init(void) {}
void input_task(void) {}
int input_is_down_raw(int idx) { (void)idx; return 0; }
void reset_usb_boot(uint32_t gpio_mask, uint32_t interface_mask) { (void)gpio_mask; (void)interface_mask; }
void sleep_ms(uint32_t ms) { now += ms * 1000ull; }
bool set_sys_clock_khz(uint32_t freq_khz, bool required) { (void)freq_khz; (void)required; return true; }
bool clock_configure(int clk, uint32_t src, uint32_t auxsrc, uint32_t src_freq, uint32_t freq) {
    (void)clk; (void)src; (void)auxsrc; (void)src_freq; (void)freq;
    return true;
}
uint32_t clock_get_hz(int clk) { (void)clk; return 240000000u; }
void usb_session_init(void) {}
void usb_session_task(void) {}
bool psram_init(void) { return true; }
void fatal(const char *format, ...) { (void)format; abort(); }
void game_db_init(void) {}
void gc_init(void) {}
void oled_task(void) {}
char debug_get(void) { return 0; }

static bool settled(device_mode_t mode) {
    return !main_mode_switching() && main_mode_running() == mode;
}
static void assert_memory_card(void) {
    assert(settled(DEVICE_MODE_MC) && card_running && mounted && !usb_raw && profile == USB_PROFILE_SERIAL);
}

static unsigned mark;

/* Each step waits for its condition (the loop and the switches keep the
 * service going), then acts */
static bool s_busy_console(void) {
    if (!settled(DEVICE_MODE_MC))
        return false;
    assert_memory_card();
    console_busy = true;
    assert(main_mode_request(DEVICE_MODE_USB_STORAGE));
    assert(!main_mode_request(DEVICE_MODE_SDGECKO)); /* one switch at a time */
    mark = 0;
    return true;
}
static bool s_console_done(void) {
    /* The card keeps running while the console uses it */
    assert(main_mode_running() == DEVICE_MODE_MC && card_running);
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
    assert(!main_mode_request(DEVICE_MODE_SDGECKO));
    assert(!main_mode_request(DEVICE_MODE_MC));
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
    assert(main_mode_request(DEVICE_MODE_USB_STORAGE));
    return true;
}
static bool s_refused(void) {
    if (main_mode_switching())
        return false;
    assert_memory_card();
    assert(refusals == 1 && card_inits == 2);
    stop_fails = false;
    /* The remount keeps failing for a while: shown, then retried */
    remount_failures = 20; /* about 2 s */
    assert(main_mode_request(DEVICE_MODE_USB_STORAGE));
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
    assert(main_mode_request(DEVICE_MODE_USB_STORAGE));
    return true;
}
static bool s_not_started(void) {
    if (main_mode_switching() || starts == mark)
        return false;
    assert_memory_card();
    assert(card_inits == 4 && settings_loads == 3);
    begin_ok = true;
    assert(main_mode_request(DEVICE_MODE_SDGECKO));
    return true;
}
static bool s_gecko(void) {
    if (!settled(DEVICE_MODE_SDGECKO))
        return false;
    /* USB storage from the memory card only; exclusive access from the console only */
    assert(!main_mode_request(DEVICE_MODE_USB_STORAGE));
    assert(!main_mode_request(DEVICE_MODE_MMCE_EXCLUSIVE));
    assert(main_mode_request(DEVICE_MODE_MC));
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
    assert(!main_mode_request(DEVICE_MODE_MC));
    assert(!main_mode_request(DEVICE_MODE_SDGECKO));
    from_exclusive = true;
    return true;
}
static bool s_done(void) {
    if (!settled(DEVICE_MODE_MC))
        return false;
    assert_memory_card();
    assert(card_inits == 5 && card_deinits == 4);
    return true;
}

static bool (*const steps[])(void) = {
    s_busy_console, s_console_done, s_storage, s_back, s_refused, s_eject_again,
    s_remounted, s_not_started, s_gecko, s_card_again, s_exclusive, s_done,
};
static unsigned step;
static jmp_buf out;

/* Called by the main loop's service() */
void serial_input_task(void) {
    assert(now < 60000000ull); /* the script does not get stuck */
    if (steps[step]() && ++step == sizeof steps / sizeof *steps)
        longjmp(out, 1);
}

int main(void) {
    if (!setjmp(out))
        firmware_main();
    assert(step == sizeof steps / sizeof *steps);
    puts("USB storage handoff tests passed");
}
