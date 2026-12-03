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
#include "gecko_mode.h"
#include "usbgecko/usbgecko.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif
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
    if (!gc_mmceman_select(command, mode, number, channel))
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
    if (!gc_mmceman_ready()) {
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

static void cmd_help(char *arg) {
    (void)arg;
    switch (device_mode_get()) {
        case DEVICE_MODE_SDGECKO:
            puts("SDGecko Mode: help | version | status | set mode gc (back to memory card mode)");
            break;
        case DEVICE_MODE_USBGECKO:
        case DEVICE_MODE_USBGECKO_FTDI:
            puts("USB Gecko Mode: help | version | status | set mode gc (back to memory card mode)");
            puts("The GameCube's data is on the second serial port");
            break;
        case DEVICE_MODE_USB_STORAGE:
            puts("help | version | set mode gc (retry failed remount)");
            return;
        case DEVICE_MODE_MC:
            puts("set mode mass: expose the microSD over USB until eject");
            puts("help | version | status | ls [PATH] | stat PATH");
            puts("card next|prev|NUMBER | channel next|prev|NUMBER | game ID");
            puts("set card NUMBER [channel NUMBER] | set game ID [channel NUMBER]");
            puts("set mode sdgecko: emulate an SD Gecko with the raw microSD");
            puts("set mode usbgecko: emulate a USB Gecko on a second serial port");
#if USBGECKO_FTDI
            puts("set mode ftdi: USB Gecko Mode as the FTDI device in " USB_FTDI_CONFIG_PATH);
#endif
            break;
    }
#if DEBUG_USB_UART
    puts("Debug commands: reset bl|dev (legacy blr/rrr)");
#endif
}

static void cmd_version(char *arg) {
    (void)arg;
    printf("FlipperMCE %s (%s)\n", flippermce_version, flippermce_variant);
}

static void cmd_status(char *arg) {
    (void)arg;
    const device_mode_t mode = device_mode_get();
    if (device_mode_is_gecko(mode) && !gecko_mode_running()) {
        puts(mode == DEVICE_MODE_SDGECKO ? "mode=sdgecko switching" : "mode=usbgecko switching");
    } else if (device_mode_is_usbgecko(mode)) {
        usbgecko_status_t st;
        usbgecko_get_status(&st);
        printf("mode=usbgecko from_gc=%lu to_gc=%lu\n",
               (unsigned long)st.bytes_from_gc, (unsigned long)st.bytes_to_gc);
    } else if (mode == DEVICE_MODE_SDGECKO) {
        sdgecko_status_t st;
        sdgecko_get_status(&st);
        printf("mode=sdgecko sectors=%lu read=%lu written=%lu write_errors=%lu\n",
               (unsigned long)st.sectors, (unsigned long)st.blocks_read,
               (unsigned long)st.blocks_written, (unsigned long)st.write_errors);
    } else if (!gc_mmceman_ready()) {
        puts("ERR busy or unavailable");
    } else {
        printf("card=%d channel=%d folder=%s\n", gc_cardman_get_idx(), gc_cardman_get_channel(), gc_cardman_get_folder_name());
    }
}

static void cmd_mode_gc(char *arg) {
    (void)arg;
    switch (device_mode_get()) {
        case DEVICE_MODE_MC:
            puts("ERR already in memory card mode");
            break;
        case DEVICE_MODE_SDGECKO:
        case DEVICE_MODE_USBGECKO:
        case DEVICE_MODE_USBGECKO_FTDI:
            puts(device_mode_request(DEVICE_MODE_MC) ? "OK switching to memory card mode" : "ERR busy switching");
            break;
        case DEVICE_MODE_USB_STORAGE:
            puts(device_mode_request(DEVICE_MODE_MC) ? "OK SD remount requested" : "ERR eject the USB drive first");
            break;
    }
}

static void cmd_mode_mass(char *arg) {
    (void)arg;
    puts(device_mode_request(DEVICE_MODE_USB_STORAGE) ? "OK USB storage requested" : "ERR card busy");
}

static void cmd_mode_sdgecko(char *arg) {
    (void)arg;
    if (device_mode_get() == DEVICE_MODE_SDGECKO) {
        puts("ERR already in SDGecko Mode");
        return;
    }
    puts(device_mode_request(DEVICE_MODE_SDGECKO) ? "OK switching to SDGecko Mode" : "ERR card busy");
}

static void cmd_mode_usbgecko(char *arg) {
    (void)arg;
    if (device_mode_get() == DEVICE_MODE_USBGECKO) {
        puts("ERR already in USB Gecko Mode");
        return;
    }
    puts(device_mode_request(DEVICE_MODE_USBGECKO) ? "OK switching to USB Gecko Mode" : "ERR card busy");
}

#if USBGECKO_FTDI
static void cmd_mode_ftdi(char *arg) {
    (void)arg;
    if (!usb_ftdi_available())
        puts("ERR no usable " USB_FTDI_CONFIG_PATH);
    else
        puts(device_mode_request(DEVICE_MODE_USBGECKO_FTDI) ? "OK switching to USB Gecko Mode (FTDI)"
                                                            : "ERR card busy");
}
#endif

static void cmd_card(char *arg) {
    select_card(MMCEMAN_CMDS_SET_CARD, arg);
}

static void cmd_channel(char *arg) {
    select_card(MMCEMAN_CMDS_SET_CHANNEL, arg);
}

static void cmd_game(char *id) {
    uint16_t channel = 0;
    bool valid = optional_channel(id, &channel) && strlen(id) == 4;
    for (size_t i = 0; valid && i < 4; ++i)
        valid = (id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= '0' && id[i] <= '9');
    if (!valid)
        puts("ERR expected four uppercase letters or digits, optionally channel NUMBER (1-255)");
    else if (!gc_mmceman_select_game(id, channel))
        puts("ERR game ID rejected or busy");
    else
        puts("OK selection requested");
}

static void cmd_ls(char *path) {
    inspect_path(path, true);
}

static void cmd_stat(char *path) {
    inspect_path(path, false);
}

#if DEBUG_USB_UART
static void cmd_reset_bl(char *arg) {
    (void)arg;
    reset_usb_boot(0, 0);
}

static void cmd_reset_dev(char *arg) {
    (void)arg;
    watchdog_reboot(0, 0, 0);
}
#endif

/* Modes a command is available in */
#define IN_MC      (1u << DEVICE_MODE_MC)
#define IN_SDGECKO (1u << DEVICE_MODE_SDGECKO)
#define IN_USBGECKO ((1u << DEVICE_MODE_USBGECKO) | (1u << DEVICE_MODE_USBGECKO_FTDI))
#define IN_USB     (1u << DEVICE_MODE_USB_STORAGE)
#define IN_GECKO   (IN_SDGECKO | IN_USBGECKO)
#define IN_ALL     (IN_MC | IN_GECKO | IN_USB)

/* A name ending in a space takes an argument; the others must match exactly
 * and get an empty one. */
static const struct {
    const char *name;
    uint8_t modes;
    void (*run)(char *arg);
} commands[] = {
    {"help",             IN_ALL,             cmd_help},
    {"version",          IN_ALL,             cmd_version},
    {"status",           IN_MC | IN_GECKO,   cmd_status},
    {"set mode gc",      IN_ALL,             cmd_mode_gc},
    {"set mode mass",    IN_MC,              cmd_mode_mass},
    {"set mode sdgecko", IN_MC | IN_GECKO,   cmd_mode_sdgecko},
    {"set mode usbgecko", IN_MC | IN_GECKO,  cmd_mode_usbgecko},
#if USBGECKO_FTDI
    {"set mode ftdi",    IN_MC | IN_GECKO,   cmd_mode_ftdi},
#endif
    {"card ",            IN_MC,              cmd_card},
    {"channel ",         IN_MC,              cmd_channel},
    {"game ",            IN_MC,              cmd_game},
    {"ls",               IN_MC,              cmd_ls},
    {"ls ",              IN_MC,              cmd_ls},
    {"stat",             IN_MC,              cmd_stat},
    {"stat ",            IN_MC,              cmd_stat},
#if DEBUG_USB_UART
    {"reset bl",         IN_ALL,             cmd_reset_bl},
    {"reset dev",        IN_ALL,             cmd_reset_dev},
#endif
};

/* Short and legacy spellings */
static const struct {
    const char *alias, *command;
} aliases[] = {
    {"c+", "card next"}, {"c-", "card prev"}, {"ch+", "channel next"}, {"ch-", "channel prev"},
    {"sdg", "set mode sdgecko"}, {"ugk", "set mode usbgecko"}, {"blr", "reset bl"}, {"rrr", "reset dev"},
    {"set card ", "card "}, {"set channel ", "channel "}, {"set game ", "game "},
};

static void command(char *s) {
    char expanded[LINE_SIZE + 16];
    while (*s == ' ')
        ++s;
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ')
        s[--n] = '\0';
    if (!*s)
        return;

    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); ++i) {
        size_t len = strlen(aliases[i].alias);
        bool prefix = aliases[i].alias[len - 1] == ' ';
        if (prefix ? !strncmp(s, aliases[i].alias, len) : !strcmp(s, aliases[i].alias)) {
            snprintf(expanded, sizeof(expanded), "%s%s", aliases[i].command, s + len);
            s = expanded;
            break;
        }
    }

    const device_mode_t mode = device_mode_get();
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        size_t len = strlen(commands[i].name);
        bool takes_arg = commands[i].name[len - 1] == ' ';
        if (takes_arg ? strncmp(s, commands[i].name, len) : strcmp(s, commands[i].name))
            continue;
        if (!(commands[i].modes & (1u << mode)))
            puts(mode == DEVICE_MODE_SDGECKO    ? "ERR not available in SDGecko Mode; try help"
                 : device_mode_is_usbgecko(mode) ? "ERR not available in USB Gecko Mode; try help"
                                                : "ERR USB storage owns the card or is switching modes");
        else
            commands[i].run(s + len); /* the argument, or the empty end */
        return;
    }
    puts("ERR unknown command; try help");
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
