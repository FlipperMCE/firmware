#include <hardware/gpio.h>
#include <stdio.h>
#include "pico/stdio.h"
#if !FLIPPERMCE_USB_MSC
#include "pico/stdio_usb.h"
#endif
#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "hardware/clocks.h"
#include "hardware/structs/bus_ctrl.h"

#include "input.h"
#include "serial_input.h"
#include "config.h"
#include "debug.h"
#include "pico/time.h"
#include "sd.h"
#include "settings.h"
#include "version/version.h"
#include "psram/psram.h"

#include "gc.h"
#include "sdgecko/sdgecko.h"

#include "game_db/game_db.h"
#if FLIPPERMCE_USB_MSC
#include "usb_mass.h"
#include "usb_session.h"
#endif

/* reboot to bootloader if either button is held on startup
   to make the device easier to flash when assembled inside case */
static void check_bootloader_reset(void) {
    /* make sure at least DEBOUNCE interval passes or we won't get inputs */
    for (int i = 0; i < 2 * DEBOUNCE_MS; ++i) {
        input_task();
        sleep_ms(1);
    }

    if (input_is_down_raw(0) || input_is_down_raw(1))
        reset_usb_boot(0, 0);
}

static void debug_task(void) {

    for (int i = 0; i < 10; ++i) {
        char ch = debug_get();
        if (ch) {
            #if DEBUG_USB_UART
                putchar(ch);
            #else
                if (ch == '\n')
                    uart_putc_raw(UART_PERIPH, '\r');
                uart_putc_raw(UART_PERIPH, ch);
            #endif
        } else {
            break;
        }
    }
}



int main() {
    input_init();
    check_bootloader_reset();

    printf("prepare...\n");

    uint32_t mhz = 240;

    set_sys_clock_khz(mhz * 1000U, true);
    clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, mhz * 1000000, mhz * 1000000);

#if FLIPPERMCE_USB_MSC
    usb_session_init();
    usb_session_task();
#else
    stdio_usb_init();
#endif

    /* set up core1 as high priority bus access */
    bus_ctrl_hw->priority |= BUSCTRL_BUS_PRIORITY_PROC1_BITS;
    while (!bus_ctrl_hw->priority_ack) {}

    printf("\n\n\nStarted! Clock %d; bus priority 0x%X\n", (int)clock_get_hz(clk_sys), (unsigned)bus_ctrl_hw->priority);
    printf("FlipperMCE Version %s\n", flippermce_version);
    printf("FlipperMCE HW Variant: %s\n", flippermce_variant);

    settings_init();
#if FLIPPERMCE_USB_MSC
    usb_session_task();
#endif

    const sdgecko_mode_t sdgecko_mode = sdgecko_mode_requested();
    if (sdgecko_mode != SDGECKO_MODE_OFF) {
        sdgecko_init(sdgecko_mode == SDGECKO_MODE_READ_WRITE);
        while (1) {
            debug_task();
            serial_input_task();
            sdgecko_task();
            if (sdgecko_exit_requested()) {
                DPRINTF("SDGecko Mode: exit command, back to memory card mode\n");
                sdgecko_reboot_into_mode(SDGECKO_MODE_OFF);
            }
        }
    }

    psram_init();
#if !FLIPPER
    game_db_init();
#endif

    gc_init();
    while (1) {
        debug_task();
#if FLIPPERMCE_USB_MSC
        usb_session_task();
        usb_mass_task();
        if (!usb_mass_busy())
#endif
            gc_task();
        serial_input_task();
    }
}
