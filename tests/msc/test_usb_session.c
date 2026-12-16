/* usb_session.c's recovery of a locked up USB controller: the frame number
 * stops, or the host never configures the device. The TinyUSB and SDK surface
 * is mocked here (run.sh supplies empty headers). */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    void (*out_chars)(const char *buf, int len);
    int (*in_chars)(char *buf, int len);
} stdio_driver_t;
#define PICO_ERROR_NO_DATA (-1)
#define USB_SOF_RD_BITS 0x7ffu
#define USB_SIE_STATUS_BIT_STUFF_ERROR_BITS 0x02000000u

static struct { uint32_t sof_rd, sie_status; } usb_regs;
#define usb_hw (&usb_regs)

static uint64_t now = 1;
static bool running, up, connected, mounted, suspended;
static unsigned connects, disconnects;

static uint64_t time_us_64(void) { return now; }
static void sleep_ms(uint32_t ms) { now += ms * 1000u; }
static unsigned get_core_num(void) { return 0; }
static void stdio_set_driver_enabled(stdio_driver_t *driver, bool enabled) { (void)driver; (void)enabled; }
static void tusb_init(void) { assert(!running); running = true; }
static void tud_deinit(uint8_t port) { (void)port; assert(running && !up); running = false; }
static void tud_connect(void) { assert(running && !up); up = true; ++connects; }
static void tud_disconnect(void) { up = connected = mounted = false; ++disconnects; }
static void tud_task(void) { assert(running && up); }
static bool tud_connected(void) { return connected; }
static bool tud_mounted(void) { return mounted; }
static bool tud_suspended(void) { return suspended; }
static bool tud_cdc_connected(void) { return false; }
static uint32_t tud_cdc_read(void *buf, uint32_t len) { (void)buf; (void)len; return 0; }
static uint32_t tud_cdc_write_available(void) { return 0; }
static uint32_t tud_cdc_write_char(char c) { (void)c; return 0; }
static uint32_t tud_cdc_write_flush(void) { return 0; }
bool serial_input_prompt_interrupt(void) { return false; }

#include "usb_session.c"

/* The main loop for ms, with a frame each while the bus runs. The status bit
 * reads as written 1 to clear: the mock drops it when the code writes it. */
static void run(unsigned ms, bool frames) {
    while (ms--) {
        now += 1000;
        if (frames)
            usb_regs.sof_rd = (usb_regs.sof_rd + 1) & USB_SOF_RD_BITS;
        const uint32_t before = usb_regs.sie_status;
        usb_session_task();
        if (frames && before)
            usb_regs.sie_status = 0;
    }
}

static void host_configures(void) {
    connected = true;
    run(100, true);
    mounted = true;
    run(100, true);
}

int main(void) {
    usb_session_init();
    usb_regs.sie_status = 0;
    run(100, false); /* no host yet */
    host_configures();
    run(10000, true);
    assert(connects == 1 && !disconnects);

    /* Suspended, the bus has no frames: not a lockup */
    suspended = true;
    usb_regs.sie_status = 0;
    run(10000, false);
    assert(!disconnects);
    suspended = false;
    run(10, true);

    /* The main loop away: not one either, even if the frame number repeats */
    now += 4096000;
    usb_session_task();
    assert(!disconnects);

    /* Locked up while in use: detached after 50 ms, back after 250 ms */
    usb_regs.sie_status = 0;
    run(49, false);
    assert(!disconnects);
    run(3, false);
    assert(disconnects == 1 && connects == 1 && !usb_session_terminal_connected());
    run(252, false);
    assert(disconnects == 1 && connects == 2);
    host_configures();
    run(3000, true);

    /* Right after a bit stuffing error, before the host has configured it */
    usb_session_disconnect();
    usb_session_set_profile(USB_PROFILE_STORAGE);
    assert(disconnects == 2 && connects == 3);
    connected = true;
    run(100, true);
    usb_regs.sie_status = USB_SIE_STATUS_BIT_STUFF_ERROR_BITS;
    run(60, false);
    assert(disconnects == 3);

    /* Another profile meanwhile: no second detach from the pending one */
    usb_session_set_profile(USB_PROFILE_SERIAL);
    assert(disconnects == 4 && connects == 4);
    usb_regs.sie_status = 0;
    host_configures();
    run(3000, true);
    assert(disconnects == 4 && connects == 4);

    /* The host begins and never finishes: five times at most */
    mounted = false;
    for (unsigned i = 1; i <= 7; ++i) {
        connected = true;
        run(3300, true);
        assert(disconnects == 4 + (i < 5 ? i : 5));
    }
    host_configures();
    mounted = false;
    run(3300, true);
    assert(disconnects == 10);

    puts("USB session recovery tests passed");
    return 0;
}
