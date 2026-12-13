#include "card_config.h"
#include "sd.h"
#include "settings.h"
#include "debug.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ini.h"


#if LOG_LEVEL_CARD_CONF == 0
    #define log(x...)
#else
    #define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_CARD_CONF, level, fmt, ##x)
#endif

/* Two path components, plus a hyphen and a signed 32-bit channel number. */
#define MAX_CFG_PATH_LENGTH         (sizeof("MemoryCards/GC//.bin") + 2 * (MAX_FOLDER_NAME_LENGTH - 1) + 12)
#define CUSTOM_CARDS_CONFIG_PATH    (".flippermce/Game2Folder.ini")

typedef struct {
    const char *channel_number;
    char *channel_name;
    size_t channel_name_max_len;
    uint8_t card_size;
    uint8_t max_channels;
} parse_card_config_t;

typedef struct {
    char game_id[15];
    char *card_folder;
    size_t card_folder_max_len;
} parse_custom_card_folder_t;

static int parse_custom_card_folder(void *user, const char *section, const char *name, const char *value) {
    parse_custom_card_folder_t *ctx = user;

    #define MATCH(s, n) strcmp(section, s) == 0 && strcmp(name, n) == 0
    if (MATCH("GC", ctx->game_id)) {
        if (strlen(value) <= ctx->card_folder_max_len) {
            strlcpy(ctx->card_folder, value, ctx->card_folder_max_len);
        }
    }
    #undef MATCH

    log(LOG_TRACE, "s=%s n=%s card_folder=%s\n", section, name, ctx->card_folder);

    return 1;
}

static int parse_card_configuration(void *user, const char *section, const char *name, const char *value) {
    parse_card_config_t *ctx = user;

    #define MATCH(s, n) strcmp(section, s) == 0 && strcmp(name, n) == 0
    if (ctx->channel_number && MATCH("ChannelName", ctx->channel_number)) {
        if (ctx->channel_name && ctx->channel_name_max_len > 0) {
            strlcpy(ctx->channel_name, value, ctx->channel_name_max_len);
        }
    } else if (MATCH("Settings", "CardSize")) {
        uint8_t size = (uint8_t)atoi(value);
        switch (size) {
            case 4:
            case 8:
            case 16:
            case 32:
            case 64:
                ctx->card_size = size;
                break;
            default:
                break;
        }
    } else if (MATCH("Settings", "MaxChannels")) {
        long max_channels = strtol(value, NULL, 10);
        if (max_channels > 0) {
            ctx->max_channels = (uint8_t)(max_channels > UINT8_MAX ? UINT8_MAX : max_channels);
        }
    }
    #undef MATCH

    return 1;
}

static void card_config_read_ini(const char* card_folder, const char* card_base, parse_card_config_t *ctx) {
    char path[MAX_CFG_PATH_LENGTH];
    int length = snprintf(path, sizeof(path), "MemoryCards/GC/%s/%s.ini", card_folder, card_base);
    if (length < 0 || (size_t)length >= sizeof(path))
        return;

    log(LOG_TRACE, "config_path=%s\n", path);
    int fd = sd_open(path, O_RDONLY);
    if (fd >= 0) {
        ini_parse_sd_file(fd, parse_card_configuration, ctx);
        sd_close(fd);
    }
}

void card_config_read_channel_name(const char* card_folder, const char* card_base, const char* channel_number, char* name, size_t name_max_len) {
    parse_card_config_t ctx = {
        .channel_number = channel_number,
        .channel_name = name,
        .channel_name_max_len = name_max_len,
    };
    card_config_read_ini(card_folder, card_base, &ctx);
}

uint8_t card_config_get_gc_cardsize(const char* card_folder, const char* card_base) {
    parse_card_config_t ctx = {0};
    card_config_read_ini(card_folder, card_base, &ctx);
    return ctx.card_size;
}

uint8_t card_config_get_max_channels(const char* card_folder, const char* card_base) {
    parse_card_config_t ctx = {.max_channels = settings_get_gc_maxchannels()};
    card_config_read_ini(card_folder, card_base, &ctx);
    return ctx.max_channels;
}

static bool read_image(uint8_t *buff, const char *path) {
    int fd = sd_open(path, O_RDONLY);
    if (fd < 0)
        return false;

    int bytes_read = sd_read(fd, buff, 1032);
    sd_close(fd);
    if (bytes_read != 1032)
        return false;

    log(LOG_TRACE, "Read image %s\n", path);
    return true;
}

bool card_config_read_image(uint8_t buff[1032], const char* card_folder, const char* card_base, int chan_idx) {
    char path[MAX_CFG_PATH_LENGTH];

    int length = snprintf(path, sizeof(path), "MemoryCards/GC/%s/%s-%i.bin", card_folder, card_base, chan_idx);
    if (length >= 0 && (size_t)length < sizeof(path) && read_image(buff, path))
        return true;

    length = snprintf(path, sizeof(path), "MemoryCards/GC/%s/%s.bin", card_folder, card_base);
    if (length >= 0 && (size_t)length < sizeof(path) && read_image(buff, path))
        return true;

    memset(buff, 0, 1032);
    return false;
}

void card_config_get_card_folder(const char* game_id, char* card_folder, size_t card_folder_max_len) {

    parse_custom_card_folder_t ctx = {
        .card_folder = card_folder,
        .card_folder_max_len = card_folder_max_len
    };
    memcpy(ctx.game_id, game_id, 15);

    int fd = sd_open(CUSTOM_CARDS_CONFIG_PATH, O_RDONLY);
    log(LOG_TRACE, "Looking for game_id=%s \n", game_id);

    if (fd >= 0) {
        ini_parse_sd_file(fd, parse_custom_card_folder, &ctx);
        sd_close(fd);
    }

    log(LOG_TRACE, "found card_folder=%s\n", card_folder);
}
