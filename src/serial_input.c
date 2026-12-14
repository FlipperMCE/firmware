/*
 * USB-CDC command interface, laid out like sd2psXtd's (serial_input.c there):
 * a "> " prompt with echo and backspace, the same command names and messages,
 * plus FlipperMCE's status command and modes. Core 0, main loop.
 */
#include "serial_input.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "device_mode.h"
#include "gc_cardman.h"
#include "mmceman/gc_mmceman.h"
#include "sd.h"
#include "sdgecko/sdgecko.h"
#include "usb_session.h"
#include "usbgecko/usbgecko.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif
#include "version/version.h"

#define SERIAL_INPUT_BUFFER_SIZE 256
#define SERIAL_INPUT_MAX_ARGS    8
#define SERIAL_INPUT_PATH_SIZE   128
#define SERIAL_INPUT_LS_MAX      512
#define SERIAL_INPUT_BUDGET      32 /* characters per main loop pass */

#define ASCII_BS  0x08
#define ASCII_DEL 0x7F

typedef enum {
    SERIAL_INPUT_CMD_NONE = 0,
    SERIAL_INPUT_CMD_INVALID,
    SERIAL_INPUT_CMD_RESET,
    SERIAL_INPUT_CMD_RESET_TO_BOOTLOADER,
    SERIAL_INPUT_CMD_MODE,
    SERIAL_INPUT_CMD_CHANNEL_UP,
    SERIAL_INPUT_CMD_CHANNEL_DOWN,
    SERIAL_INPUT_CMD_CARD_UP,
    SERIAL_INPUT_CMD_CARD_DOWN,
    SERIAL_INPUT_CMD_CARD_IDX,
    SERIAL_INPUT_CMD_CHANNEL_IDX,
    SERIAL_INPUT_CMD_GAMEID,
    SERIAL_INPUT_CMD_VERSION,
    SERIAL_INPUT_CMD_STATUS,
    SERIAL_INPUT_CMD_LS,
    SERIAL_INPUT_CMD_STAT,
    SERIAL_INPUT_CMD_HELP
} serial_input_cmd_t;

typedef struct {
    serial_input_cmd_t cmd;
    int idx;
    int channel;
    device_mode_t mode;
    char gameid[16];
    char path[SERIAL_INPUT_PATH_SIZE];
    const char *error;
} serial_input_cmd_data_t;

static const char prompt[] = "> ";

static const char help_text[] =
    "Serial Input Commands:\n"
    "  help                                - Show this help\n"
    "  version                             - Show firmware version and mode\n"
    "  status                              - Show the card, or the gecko mode's counters\n"
    "  ls [path]                           - List a directory on the SD card\n"
    "  stat <path>                         - Show whether a path exists, its type and size\n"
    "  reset bl                            - Reset to bootloader\n"
    "  reset dev                           - Reset device\n"
    "  channel up                          - Channel up\n"
    "  channel down                        - Channel down\n"
    "  set channel <idx>                   - Set channel index\n"
    "  card up                             - Card up\n"
    "  card down                           - Card down\n"
    "  set card <idx> [channel <idx>]      - Set card with optional channel\n"
    "  set game <id> [channel <idx>]       - Set game with optional channel\n"
#if USBGECKO_FTDI
    "  set mode <mode>                     - Set mode: gc, sdgecko, usbgecko, ftdi, mass\n";
#else
    "  set mode <mode>                     - Set mode: gc, sdgecko, usbgecko, mass\n";
#endif

static char in_buffer[SERIAL_INPUT_BUFFER_SIZE];
static size_t in_len;
static bool prompt_started;
static bool prompt_needs_redraw;
static bool ignore_next_lf;
static bool own_output; /* our own output, not something interrupting the prompt */

static void cmd_data_init(serial_input_cmd_data_t *cmd_data) {
    cmd_data->cmd = SERIAL_INPUT_CMD_NONE;
    cmd_data->idx = -1;
    cmd_data->channel = -1;
    cmd_data->mode = DEVICE_MODE_MC;
    cmd_data->gameid[0] = '\0';
    cmd_data->path[0] = '\0';
    cmd_data->error = NULL;
}

