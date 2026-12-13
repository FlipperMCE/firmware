#include "gecko_mode.h"

#include <stdio.h>

#include "gc.h"
#include "gui.h"
#include "sd.h"
#include "sdgecko/sdgecko.h"
#include "serial_input.h"
#include "settings.h"
#include "usb_gecko.h"
#include "usb_session.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif
#include "usbgecko/usbgecko.h"

#include "pico/time.h"

/* How long the device reads as removed on a switch: the GameCube only
 * re-initialises a device after it has seen it disappear. */
#define REMOVAL_US        1000000u

/* What differs between the gecko modes */
typedef struct {
    const char *name;
    bool (*start)(void);          /* false: unusable, back to memory card */
    void (*stop)(void);           /* device reads as removed afterwards */
    void (*task)(void);
    bool (*exit_requested)(void); /* exit command from the GameCube */
    void (*report_removed)(void);
} backend_t;

static void usb_start_profile(usb_profile_t profile) {
    usb_gecko_reset();
    usbgecko_start();
    serial_input_reset();
    usb_session_set_profile(profile);
}

static bool usb_start(void) {
    usb_start_profile(USB_PROFILE_GECKO);
    return true;
}

static void usb_stop(void) {
    usbgecko_stop();
    serial_input_reset();
    usb_session_set_profile(USB_PROFILE_SERIAL);
}

static const backend_t sd_backend = {
    "SDGecko Mode", sdgecko_start, sdgecko_stop, sdgecko_task,
    sdgecko_exit_requested, sdgecko_report_removed,
};
static const backend_t usb_backend = {
    "USB Gecko Mode", usb_start, usb_stop, usb_gecko_task,
    usbgecko_exit_requested, usbgecko_report_removed,
};

static enum {
    MC_RUNNING,
    ENTER_STOP_MC,     /* memory card stops at a command boundary */
    ENTER_WAIT,        /* device reported removed, filesystem unmounted */
    GECKO_RUNNING,
    LEAVE_REMOUNT,     /* gecko mode stopped, device removed; filesystem back */
    LEAVE_WAIT,
} state;

#if USBGECKO_FTDI
static bool ftdi_start(void) {
    usb_start_profile(USB_PROFILE_GECKO_FTDI);
    return true;
}

static const backend_t ftdi_backend = {
    "USB Gecko Mode (FTDI)", ftdi_start, usb_stop, usb_gecko_task,
    usbgecko_exit_requested, usbgecko_report_removed,
};
#endif

/* The FTDI variant needs the user's descriptor file (usb_ftdi.h) */
static bool available(device_mode_t mode) {
#if USBGECKO_FTDI
    if (mode == DEVICE_MODE_USBGECKO_FTDI)
        return usb_ftdi_available();
#endif
    return device_mode_is_gecko(mode) && mode != DEVICE_MODE_USBGECKO_FTDI;
}

static const backend_t *backend;
static device_mode_t target;
static uint64_t since;          /* start of the current state */
static bool leave_requested;
static device_mode_t leave_to;  /* memory card, or the other gecko mode */

static const backend_t *backend_for(device_mode_t mode) {
#if USBGECKO_FTDI
    if (mode == DEVICE_MODE_USBGECKO_FTDI)
        return &ftdi_backend;
#endif
    return mode == DEVICE_MODE_USBGECKO ? &usb_backend : &sd_backend;
}

/* The device reads as removed from now on: the stopped mode left its
 * presence line low. */
static void start_removal(void) {
    since = time_us_64();
}

/* Filesystem is back: run the memory card again */
static void start_memory_card(void) {
    settings_set_start_mode(DEVICE_MODE_MC);
    gc_start(); /* opens the card (GUI shows the loading screen), starts Core 1 */
    state = MC_RUNNING;
    device_mode_set(DEVICE_MODE_MC);
}

