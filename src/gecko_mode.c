#include "gecko_mode.h"

#include <stdio.h>

#include "gui.h"
#include "main.h"
#include "sd.h"
#include "sdgecko.h"
#include "serial_input.h"
#include "settings.h"
#include "usb_gecko.h"
#include "usb_session.h"
#include "usbgecko.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif

/* What differs between the gecko modes */
typedef struct {
    const char *name;
    device_mode_t mode;
    bool raw_sd;                  /* takes the microSD from the filesystem */
    bool (*start)(void);          /* false: unusable, back to memory card */
    void (*stop)(void);           /* device reads as removed afterwards */
    void (*task)(void);
    bool (*exit_requested)(void); /* exit command from the GameCube */
    void (*report_removed)(void);
} backend_t;

static const backend_t *backend;
static bool running; /* the backend started */

static void usb_start_profile(usb_profile_t profile, const usb_gecko_port_t *port) {
    usb_gecko_start(port);
    usbgecko_start();
    serial_input_reset();
    usb_session_set_profile(profile);
}

static bool usb_start(void) {
    usb_start_profile(USB_PROFILE_GECKO, &usb_gecko_cdc_port);
    return true;
}

#if USBGECKO_FTDI
static bool ftdi_start(void) {
    usb_start_profile(USB_PROFILE_GECKO_FTDI, &usb_ftdi_port);
    return true;
}
#endif

static void usb_stop(void) {
    usb_gecko_stop();
    usbgecko_stop();
    serial_input_reset();
    usb_session_set_profile(USB_PROFILE_SERIAL);
}

static const backend_t sd_backend = {
    "SDGecko Mode", DEVICE_MODE_SDGECKO, true, sdgecko_start, sdgecko_stop, sdgecko_task,
    sdgecko_exit_requested, sdgecko_report_removed,
};
static const backend_t usb_backend = {
    "USB Gecko Mode", DEVICE_MODE_USBGECKO, false, usb_start, usb_stop, usb_gecko_task,
    usbgecko_exit_requested, usbgecko_report_removed,
};
#if USBGECKO_FTDI
static const backend_t ftdi_backend = {
    "USB Gecko Mode (FTDI)", DEVICE_MODE_USBGECKO_FTDI, false, ftdi_start, usb_stop, usb_gecko_task,
    usbgecko_exit_requested, usbgecko_report_removed,
};
#endif

/* The GameCube sees the device removed, then this mode's device */
static void start(const backend_t *b) {
    backend = b;
    settings_save_mode(); /* flash write while Core 1 is off */
    b->report_removed();
    if (b->raw_sd && !sd_unmount_checked()) {
        printf("ERR SD card busy, no %s\n", b->name);
        gui_mode_error("SD card busy");
        settings_set_mode(DEVICE_MODE_MC);
        return;
    }
    main_sleep_ms(MODE_REMOVAL_MS);
    if (!b->start()) {
        printf("ERR SD card unusable for %s\n", b->name);
        gui_mode_error("SD card unusable");
        b->report_removed();
        if (b->raw_sd)
            main_remount_sd();
        settings_set_mode(DEVICE_MODE_MC);
        return;
    }
    running = true;
    printf("%s: running\n", b->name);
}

void sdgecko_mode_init(void) {
    start(&sd_backend);
}

void usbgecko_mode_init(void) {
    start(&usb_backend);
}

#if USBGECKO_FTDI
void usbgecko_ftdi_mode_init(void) {
    start(&ftdi_backend);
}
#endif

bool gecko_mode_task(void) {
    if (!running)
        return false;
    backend->task();
    if (backend->exit_requested()) {
        printf("%s: exit command from the GameCube\n", backend->name);
        settings_set_mode(DEVICE_MODE_MC);
        return false;
    }
    return settings_get_mode(true) == backend->mode;
}

/* The device reads as removed long enough for the GameCube to see the next
 * mode's device */
void gecko_mode_deinit(void) {
    if (!running)
        return;
    running = false;
    backend->stop();
    if (backend->raw_sd)
        main_remount_sd();
    main_sleep_ms(MODE_REMOVAL_MS);
}
