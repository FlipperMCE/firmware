#include "serial_input.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pico/stdlib.h"
#if DEBUG_USB_UART
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#endif
#include "device_mode.h"
#include "gc_cardman.h"
#include "mmceman/gc_mmceman.h"
#include "sd.h"
#include "sdgecko/sdgecko.h"
#include "sdgecko_mode.h"
#include "version/version.h"

#define LINE_SIZE 96
#define INPUT_BUDGET 32
#define LS_LIMIT 16

static char line[LINE_SIZE];
static size_t length;
static bool overflow;
static bool last_cr;

void serial_input_reset(void) {
    length = 0;
    overflow = false;
    last_cr = false;
}

/* Match GUI-v2's optional `channel <idx>` on card and game selections. */
static bool optional_channel(char *arg, uint16_t *channel) {
    *channel = 0;
    char *suffix = strchr(arg, ' ');
    if (!suffix)
        return true;
    *suffix++ = '\0';
    while (*suffix == ' ')
        ++suffix;
    if (strncmp(suffix, "channel ", 8))
        return false;
    suffix += 8;
    while (*suffix == ' ')
        ++suffix;
    if (!isdigit((unsigned char)*suffix))
        return false;
    char *end;
    unsigned long value = strtoul(suffix, &end, 10);
    if (*end || value < 1 || value > 255)
        return false;
    *channel = (uint16_t)value;
    return true;
}

static void select_card(uint8_t command, char *arg) {
    while (*arg == ' ')
        ++arg;
    uint16_t channel = 0;
    if (command == MMCEMAN_CMDS_SET_CARD && !optional_channel(arg, &channel)) {
        puts("ERR expected optional channel NUMBER (1-255)");
        return;
    }
    uint8_t mode = MMCEMAN_MODE_NUM;
    uint16_t number = 0;
    if (!strcmp(arg, "next") || !strcmp(arg, "up") || !strcmp(arg, "+"))
        mode = MMCEMAN_MODE_NEXT;
    else if (!strcmp(arg, "prev") || !strcmp(arg, "down") || !strcmp(arg, "-"))
        mode = MMCEMAN_MODE_PREV;
    else {
        char *end;
        unsigned long value;
        if (!*arg || !isdigit((unsigned char)*arg)) {
            puts("ERR expected next, prev, or a number");
            return;
        }
        value = strtoul(arg, &end, 10);
        if (*end || value < 1 || value > (command == MMCEMAN_CMDS_SET_CARD ? 65534UL : 255UL)) {
            puts("ERR number out of range");
            return;
        }
        number = (uint16_t)value;
    }
    if (!gc_mmceman_serial_select(command, mode, number, channel))
        puts("ERR selection rejected or busy");
    else
        puts("OK selection requested");
}

static void inspect_path(const char *path, bool list) {
    while (*path == ' ')
        ++path;
    if (!*path) {
        if (!list) {
            puts("ERR expected a path");
            return;
        }
        path = "/";
    }
    if (!gc_mmceman_serial_ready()) {
        puts("ERR busy or unavailable");
        return;
    }

    int fd = sd_open(path, O_RDONLY);
    if (fd < 0) {
        puts("ERR could not open path");
        return;
    }

    if (!list) {
        if (sd_is_dir(fd))
            puts("Directory");
        else
            printf("File: %" PRIu64 " bytes\n", sd_filesize64(fd));
    } else if (!sd_is_dir(fd)) {
        puts("ERR path is not a directory");
    } else {
        for (unsigned count = 0; count < LS_LIMIT; ++count) {
            int entry = sd_iterate_dir(fd, -1);
            if (entry < 0)
                break;
            char name[96] = {0};
            sd_get_name(entry, name, sizeof(name));
            if (sd_is_dir(entry))
                printf("D %s\n", name);
            else
                printf("F %" PRIu64 " %s\n", sd_filesize64(entry), name);
            sd_close(entry);
            if (count + 1 == LS_LIMIT)
                puts("Listing limited to 16 entries");
        }
    }
    sd_close(fd);
}

