#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/uart.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"

#include "config.h"
#include "debug.h"
#include "device_mode.h"
#include "game_db/game_db.h"
#include "gc.h"
#include "gui.h"
#include "input.h"
#include "oled.h"
#include "psram/psram.h"
#include "serial_input.h"
#include "settings.h"
#include "usb_session.h"
#include "version/version.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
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
        if (!ch)
            break;
#if DEBUG_USB_UART
        putchar(ch);
#else
        if (ch == '\n')
            uart_putc_raw(UART_PERIPH, '\r');
        uart_putc_raw(UART_PERIPH, ch);
#endif
    }
}

/* Every main loop pass, whatever the mode, also while modes switch */
static void service(void) {
    debug_task();
    usb_session_task();
    gui_task();
    input_task();
    oled_task();
    serial_input_task();
}

int main() {
    input_init();
    check_bootloader_reset();

    printf("prepare...\n");

    uint32_t mhz = 240;

    set_sys_clock_khz(mhz * 1000U, true);
    clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, mhz * 1000000, mhz * 1000000);

    usb_session_init();

    /* set up core1 as high priority bus access */
    bus_ctrl_hw->priority |= BUSCTRL_BUS_PRIORITY_PROC1_BITS;
    while (!bus_ctrl_hw->priority_ack) {}

    printf("\n\n\nStarted! Clock %d; bus priority 0x%X\n", (int)clock_get_hz(clk_sys), (unsigned)bus_ctrl_hw->priority);
    printf("FlipperMCE Version %s\n", flippermce_version);
    printf("FlipperMCE HW Variant: %s\n", flippermce_variant);

    settings_init();
    psram_init();
#if !FLIPPER
    game_db_init();
#endif

    gc_init();
#if USBGECKO_FTDI
    usb_ftdi_load(); /* before the menu: it offers the mode only with the file */
#endif
    gui_init();

    device_mode_run(settings_get_start_mode(), service);
}
