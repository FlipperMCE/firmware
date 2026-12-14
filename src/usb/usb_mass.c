#include "usb_mass.h"

#include <stdio.h>

#include "sd.h"
#include "serial_input.h"
#include "usb_session.h"
#include "usb_storage.h"

/* The microSD as a USB drive until the computer ejects it */

static bool init(void) {
    const uint32_t sectors = sd_sector_count(); /* while mounted */
    if (!sectors || !sd_unmount_checked()) {
        puts("ERR SD card busy, no USB storage");
        return false;
    }
    if (!usb_storage_begin(sectors)) {
        device_mode_remount_sd();
        return false;
    }
    serial_input_reset();
    usb_session_set_profile(USB_PROFILE_STORAGE);
    return true;
}

static bool task(void) {
    if (!usb_storage_ejected())
        return true;
    device_mode_next(DEVICE_MODE_MC);
    return false;
}

static void deinit(void) {
    usb_storage_end();
    usb_session_disconnect();
    serial_input_reset();
    device_mode_remount_sd();
    usb_session_set_profile(USB_PROFILE_SERIAL);
}

const run_mode_t usb_storage_mode = {"USB Storage", false, init, task, deinit};
