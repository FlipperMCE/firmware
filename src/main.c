#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/uart.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "pico/time.h"

#include "config.h"
#include "debug.h"
#include "game_db.h"
#include "gc.h"
#include "gecko_mode.h"
#include "gui.h"
#include "input.h"
#include "main.h"
#include "oled.h"
#include "psram.h"
#include "sd.h"
#include "serial_input.h"
#include "settings.h"
#include "usb_mass.h"
#include "usb_session.h"
#include "version.h"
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

/* What runs: card emulation, or a mode that replaces it. */
typedef struct {
    device_mode_t mode;
    const char *name;
    void (*init)(void);
    bool (*task)(void);
    void (*deinit)(void);
} run_mode_t;

static const run_mode_t run_mode_card = {DEVICE_MODE_MC, "Memory Card", gc_card_init, gc_card_task, gc_card_deinit};
static const run_mode_t run_mode_exclusive = {DEVICE_MODE_MMCE_EXCLUSIVE, "MMCE Exclusive", gc_exclusive_init,
                                              gc_exclusive_task, gc_exclusive_deinit};
static const run_mode_t run_mode_sdgecko = {DEVICE_MODE_SDGECKO, "SDGecko Mode", sdgecko_mode_init, gecko_mode_task,
                                            gecko_mode_deinit};
static const run_mode_t run_mode_usbgecko = {DEVICE_MODE_USBGECKO, "USB Gecko Mode", usbgecko_mode_init,
                                             gecko_mode_task, gecko_mode_deinit};
#if USBGECKO_FTDI
static const run_mode_t run_mode_ftdi = {DEVICE_MODE_USBGECKO_FTDI, "USB Gecko Mode (FTDI)", usbgecko_ftdi_mode_init,
                                         gecko_mode_task, gecko_mode_deinit};
#endif
static const run_mode_t run_mode_storage = {DEVICE_MODE_USB_STORAGE, "USB Storage", usb_mass_init, usb_mass_task,
                                            usb_mass_deinit};

/* The mode to run for the selection; memory card mode for one that is not
 * available */
static const run_mode_t *select_run_mode(device_mode_t mode) {
    switch (mode) {
        case DEVICE_MODE_MMCE_EXCLUSIVE: return &run_mode_exclusive;
        case DEVICE_MODE_SDGECKO: return &run_mode_sdgecko;
        case DEVICE_MODE_USBGECKO: return &run_mode_usbgecko;
#if USBGECKO_FTDI
        case DEVICE_MODE_USBGECKO_FTDI: return usb_ftdi_available() ? &run_mode_ftdi : &run_mode_card;
#endif
        case DEVICE_MODE_USB_STORAGE: return &run_mode_storage;
        default: return &run_mode_card;
    }
}

static device_mode_t running;
static bool transition; /* init or deinit running */

device_mode_t main_mode_running(void) {
    return running;
}

bool main_mode_switching(void) {
    return transition || settings_get_mode(true) != running;
}

bool main_mode_request(device_mode_t mode) {
    if (main_mode_switching() || mode == running || mode >= DEVICE_MODE_COUNT
        || select_run_mode(mode)->mode != mode)
        return false;
    /* Exclusive access starts and ends on the console's request only, USB
     * storage ends when the computer ejects it */
    if (mode == DEVICE_MODE_MMCE_EXCLUSIVE || running == DEVICE_MODE_MMCE_EXCLUSIVE
        || running == DEVICE_MODE_USB_STORAGE)
        return false;
    /* USB storage takes the microSD from the memory card only */
    if (mode == DEVICE_MODE_USB_STORAGE && running != DEVICE_MODE_MC)
        return false;
    settings_set_mode(mode);
    gui_mode_switching(mode);
    return true;
}

void main_sleep_ms(unsigned ms) {
    const uint64_t until = time_us_64() + ms * 1000ull;
    while (time_us_64() < until)
        service();
}

/* A remount that keeps failing for this long is shown */
#define REMOUNT_ERROR_US 1000000u

void main_remount_sd(void) {
    const uint64_t start = time_us_64();
    bool shown = false;
    while (!sd_sync_device() || !sd_remount()) {
        /* Retried until the card answers again; the GUI shows why */
        if (!shown && time_us_64() - start >= REMOUNT_ERROR_US) {
            puts("ERR SD remount failed, retrying");
            gui_mode_error("SD remount failed");
            shown = true;
        }
        main_sleep_ms(100);
    }
    settings_load_sd();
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
    if (!psram_init())
        fatal("PSRAM failed its test");
#if !FLIPPER
    game_db_init();
#endif

    gc_init();
#if USBGECKO_FTDI
    usb_ftdi_load(); /* before the menu: it offers the mode only with the file */
#endif
    gui_init();

    if (settings_get_mode(true) != DEVICE_MODE_MC)
        gui_mode_switching(settings_get_mode(true));
    while (true) {
        const run_mode_t *mode = select_run_mode(settings_get_mode(true));
        settings_set_mode(mode->mode);
        running = mode->mode;
        printf("Starting %s...\n", mode->name);

        transition = true;
        mode->init();
        transition = false;
        /* Unless it failed and selected memory card mode instead */
        if (settings_get_mode(true) == running)
            gui_mode_started(running);

        while (true) {
            service();
            if (!mode->task())
                break;
        }

        transition = true;
        printf("%s: leaving for %s\n", mode->name, select_run_mode(settings_get_mode(true))->name);
        gui_mode_switching(settings_get_mode(true));
        mode->deinit();
    }
}