void serial_input_reset(void) {
    in_len = 0;
    in_buffer[0] = '\0';
    prompt_started = false;
    prompt_needs_redraw = false;
    ignore_next_lf = false;
}

/* Output from elsewhere while the prompt waits: it starts on a new line, and
 * the prompt with what was typed so far is drawn again afterwards. */
bool serial_input_prompt_interrupt(void) {
    if (!prompt_started || own_output)
        return false;
    prompt_started = false;
    prompt_needs_redraw = true;
    return true;
}

static void terminal_prompt(void) {
    printf("%s%s", prompt, in_buffer);
    prompt_started = true;
    prompt_needs_redraw = false;
}

static void terminal_erase_last_char(void) {
    /* Most terminals send BS (^H) or DEL (^?) for Backspace; erase with ANSI
     * cursor-left so terminals that do not move on BS redraw cleanly. */
    printf("\x1b[D \x1b[D");
}

static int tokenize(char *input, char *argv[], int max_args) {
    int argc = 0;
    char *p = input;

    while (*p != '\0') {
        while (isspace((unsigned char)*p))
            *p++ = '\0';
        if (*p == '\0')
            break;
        if (argc >= max_args)
            return -1;
        argv[argc++] = p;
        while ((*p != '\0') && !isspace((unsigned char)*p))
            ++p;
    }
    return argc;
}

static bool parse_int_arg(const char *text, int *value) {
    char *end = NULL;
    long parsed = strtol(text, &end, 10);

    if ((text == end) || (*end != '\0') || (parsed < 0) || (parsed > UINT16_MAX))
        return false;
    *value = (int)parsed;
    return true;
}

static bool parse_optional_channel(int argc, char *argv[], int start_arg, int *channel, const char **error) {
    *channel = -1;
    if (argc == start_arg)
        return true;
    if ((argc != start_arg + 2) || (strcmp(argv[start_arg], "channel") != 0)) {
        *error = "Expected optional syntax: channel <idx>";
        return false;
    }
    if (!parse_int_arg(argv[start_arg + 1], channel) || *channel < 1 || *channel > 255) {
        *error = "Invalid channel index";
        return false;
    }
    return true;
}

static bool copy_path_arg(const char *text, serial_input_cmd_data_t *cmd_data) {
    if (strlen(text) >= sizeof(cmd_data->path)) {
        cmd_data->error = "Path is too long";
        return false;
    }
    strcpy(cmd_data->path, text);
    return true;
}

/* GameCube IDs: four (or six, with the maker code) uppercase letters or digits */
static bool valid_gameid(const char *id) {
    const size_t n = strlen(id);
    if (n != 4 && n != 6)
        return false;
    for (size_t i = 0; i < n; ++i)
        if (!((id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= '0' && id[i] <= '9')))
            return false;
    return true;
}

static const char *mode_name(device_mode_t mode) {
    switch (mode) {
        case DEVICE_MODE_SDGECKO: return "SDGecko";
        case DEVICE_MODE_USBGECKO: return "USB Gecko";
        case DEVICE_MODE_USBGECKO_FTDI: return "USB Gecko (FTDI)";
        case DEVICE_MODE_USB_STORAGE: return "USB Storage";
        case DEVICE_MODE_MMCE_EXCLUSIVE: return "MMCE Exclusive";
        default: return "Memory Card";
    }
}

