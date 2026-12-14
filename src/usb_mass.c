#include "usb_mass.h"

#include <stdio.h>

#include "main.h"
#include "sd.h"
#include "serial_input.h"
#include "usb_session.h"
#include "usb_storage.h"

/* The microSD as a USB drive until the computer ejects it */

static bool running;

void usb_mass_init(void) {
    const uint32_t sectors = sd_sector_count(); /* while mounted */
    if (!sectors || !sd_unmount_checked()) {
        puts("ERR SD card busy, no USB storage");
        settings_set_mode(DEVICE_MODE_MC);
        return;
    }
    if (!usb_storage_begin(sectors)) {
        main_remount_sd();
        settings_set_mode(DEVICE_MODE_MC);
        return;
    }
    serial_input_reset();
    usb_session_set_profile(USB_PROFILE_STORAGE);
    running = true;
}

bool usb_mass_task(void) {
    if (!running)
        return false;
    if (!usb_storage_ejected())
        return true;
    settings_set_mode(DEVICE_MODE_MC);
    return false;
}

void usb_mass_deinit(void) {
    if (!running)
        return;
    running = false;
    usb_storage_end();
    usb_session_disconnect();
    serial_input_reset();
    main_remount_sd();
    usb_session_set_profile(USB_PROFILE_SERIAL);
}