static void start_gecko(void) {
    settings_set_start_mode(target); /* flash write while Core 1 is off */
    if (!backend->start()) {
        printf("ERR SD card unusable for %s\n", backend->name);
        gui_mode_error("SD card unusable");
        backend->report_removed();
        start_removal();
        state = gc_reclaim() ? LEAVE_WAIT : LEAVE_REMOUNT;
        return;
    }
    printf("%s: running\n", backend->name);
    leave_requested = false;
    state = GECKO_RUNNING;
    gui_mode_activate();
}

void gecko_mode_boot(void) {
    target = settings_get_start_mode();
    if (target == DEVICE_MODE_USBGECKO_FTDI && !available(target))
        target = DEVICE_MODE_USBGECKO; /* descriptor file gone, or built without */
    if (!device_mode_is_gecko(target)) {
        gc_start();
        return;
    }
    backend = backend_for(target);
    device_mode_set(target);
    gui_mode_switching(target);
    backend->report_removed(); /* nothing has driven it since power-on */
    start_removal();
    if (!sd_unmount_checked()) {
        printf("ERR SD card busy, starting as memory card\n");
        start_memory_card();
        return;
    }
    state = ENTER_WAIT;
}

bool gecko_mode_enter(device_mode_t mode) {
    if (!available(mode))
        return false;
    if (state == GECKO_RUNNING) {
        /* From the other gecko mode: stop it, then start this one */
        leave_to = mode;
        leave_requested = true;
        return true;
    }
    if (state != MC_RUNNING)
        return false;
    target = mode;
    backend = backend_for(mode);
    gui_mode_switching(mode);
    state = ENTER_STOP_MC;
    return true;
}

bool gecko_mode_leave(void) {
    if (state != GECKO_RUNNING)
        return false;
    leave_to = DEVICE_MODE_MC;
    leave_requested = true;
    return true;
}

bool gecko_mode_running(void) {
    return state == GECKO_RUNNING;
}

static void stop_memory_card(void) {
    switch (gc_release()) {
        case GC_HANDOFF_BUSY:
            return;
        case GC_HANDOFF_FAILED:
            puts("ERR memory card busy or not saved, staying in memory card mode");
            gui_mode_refused();
            state = MC_RUNNING;
            device_mode_set(DEVICE_MODE_MC);
            return;
        case GC_HANDOFF_DONE:
            gc_stop(); /* Core 1 and PIO0 for the gecko mode */
            start_removal();
            state = ENTER_WAIT;
            return;
    }
}

void gecko_mode_task(void) {
    switch (state) {
        case MC_RUNNING:
            break;
        case ENTER_STOP_MC:
            stop_memory_card();
            break;
        case ENTER_WAIT:
            if (time_us_64() - since >= REMOVAL_US)
                start_gecko();
            break;
        case GECKO_RUNNING:
            backend->task();
            if (leave_requested || backend->exit_requested()) {
                const bool other_gecko = leave_requested && leave_to != DEVICE_MODE_MC;
                printf(leave_requested ? "%s: leaving\n" : "%s: exit command from the GameCube\n",
                       backend->name);
                gui_mode_switching(other_gecko ? leave_to : DEVICE_MODE_MC);
                backend->stop(); /* device reads as removed from here */
                start_removal();
                if (other_gecko) {
                    /* Filesystem stays unmounted; the other mode starts after the removal */
                    target = leave_to;
                    backend = backend_for(target);
                    state = ENTER_WAIT;
                } else {
                    state = LEAVE_REMOUNT;
                }
            }
            break;
        case LEAVE_REMOUNT:
            /* Retried until the card answers again; the GUI shows why */
            if (gc_reclaim()) {
                state = LEAVE_WAIT;
            } else if (time_us_64() - since >= REMOVAL_US) {
                /* On the loading screen, also after a failed start */
                gui_mode_switching(DEVICE_MODE_MC);
                gui_mode_error("SD remount failed");
                since = time_us_64();
            }
            break;
        case LEAVE_WAIT:
            if (time_us_64() - since >= REMOVAL_US)
                start_memory_card();
            break;
    }
}
