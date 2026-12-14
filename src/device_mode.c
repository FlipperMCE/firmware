#include "device_mode.h"

#include <stdint.h>
#include <stdio.h>

#include "pico/time.h"

#include "gc.h"
#include "gecko_mode.h"
#include "gui.h"
#include "sd.h"
#include "settings.h"
#include "usb_mass.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif

/* How long the device reads as removed on a switch: the GameCube only
 * re-initialises a device after it has seen it disappear. */
#define REMOVAL_US 1000000u
/* A remount that keeps failing for this long is shown */
#define REMOUNT_ERROR_US 1000000u

static const run_mode_t *const modes[DEVICE_MODE_COUNT] = {
    [DEVICE_MODE_MC] = &gc_card_mode,
    [DEVICE_MODE_MMCE_EXCLUSIVE] = &gc_exclusive_mode,
    [DEVICE_MODE_SDGECKO] = &sdgecko_mode,
    [DEVICE_MODE_USBGECKO] = &usbgecko_mode,
#if USBGECKO_FTDI
    [DEVICE_MODE_USBGECKO_FTDI] = &usbgecko_ftdi_mode,
#endif
    [DEVICE_MODE_USB_STORAGE] = &usb_storage_mode,
};

static device_mode_t current, requested;
static bool in_switch; /* deinit/init running */
static void (*service)(void);
static uint64_t removed_since; /* 0: the device has not been removed */

device_mode_t device_mode_get(void) {
    return current;
}

device_mode_t device_mode_requested(void) {
    return requested;
}

bool device_mode_switching(void) {
    return in_switch || requested != current;
}

static bool available(device_mode_t mode) {
    if (mode >= DEVICE_MODE_COUNT || !modes[mode])
        return false;
#if USBGECKO_FTDI
    if (mode == DEVICE_MODE_USBGECKO_FTDI)
        return usb_ftdi_available();
#endif
    return true;
}

bool device_mode_request(device_mode_t mode) {
    if (device_mode_switching() || mode == current || !available(mode))
        return false;
    /* Exclusive access starts and ends on the console's request only, USB
     * storage ends when the computer ejects it */
    if (mode == DEVICE_MODE_MMCE_EXCLUSIVE || current == DEVICE_MODE_MMCE_EXCLUSIVE
        || current == DEVICE_MODE_USB_STORAGE)
        return false;
    /* USB storage takes the microSD from the memory card only */
    if (mode == DEVICE_MODE_USB_STORAGE && current != DEVICE_MODE_MC)
        return false;
    requested = mode;
    gui_mode_switching(mode);
    return true;
}

void device_mode_next(device_mode_t mode) {
    requested = mode;
}

void device_mode_cancel(void) {
    const device_mode_t target = requested;
    requested = current;
    gui_mode_refused(target);
}

void device_mode_sleep_ms(unsigned ms) {
    const uint64_t until = time_us_64() + ms * 1000ull;
    while (time_us_64() < until)
        service();
}

void device_mode_remount_sd(void) {
    const uint64_t start = time_us_64();
    bool shown = false;
    while (!sd_sync_device() || !sd_remount()) {
        /* Retried until the card answers again; the GUI shows why */
        if (!shown && time_us_64() - start >= REMOUNT_ERROR_US) {
            puts("ERR SD remount failed, retrying");
            gui_mode_error("SD remount failed");
            shown = true;
        }
        device_mode_sleep_ms(100);
    }
    settings_load_sd();
}

void device_mode_wait_removed(void) {
    if (!removed_since)
        return; /* nothing was removed: memory card mode at power-on */
    while (time_us_64() - removed_since < REMOVAL_US)
        service();
    removed_since = 0;
}

static void switch_mode(void) {
    const run_mode_t *from = modes[current];
    device_mode_t target = requested;

    in_switch = true;
    printf("%s: leaving for %s\n", from->name, modes[target]->name);
    gui_mode_switching(target); /* also when the mode ended itself */
    from->deinit();
    if (!(from->keeps_card && modes[target]->keeps_card))
        removed_since = time_us_64();

    current = target;
    if (!modes[target]->init()) {
        printf("%s: unusable, back to %s\n", modes[target]->name, modes[DEVICE_MODE_MC]->name);
        target = DEVICE_MODE_MC;
        current = requested = target;
        removed_since = time_us_64();
        modes[target]->init();
    }
    requested = current;
    in_switch = false;
    gui_mode_started(current);
}

void device_mode_run(device_mode_t start, void (*service_fn)(void)) {
    service = service_fn;
    if (!available(start) || start == DEVICE_MODE_MMCE_EXCLUSIVE || start == DEVICE_MODE_USB_STORAGE)
        start = DEVICE_MODE_MC;

    current = requested = start;
    in_switch = true;
    if (start != DEVICE_MODE_MC) {
        gui_mode_switching(start);
        removed_since = time_us_64(); /* nothing has driven the card slot since power-on */
    }
    if (!modes[start]->init()) {
        current = requested = DEVICE_MODE_MC;
        modes[DEVICE_MODE_MC]->init();
    }
    in_switch = false;
    gui_mode_started(current);

    for (;;) {
        service();
        if (!modes[current]->task() && requested != current)
            switch_mode();
    }
}