static void parse_command(char *input, serial_input_cmd_data_t *cmd_data) {
    char *argv[SERIAL_INPUT_MAX_ARGS];
    int argc;

    cmd_data_init(cmd_data);
    argc = tokenize(input, argv, SERIAL_INPUT_MAX_ARGS);

    if (argc == 0)
        return;
    if (argc < 0) {
        cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
        cmd_data->error = "Too many arguments";
        return;
    }

    if ((argc == 1) && (strcmp(argv[0], "help") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_HELP;
    } else if ((argc == 1) && (strcmp(argv[0], "version") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_VERSION;
    } else if ((argc == 1) && (strcmp(argv[0], "status") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_STATUS;
    } else if ((argc >= 1) && (argc <= 2) && (strcmp(argv[0], "ls") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_LS;
        if (!copy_path_arg((argc == 2) ? argv[1] : "/", cmd_data))
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
    } else if ((argc == 2) && (strcmp(argv[0], "stat") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_STAT;
        if (!copy_path_arg(argv[1], cmd_data))
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
    } else if ((argc == 2) && (strcmp(argv[0], "reset") == 0) && (strcmp(argv[1], "bl") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_RESET_TO_BOOTLOADER;
    } else if ((argc == 2) && (strcmp(argv[0], "reset") == 0) && (strcmp(argv[1], "dev") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_RESET;
    } else if ((argc == 2) && (strcmp(argv[0], "channel") == 0) && (strcmp(argv[1], "up") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_CHANNEL_UP;
    } else if ((argc == 2) && (strcmp(argv[0], "channel") == 0) && (strcmp(argv[1], "down") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_CHANNEL_DOWN;
    } else if ((argc == 2) && (strcmp(argv[0], "card") == 0) && (strcmp(argv[1], "up") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_CARD_UP;
    } else if ((argc == 2) && (strcmp(argv[0], "card") == 0) && (strcmp(argv[1], "down") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_CARD_DOWN;
    } else if ((argc >= 3) && (strcmp(argv[0], "set") == 0) && (strcmp(argv[1], "channel") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_CHANNEL_IDX;
        if ((argc != 3) || !parse_int_arg(argv[2], &cmd_data->idx) || cmd_data->idx < 1 || cmd_data->idx > 255) {
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
            cmd_data->error = "Usage: set channel <idx>";
        }
    } else if ((argc >= 3) && (strcmp(argv[0], "set") == 0) && (strcmp(argv[1], "card") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_CARD_IDX;
        if (!parse_int_arg(argv[2], &cmd_data->idx) || cmd_data->idx < 1 || cmd_data->idx > 65534) {
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
            cmd_data->error = "Invalid card index";
        } else if (!parse_optional_channel(argc, argv, 3, &cmd_data->channel, &cmd_data->error)) {
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
        }
    } else if ((argc >= 3) && (strcmp(argv[0], "set") == 0) && (strcmp(argv[1], "game") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_GAMEID;
        if (strlen(argv[2]) >= sizeof(cmd_data->gameid)) {
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
            cmd_data->error = "Game ID is too long";
        } else if (!parse_optional_channel(argc, argv, 3, &cmd_data->channel, &cmd_data->error)) {
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
        } else {
            strcpy(cmd_data->gameid, argv[2]);
        }
    } else if ((argc == 3) && (strcmp(argv[0], "set") == 0) && (strcmp(argv[1], "mode") == 0)) {
        cmd_data->cmd = SERIAL_INPUT_CMD_MODE;
        if (strcmp(argv[2], "gc") == 0) {
            cmd_data->mode = DEVICE_MODE_MC;
        } else if (strcmp(argv[2], "sdgecko") == 0) {
            cmd_data->mode = DEVICE_MODE_SDGECKO;
        } else if (strcmp(argv[2], "usbgecko") == 0) {
            cmd_data->mode = DEVICE_MODE_USBGECKO;
#if USBGECKO_FTDI
        } else if (strcmp(argv[2], "ftdi") == 0) {
            cmd_data->mode = DEVICE_MODE_USBGECKO_FTDI;
#endif
        } else if (strcmp(argv[2], "mass") == 0) {
            cmd_data->mode = DEVICE_MODE_USB_STORAGE;
        } else {
            cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
#if USBGECKO_FTDI
            cmd_data->error = "Mode must be one of: gc, sdgecko, usbgecko, ftdi, mass";
#else
            cmd_data->error = "Mode must be one of: gc, sdgecko, usbgecko, mass";
#endif
        }
    } else {
        cmd_data->cmd = SERIAL_INPUT_CMD_INVALID;
        cmd_data->error = "Unknown command. Type 'help' for available commands.";
    }
}

/* ------------------------------------------------------------ commands */

static void print_busy(void) {
    printf("Busy: card operation in progress\n");
}

static void cmd_stat(const char *path) {
    int fd;

    if (!gc_mmceman_ready()) {
        print_busy();
        return;
    }
    fd = sd_open(path, O_RDONLY);
    if (fd < 0) {
        printf("Missing: %s\n", path);
        return;
    }
    if (sd_is_dir(fd))
        printf("Dir: %s\n", path);
    else
        printf("File: %s size %llu\n", path, (unsigned long long)sd_filesize64(fd));
    sd_close(fd);
}

static void cmd_ls(const char *path) {
    int dir, entry, count = 0;
    char name[SERIAL_INPUT_PATH_SIZE];

    if (!gc_mmceman_ready()) {
        print_busy();
        return;
    }
    dir = sd_open(path, O_RDONLY);
    if (dir < 0) {
        printf("Missing: %s\n", path);
        return;
    }
    if (!sd_is_dir(dir)) {
        printf("Not a directory: %s\n", path);
        sd_close(dir);
        return;
    }
    /* sd_iterate_dir(dir, -1) opens the next entry and advances the
     * directory's position, so closing each entry walks the whole directory */
    while ((count < SERIAL_INPUT_LS_MAX) && ((entry = sd_iterate_dir(dir, -1)) >= 0)) {
        name[0] = '\0';
        sd_get_name(entry, name, sizeof(name));
        usb_session_drain(sizeof(name) + 32); /* long listings outgrow the output buffer */
        if (sd_is_dir(entry))
            printf("D %s\n", name);
        else
            printf("F %llu %s\n", (unsigned long long)sd_filesize64(entry), name);
        sd_close(entry);
        count++;
    }
    sd_close(dir);
    printf("Total: %d%s\n", count, (count >= SERIAL_INPUT_LS_MAX) ? " (truncated)" : "");
}

static void cmd_status(void) {
    if (device_mode_switching()) {
        const device_mode_t target = device_mode_requested();
        if (device_mode_is_gecko(target))
            printf(target == DEVICE_MODE_SDGECKO ? "mode=sdgecko switching\n" : "mode=usbgecko switching\n");
        else
            printf("Busy: switching modes\n");
        return;
    }
    const device_mode_t mode = device_mode_get();
    if (device_mode_is_usbgecko(mode)) {
        usbgecko_status_t st;
        usbgecko_get_status(&st);
        printf("mode=usbgecko from_gc=%lu to_gc=%lu\n", (unsigned long)st.bytes_from_gc,
               (unsigned long)st.bytes_to_gc);
    } else if (mode == DEVICE_MODE_SDGECKO) {
        sdgecko_status_t st;
        sdgecko_get_status(&st);
        printf("mode=sdgecko sectors=%lu read=%lu written=%lu write_errors=%lu\n", (unsigned long)st.sectors,
               (unsigned long)st.blocks_read, (unsigned long)st.blocks_written, (unsigned long)st.write_errors);
    } else if (mode == DEVICE_MODE_MMCE_EXCLUSIVE) {
        printf("mode=exclusive\n");
    } else if (!gc_mmceman_ready()) {
        print_busy();
    } else {
        printf("card=%d channel=%d folder=%s\n", gc_cardman_get_idx(), gc_cardman_get_channel(),
               gc_cardman_get_folder_name());
    }
}

static void select_card(uint8_t command, uint8_t mode, int number, int channel) {
    if (!gc_mmceman_select(command, mode, number > 0 ? (uint16_t)number : 0, channel > 0 ? (uint16_t)channel : 0))
        print_busy();
}

static void cmd_mode(device_mode_t target) {
    const device_mode_t mode = device_mode_get();
    if (target == mode) {
        printf("Already in %s mode\n", mode_name(mode));
        return;
    }
#if USBGECKO_FTDI
    if (target == DEVICE_MODE_USBGECKO_FTDI && !usb_ftdi_available()) {
        printf("Missing: " USB_FTDI_CONFIG_PATH "\n");
        return;
    }
#endif
    /* USB storage takes the SD card from the memory card only */
    if (target == DEVICE_MODE_USB_STORAGE && mode != DEVICE_MODE_MC) {
        printf("Busy: %s mode is running; set mode gc first\n", mode_name(mode));
        return;
    }
    switch (target) {
        case DEVICE_MODE_USB_STORAGE:
            printf("Switching USB to Mass Storage (eject to return)\n");
            break;
        case DEVICE_MODE_USBGECKO:
            printf("Set Mode: USB Gecko (data on the second serial port)\n");
            break;
        case DEVICE_MODE_USBGECKO_FTDI:
            printf("Set Mode: USB Gecko (FTDI); this serial port goes away\n");
            break;
        default:
            printf("Set Mode: %s\n", mode_name(target));
            break;
    }
    /* Memory card mode switches once the console leaves the card alone and
     * every write is saved, or gives up after 3 s */
    if (!device_mode_request(target))
        printf(device_mode_switching()                ? "Busy: switching modes\n"
               : mode == DEVICE_MODE_USB_STORAGE      ? "Busy: eject the USB drive first\n"
               : mode == DEVICE_MODE_MMCE_EXCLUSIVE   ? "Busy: the console has exclusive access to the SD card\n"
                                                      : "Busy: card operation in progress\n");
}

/* What each mode allows besides help, version and reset */
static bool allowed(const serial_input_cmd_data_t *cmd_data, device_mode_t mode) {
    switch (cmd_data->cmd) {
        case SERIAL_INPUT_CMD_NONE:
        case SERIAL_INPUT_CMD_INVALID:
        case SERIAL_INPUT_CMD_HELP:
        case SERIAL_INPUT_CMD_VERSION:
        case SERIAL_INPUT_CMD_RESET:
        case SERIAL_INPUT_CMD_RESET_TO_BOOTLOADER:
            return true;
        case SERIAL_INPUT_CMD_STATUS:
            return mode != DEVICE_MODE_USB_STORAGE;
        case SERIAL_INPUT_CMD_MODE:
            return true; /* cmd_mode() says why a switch cannot start */
        default:
            /* Card and file commands: not while the microSD changes hands */
            return mode == DEVICE_MODE_MC && !device_mode_switching();
    }
}

static void execute_command(const serial_input_cmd_data_t *cmd_data) {
    const device_mode_t mode = device_mode_get();
    if (!allowed(cmd_data, mode)) {
        if (mode == DEVICE_MODE_USB_STORAGE)
            printf("Busy: USB storage owns the SD card\n");
        else if (mode == DEVICE_MODE_MMCE_EXCLUSIVE)
            printf("Busy: the console has exclusive access to the SD card\n");
        else if (device_mode_switching())
            printf("Busy: switching modes\n");
        else
            printf("Busy: %s mode is running; set mode gc to leave\n", mode_name(mode));
        return;
    }
    switch (cmd_data->cmd) {
        case SERIAL_INPUT_CMD_NONE:
            break;
        case SERIAL_INPUT_CMD_INVALID:
            printf("%s\n", cmd_data->error ? cmd_data->error : "Invalid command");
            break;
        case SERIAL_INPUT_CMD_RESET_TO_BOOTLOADER:
            printf("Resetting to Bootloader\n");
            usb_session_drain(SERIAL_INPUT_BUFFER_SIZE);
            reset_usb_boot(0, 0);
            break;
        case SERIAL_INPUT_CMD_RESET:
            printf("Resetting\n");
            usb_session_drain(SERIAL_INPUT_BUFFER_SIZE);
            watchdog_reboot(0, 0, 0);
            break;
        case SERIAL_INPUT_CMD_CHANNEL_UP:
            printf("Channel Up\n");
            select_card(MMCEMAN_CMDS_SET_CHANNEL, MMCEMAN_MODE_NEXT, 0, 0);
            break;
        case SERIAL_INPUT_CMD_CHANNEL_DOWN:
            printf("Channel Down\n");
            select_card(MMCEMAN_CMDS_SET_CHANNEL, MMCEMAN_MODE_PREV, 0, 0);
            break;
        case SERIAL_INPUT_CMD_CHANNEL_IDX:
            printf("Set Channel Index: %d\n", cmd_data->idx);
            select_card(MMCEMAN_CMDS_SET_CHANNEL, MMCEMAN_MODE_NUM, cmd_data->idx, 0);
            break;
        case SERIAL_INPUT_CMD_CARD_UP:
            printf("Card Up\n");
            select_card(MMCEMAN_CMDS_SET_CARD, MMCEMAN_MODE_NEXT, 0, 0);
            break;
        case SERIAL_INPUT_CMD_CARD_DOWN:
            printf("Card Down\n");
            select_card(MMCEMAN_CMDS_SET_CARD, MMCEMAN_MODE_PREV, 0, 0);
            break;
        case SERIAL_INPUT_CMD_CARD_IDX:
            printf("Set Card Index: %d\n", cmd_data->idx);
            select_card(MMCEMAN_CMDS_SET_CARD, MMCEMAN_MODE_NUM, cmd_data->idx, cmd_data->channel);
            break;
        case SERIAL_INPUT_CMD_GAMEID:
            printf("Set Game ID: %s\n", cmd_data->gameid);
            if (!valid_gameid(cmd_data->gameid)) {
                printf("Invalid Game ID: %s\n", cmd_data->gameid);
            } else {
                char id[5];
                memcpy(id, cmd_data->gameid, 4);
                id[4] = '\0';
                if (!gc_mmceman_select_game(id, cmd_data->channel > 0 ? (uint16_t)cmd_data->channel : 0))
                    print_busy();
            }
            break;
        case SERIAL_INPUT_CMD_MODE:
            cmd_mode(cmd_data->mode);
            break;
        case SERIAL_INPUT_CMD_VERSION:
            printf("Version: %s\n", flippermce_version);
            printf("Commit: %s\n", flippermce_commit);
            printf("Branch: %s\n", flippermce_branch);
            printf("HW Variant: %s\n", flippermce_variant);
            printf("Mode: %s\n", mode_name(device_mode_get()));
            break;
        case SERIAL_INPUT_CMD_STATUS:
            cmd_status();
            break;
        case SERIAL_INPUT_CMD_LS:
            cmd_ls(cmd_data->path);
            break;
        case SERIAL_INPUT_CMD_STAT:
            cmd_stat(cmd_data->path);
            break;
        case SERIAL_INPUT_CMD_HELP:
            printf("%s", help_text);
            break;
    }
}

/* ------------------------------------------------------------ input */

static void submit_line(void) {
    char parse_buffer[SERIAL_INPUT_BUFFER_SIZE];
    serial_input_cmd_data_t cmd_data;

    printf("\r\n");
    if (in_len == 0) {
        terminal_prompt();
        return;
    }

    memcpy(parse_buffer, in_buffer, in_len + 1);
    parse_command(parse_buffer, &cmd_data);
    in_len = 0;
    in_buffer[0] = '\0';

    execute_command(&cmd_data);
    if (device_mode_switching() && cmd_data.cmd == SERIAL_INPUT_CMD_MODE) {
        /* The port may re-enumerate: a fresh prompt once a terminal opens it */
        prompt_started = false;
        return;
    }
    terminal_prompt();
}

void serial_input_task(void) {
    if (!usb_session_terminal_connected()) {
        /* A fresh prompt for the next terminal */
        prompt_started = false;
        in_len = 0;
        in_buffer[0] = '\0';
        return;
    }

    own_output = true;
    if (!prompt_started)
        terminal_prompt();

    for (int i = 0; i < SERIAL_INPUT_BUDGET; ++i) {
        int charin = getchar_timeout_us(0);
        if (charin == PICO_ERROR_TIMEOUT)
            break;
        if ((charin == '\n') && ignore_next_lf) {
            ignore_next_lf = false;
        } else if ((charin == '\n') || (charin == '\r')) {
            ignore_next_lf = (charin == '\r');
            submit_line();
        } else if ((charin == ASCII_BS) || (charin == ASCII_DEL)) {
            ignore_next_lf = false;
            if (in_len > 0) {
                --in_len;
                in_buffer[in_len] = '\0';
                terminal_erase_last_char();
            }
        } else if ((charin >= 0x20) && (charin <= 0x7E)) {
            ignore_next_lf = false;
            if (in_len < sizeof(in_buffer) - 1) {
                in_buffer[in_len++] = (char)charin;
                in_buffer[in_len] = '\0';
                printf("%c", (char)charin);
            } else {
                printf("\a");
            }
        }
    }
    own_output = false;
}
