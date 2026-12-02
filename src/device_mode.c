#include "device_mode.h"

#include "mmceman/gc_mmceman.h"
#include "gecko_mode.h"
#include "usb_mass.h"

static device_mode_t mode = DEVICE_MODE_MC;

device_mode_t device_mode_get(void) {
    return mode;
}

static bool leave(void) {
    switch (mode) {
        case DEVICE_MODE_SDGECKO:
        case DEVICE_MODE_USBGECKO:
            return gecko_mode_leave();
        case DEVICE_MODE_USB_STORAGE:
            return usb_mass_retry_mount();
        default:
            return false;
    }
}

static bool enter(device_mode_t target) {
    switch (target) {
        case DEVICE_MODE_SDGECKO:
        case DEVICE_MODE_USBGECKO:
            return gecko_mode_enter(target);
        case DEVICE_MODE_USB_STORAGE:
            return usb_mass_enter();
        default:
            return false;
    }
}

bool device_mode_request(device_mode_t target) {
    if (target == DEVICE_MODE_MC)
        return leave();

    /* The card and any MMCE operation have to be at rest first */
    if (mode != DEVICE_MODE_MC || !gc_mmceman_storage_idle() || !enter(target))
        return false;
    mode = target;
    return true;
}

void device_mode_set(device_mode_t target) {
    mode = target;
}
