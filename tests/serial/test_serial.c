#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define PICO_ERROR_TIMEOUT (-1)
#define O_RDONLY 0
static const char *input;
static unsigned calls;
static uint8_t selected_cmd, selected_mode;
static uint16_t selected, selected_channel;
static bool ready = true;
static bool reset_bootsel, reset_device;
static const char *flippermce_version = "test", *flippermce_variant = "test";
static const char *flippermce_commit = "abc", *flippermce_branch = "main";
static int getchar_timeout_us(unsigned timeout) { (void)timeout; return *input ? *input++ : -1; }
static int gc_cardman_get_idx(void) { return 1; }
static int gc_cardman_get_channel(void) { return 1; }
static const char *gc_cardman_get_folder_name(void) { return "Card1"; }
static int sd_open(const char *path, int flags) { (void)flags; return strcmp(path, "/") == 0 ? 3 : -1; }
static bool sd_is_dir(int fd) { return fd == 3; }
static uint64_t sd_filesize64(int fd) { (void)fd; return 0; }
static int dir_entries;
static int sd_iterate_dir(int fd, int previous) { (void)fd; (void)previous; return dir_entries-- > 0 ? 4 : -1; }
static void sd_get_name(int fd, char *name, size_t size) { (void)fd; snprintf(name, size, "entry"); }
static void sd_close(int fd) { (void)fd; }
static void reset_usb_boot(uint32_t a, uint32_t b) { (void)a; (void)b; reset_bootsel = true; }
static void watchdog_reboot(uint32_t a, uint32_t b, uint32_t c) { (void)a; (void)b; (void)c; reset_device = true; }
bool usb_session_terminal_connected(void) { return true; }
void usb_session_drain(unsigned room) { (void)room; }
#include "../../src/serial_input.c"
static device_mode_t mode = DEVICE_MODE_MC, requested = DEVICE_MODE_MC;
device_mode_t main_mode_running(void) { return mode; }
/* Like main.c: USB storage ends when the computer ejects the drive */
bool main_mode_request(device_mode_t target) {
    if (mode == DEVICE_MODE_USB_STORAGE) return false;
    requested = target;
    return true;
}
bool main_mode_switching(void) { return requested != mode; }
device_mode_t settings_get_mode(bool current) { return current ? requested : DEVICE_MODE_MC; }
void usbgecko_get_status(usbgecko_status_t *status) { *status = (usbgecko_status_t){0}; }
void sdgecko_get_status(sdgecko_status_t *status) { *status = (sdgecko_status_t){0}; }
bool gc_mmceman_ready(void) { return ready; }
bool gc_mmceman_select(uint8_t command, uint8_t mode, uint16_t number, uint16_t channel) {
    if (!ready) return false;
    ++calls; selected_cmd = command; selected_mode = mode; selected = number; selected_channel = channel;
    return true;
}
bool gc_mmceman_select_game(const char *id, uint16_t channel) {
    if (!ready) return false;
    assert(!strcmp(id, "GZLE"));
    ++calls; selected_channel = channel; return true;
}
static void run(const char *text) {
    input = text;
    while (*input) serial_input_task();
}
int main(void) {
    /* sd2psXtd's selection commands */
    run("set card 12 channel 3\r\n");
    assert(calls == 1 && selected_cmd == MMCEMAN_CMDS_SET_CARD && selected == 12 && selected_channel == 3);
    run("set game GZLE channel 255\n");
    assert(calls == 2 && selected_channel == 255);
    run("set game GZLE01\n");
    assert(calls == 3 && selected_channel == 0);
    run("set card 5\n");
    assert(calls == 4 && selected == 5 && selected_channel == 0);
    run("card up\n");
    assert(calls == 5 && selected_mode == MMCEMAN_MODE_NEXT && selected_cmd == MMCEMAN_CMDS_SET_CARD);
    run("channel down\n");
    assert(calls == 6 && selected_mode == MMCEMAN_MODE_PREV && selected_cmd == MMCEMAN_CMDS_SET_CHANNEL);
    run("set channel 2\n");
    assert(calls == 7 && selected_mode == MMCEMAN_MODE_NUM && selected == 2);

    /* Rejected: bad numbers and syntax, lowercase IDs, FlipperMCE's old spellings */
    run("set card 5 channel 0\nset game GZLE channel 256\nset card 5 channel 2 extra\n");
    run("set card 5 nope 2\nset game GZLE channel -1\nset game gzle\nset card 0\n");
    run("card next\nc+\nchannel 2\ngame GZLE\n");
    assert(calls == 7);
    ready = false;
    run("set card 5 channel 2\nset game GZLE channel 2\ncard up\n");
    assert(calls == 7);
    ready = true;

    /* Typing: backspace edits the line before it is submitted */
    run("set card 9x\b\n");
    assert(calls == 8 && selected == 9);

    /* ls walks the whole directory */
    dir_entries = 40;
    run("ls\n");
    assert(dir_entries < 0);

    /* Modes go through main.c; a gecko mode has no card commands */
    run("set mode sdgecko\n");
    assert(requested == DEVICE_MODE_SDGECKO);
    mode = DEVICE_MODE_SDGECKO;
    run("set card 5\nstatus\nset mode gc\n");
    assert(calls == 8 && requested == DEVICE_MODE_MC);
    mode = DEVICE_MODE_MC;
    run("set mode usbgecko\n");
    assert(requested == DEVICE_MODE_USBGECKO);
    mode = DEVICE_MODE_USBGECKO;
    requested = DEVICE_MODE_USBGECKO;
    run("card up\nstatus\nset mode gc\n");
    assert(calls == 8 && requested == DEVICE_MODE_MC);

    /* Straight from one gecko mode to the other, not into the same one */
    run("set mode sdgecko\n");
    assert(requested == DEVICE_MODE_SDGECKO);
    mode = DEVICE_MODE_SDGECKO;
    requested = DEVICE_MODE_MC;
    run("set mode sdgecko\n");
    assert(requested == DEVICE_MODE_MC);
    run("set mode usbgecko\n");
    assert(requested == DEVICE_MODE_USBGECKO);

    /* USB storage only from memory card mode: refused before any request */
    requested = DEVICE_MODE_MC;
    run("set mode mass\n");
    assert(requested == DEVICE_MODE_MC);
    mode = DEVICE_MODE_MC;
    run("set mode mass\n");
    assert(requested == DEVICE_MODE_USB_STORAGE);

    /* USB storage: no commands until the drive is ejected */
    mode = DEVICE_MODE_USB_STORAGE;
    requested = DEVICE_MODE_USB_STORAGE;
    run("set mode sdgecko\nstatus\nls\nset mode gc\n");
    assert(requested == DEVICE_MODE_USB_STORAGE);

    /* reset works in every mode, like sd2psXtd */
    run("version\nhelp\nreset bl\nreset dev\n");
    assert(reset_bootsel && reset_device);
    puts("\nCDC command tests passed");
    return 0;
}