static void command(char *s) {
    while (*s == ' ')
        ++s;
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ')
        s[--n] = '\0';
    if (!*s)
        return;

    if (device_mode_get() == DEVICE_MODE_SDGECKO) {
        /* No memory card state in this mode */
        if (!strcmp(s, "help")) {
            puts("SDGecko Mode: help | version | status | set mode gc (back to memory card mode)");
#if DEBUG_USB_UART
            puts("Debug commands: reset bl|dev (legacy blr/rrr)");
#endif
        } else if (!strcmp(s, "version")) {
            printf("FlipperMCE %s (%s)\n", flippermce_version, flippermce_variant);
        } else if (!strcmp(s, "status")) {
            sdgecko_status_t st;
            sdgecko_get_status(&st);
            if (!sdgecko_mode_running())
                puts("mode=sdgecko switching");
            else
                printf("mode=sdgecko sectors=%lu read=%lu written=%lu write_errors=%lu\n",
                       (unsigned long)st.sectors, (unsigned long)st.blocks_read,
                       (unsigned long)st.blocks_written, (unsigned long)st.write_errors);
        } else if (!strcmp(s, "set mode gc")) {
            puts(device_mode_request(DEVICE_MODE_MC) ? "OK switching to memory card mode" : "ERR busy switching");
#if DEBUG_USB_UART
        } else if (!strcmp(s, "reset bl") || !strcmp(s, "blr")) {
            reset_usb_boot(0, 0);
        } else if (!strcmp(s, "reset dev") || !strcmp(s, "rrr")) {
            watchdog_reboot(0, 0, 0);
#endif
        } else {
            puts("ERR not available in SDGecko Mode; try help");
        }
        return;
    }

    if (!strncmp(s, "set card ", 9) || !strncmp(s, "set channel ", 12) || !strncmp(s, "set game ", 9))
        s += 4;

    if (!strcmp(s, "help")) {
        if (device_mode_get() == DEVICE_MODE_USB_STORAGE) {
            puts("help | version | set mode gc (retry failed remount)");
            return;
        }
        puts("set mode mass: expose the microSD over USB until eject");
        puts("help | version | status | ls [PATH] | stat PATH");
        puts("card next|prev|NUMBER | channel next|prev|NUMBER | game ID");
        puts("set card NUMBER [channel NUMBER] | set game ID [channel NUMBER]");
        puts("set mode sdgecko: emulate an SD Gecko with the raw microSD");
#if DEBUG_USB_UART
        puts("Debug commands: reset bl|dev (legacy blr/rrr)");
#endif
    } else if (!strcmp(s, "version")) {
        printf("FlipperMCE %s (%s)\n", flippermce_version, flippermce_variant);
    } else if (!strcmp(s, "set mode gc") && device_mode_get() == DEVICE_MODE_USB_STORAGE) {
        puts(device_mode_request(DEVICE_MODE_MC) ? "OK SD remount requested" : "ERR eject the USB drive first");
    } else if (device_mode_get() == DEVICE_MODE_USB_STORAGE) {
        puts("ERR USB storage owns the card or is switching modes");
    } else if (!strcmp(s, "set mode mass")) {
        puts(device_mode_request(DEVICE_MODE_USB_STORAGE) ? "OK USB storage requested" : "ERR card busy");
    } else if (!strcmp(s, "set mode gc")) {
        puts("ERR already in memory card mode");
    } else if (!strcmp(s, "set mode sdgecko") || !strcmp(s, "sdg")) {
        puts(device_mode_request(DEVICE_MODE_SDGECKO) ? "OK switching to SDGecko Mode" : "ERR card busy");
    } else if (!strcmp(s, "status")) {
        if (!gc_mmceman_serial_ready())
            puts("ERR busy or unavailable");
        else
            printf("card=%d channel=%d folder=%s\n", gc_cardman_get_idx(), gc_cardman_get_channel(), gc_cardman_get_folder_name());
    } else if (!strncmp(s, "card ", 5)) {
        select_card(MMCEMAN_CMDS_SET_CARD, s + 5);
    } else if (!strncmp(s, "channel ", 8)) {
        select_card(MMCEMAN_CMDS_SET_CHANNEL, s + 8);
    } else if (!strcmp(s, "c+") || !strcmp(s, "c-")) {
        select_card(MMCEMAN_CMDS_SET_CARD, s + 1);
    } else if (!strcmp(s, "ch+") || !strcmp(s, "ch-")) {
        select_card(MMCEMAN_CMDS_SET_CHANNEL, s + 2);
    } else if (!strncmp(s, "game ", 5)) {
        char *id = s + 5;
        uint16_t channel = 0;
        bool valid = optional_channel(id, &channel) && strlen(id) == 4;
        for (size_t i = 0; valid && i < 4; ++i)
            valid = (id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= '0' && id[i] <= '9');
        if (!valid)
            puts("ERR expected four uppercase letters or digits, optionally channel NUMBER (1-255)");
        else if (!gc_mmceman_serial_select_game(id, channel))
            puts("ERR game ID rejected or busy");
        else
            puts("OK selection requested");
    } else if (!strcmp(s, "ls")) {
        inspect_path("/", true);
    } else if (!strncmp(s, "ls ", 3)) {
        inspect_path(s + 3, true);
    } else if (!strcmp(s, "stat") || !strncmp(s, "stat ", 5)) {
        inspect_path(s + 4, false);
#if DEBUG_USB_UART
    } else if (!strcmp(s, "reset bl") || !strcmp(s, "blr")) {
        reset_usb_boot(0, 0);
    } else if (!strcmp(s, "reset dev") || !strcmp(s, "rrr")) {
        watchdog_reboot(0, 0, 0);
#endif
    } else {
        puts("ERR unknown command; try help");
    }
}

void serial_input_task(void) {
    for (int i = 0; i < INPUT_BUDGET; ++i) {
        int c = getchar_timeout_us(0);
        if (c == PICO_ERROR_TIMEOUT)
            break;
        if (c == '\r' || c == '\n') {
            if (c == '\n' && last_cr) {
                last_cr = false;
                continue;
            }
            last_cr = c == '\r';
            if (overflow)
                puts("ERR line too long");
            else {
                line[length] = '\0';
                command(line);
            }
            length = 0;
            overflow = false;
        } else {
            last_cr = false;
            if (c == 8 || c == 127) {
                if (!overflow && length)
                    --length;
            } else if (c >= 32 && c <= 126) {
                if (length + 1 >= sizeof(line) || overflow) {
                    overflow = true;
                    continue;
                }
                line[length++] = (char)c;
#if DEBUG_USB_UART
                /* Preserve the original unframed commands used by debug tools. */
                line[length] = '\0';
                if (!strcmp(line, "c+") || !strcmp(line, "c-") || !strcmp(line, "ch+") ||
                    !strcmp(line, "ch-") || !strcmp(line, "blr") || !strcmp(line, "rrr") ||
                    !strcmp(line, "sdg")) {
                    command(line);
                    length = 0;
                }
#endif
            }
        }
    }
}
