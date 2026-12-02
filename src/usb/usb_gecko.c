#include "usb_gecko.h"

#include "usb_session.h"
#include "usbgecko/usbgecko.h"
#include "tusb.h"

/* The second serial port of the USB Gecko profile */
#define GECKO_ITF 1

void usb_gecko_task(void) {
    if (usb_session_profile() != USB_PROFILE_GECKO)
        return;

    uint8_t buf[64];
    /* GameCube -> USB. Without a terminal on the port the bytes are dropped,
     * so the GameCube never stalls on output nobody reads. */
    const bool connected = tud_cdc_n_connected(GECKO_ITF);
    while (!connected || tud_cdc_n_write_available(GECKO_ITF) >= sizeof(buf)) {
        const size_t n = usbgecko_read(buf, sizeof(buf));
        if (!n)
            break;
        if (connected)
            tud_cdc_n_write(GECKO_ITF, buf, (uint32_t)n);
    }
    if (connected)
        tud_cdc_n_write_flush(GECKO_ITF);

    /* USB -> GameCube, as far as the ring has room */
    size_t room;
    while ((room = usbgecko_write_room()) != 0 && tud_cdc_n_available(GECKO_ITF)) {
        const uint32_t n = tud_cdc_n_read(GECKO_ITF, buf, room < sizeof(buf) ? (uint32_t)room : sizeof(buf));
        usbgecko_write(buf, n);
    }
}

bool usb_gecko_connected(void) {
    return usb_session_profile() == USB_PROFILE_GECKO && tud_cdc_n_connected(GECKO_ITF);
}
