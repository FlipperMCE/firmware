#pragma once

#include <stdbool.h>

/*
 * What Core 1, PIO0 and the microSD are used for. Like sd2psXtd, each mode is
 * a run_mode_t (init, task, deinit) and only the current one runs. Menu and
 * serial commands only request a mode; the switch happens in one place, at the
 * end of a main loop pass, once the current mode's task has stopped (it
 * returns false when the console no longer uses it, or when it ends itself).
 */
typedef enum {
    DEVICE_MODE_MC,
    DEVICE_MODE_SDGECKO,
    DEVICE_MODE_USBGECKO,
    DEVICE_MODE_USB_STORAGE,
    DEVICE_MODE_USBGECKO_FTDI, /* USB Gecko Mode as an FTDI device (usb_ftdi.h) */
    DEVICE_MODE_MMCE_EXCLUSIVE, /* the console owns the raw microSD (MMCE); console requests only */
    DEVICE_MODE_COUNT,
} device_mode_t;

typedef struct {
    const char *name;
    /* Memory card emulation keeps running on Core 1 into the next mode */
    bool keeps_card;
    /* False: unusable, the device goes back to memory card mode */
    bool (*init)(void);
    /* Every main loop pass. False: stop now (see device_mode_requested()) */
    bool (*task)(void);
    void (*deinit)(void);
} run_mode_t;

static inline bool device_mode_is_usbgecko(device_mode_t mode) {
    return mode == DEVICE_MODE_USBGECKO || mode == DEVICE_MODE_USBGECKO_FTDI;
}

static inline bool device_mode_is_gecko(device_mode_t mode) {
    return mode == DEVICE_MODE_SDGECKO || device_mode_is_usbgecko(mode);
}

/* Starts the saved mode, then runs the main loop: service() and the current
 * mode's task. Does not return. */
void device_mode_run(device_mode_t start, void (*service)(void));

/* The mode running, or being left while a switch is under way */
device_mode_t device_mode_get(void);
/* A switch is under way (requested or in progress) */
bool device_mode_switching(void);
/* The mode to switch to: device_mode_get() unless a switch was requested */
device_mode_t device_mode_requested(void);

/* Menu and serial commands. False if the mode cannot be requested now (it is
 * the current one, a switch is under way, or the current mode refuses). */
bool device_mode_request(device_mode_t mode);

/* For the modes: */
/* end the current mode with this one next (console request, exit command) */
void device_mode_next(device_mode_t mode);
/* withdraw a requested switch the current mode cannot make */
void device_mode_cancel(void);
/* while switching: keep USB, the GUI and the serial port going */
void device_mode_sleep_ms(unsigned ms);
/* mount the microSD again after raw access (retried, the GUI shows a
 * failure) and reload the settings from it */
void device_mode_remount_sd(void);
/* wait until the device has read as removed for long enough that the
 * GameCube re-detects it, from when the previous mode stopped (no wait at
 * power-on in memory card mode) */
void device_mode_wait_removed(void);
