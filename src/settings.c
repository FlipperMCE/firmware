#include "settings.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "debug.h"
#include "gc_cardman.h"
#include "pico/multicore.h"
#include "sd.h"
#include "wear_leveling.h"

#include "ini.h"

/* NOTE: for any change to the layout/size of this structure (that gets shipped to users),
   ensure to increase the version magic below -- this will trigger setting reset on next boot */
typedef struct {
    char gc_last_folder_name[32];
    uint32_t version_magic;
    uint16_t gc_card;
    uint8_t last_state;
    uint8_t gc_channel;
    uint8_t gc_maxchannels; /* zero in older records means the default of 8 */
    uint8_t ini_dirty; /* pending INI fields; zero in older records */
    uint8_t gc_flags; // TODO: single bit options
    uint8_t sys_flags; // TODO: single bit options: whether gc or gc mode, etc
    uint8_t display_timeout; // display - auto off, in seconds, 0 - off
    uint8_t display_contrast; // display - contrast, 0-255
    uint8_t display_vcomh; // display - vcomh, valid values are 0x00, 0x20, 0x30 and 0x40
    uint8_t gc_cardsize;
} settings_t;

typedef struct {
    uint8_t gc_flags;
    uint8_t sys_flags;
    uint8_t gc_cardsize;
    uint8_t gc_maxchannels;
} serialized_settings_t;

#define SETTINGS_UPDATE_FIELD(field) settings_update_part(&settings.field, sizeof(settings.field))

#define SETTINGS_VERSION_MAGIC             (0xAACF0000)
#define SETTINGS_GC_FLAGS_CARD_RESTORE     (0b0000001)
#define SETTINGS_GC_FLAGS_GAME_ID          (0b0000010)
#define SETTINGS_GC_FLAGS_ENC              (0b0000100)  // Set for Japanese encoding
#define SETTINGS_SYS_FLAGS_FLIPPED_DISPLAY (0b0000010)
/* Bit 2 is reserved for compatibility with older flash records. */
#define SETTINGS_SYS_FLAGS_DIM_SHIFT       3u
#define SETTINGS_SYS_FLAGS_DIM_MASK        (3u << SETTINGS_SYS_FLAGS_DIM_SHIFT)
#define SETTINGS_SYS_FLAGS_TAP_CARD        (1u << 5)
#define SETTINGS_SYS_FLAGS_SDGECKO         (1u << 6) /* SDGecko Mode instead of memory card */
#define SETTINGS_SYS_FLAGS_USBGECKO        (1u << 7) /* USB Gecko Mode instead of memory card */
#define SETTINGS_SYS_FLAGS_START_MODE      (SETTINGS_SYS_FLAGS_SDGECKO | SETTINGS_SYS_FLAGS_USBGECKO)
#define SETTINGS_INI_DIRTY_FLIPPED          (1u << 3)
#define SETTINGS_INI_DIRTY_CARDSIZE         (1u << 4)
#define SETTINGS_INI_DIRTY_MAXCHANNELS      (1u << 5)

_Static_assert(sizeof(settings_t) == 48, "unexpected padding in the settings structure");

static settings_t settings;
/* settings_set_mode(): the mode to run, not saved */
static device_mode_t selected_mode;
static device_mode_t saved_mode(void);
/* Track locally changed INI fields until a successful write. */
static serialized_settings_t observed_settings;
static uint8_t dirty_gc_flags, dirty_sys_flags;
static bool dirty_cardsize, dirty_maxchannels;
static const char settings_path[] = "/.flippermce/settings.ini";
/* Existing records have zero in these bits, which selects the default. */
static const uint8_t display_dim_delays[] = {20, 0, 10, 60};

static void settings_update_part(void *settings_ptr, uint32_t sz);
static void settings_serialize(void);
static void settings_write_flash(void *settings_ptr, uint32_t sz);

static int parse_card_configuration(void *user, const char *section, const char *name, const char *value) {
    serialized_settings_t* _s = user;

    #define MATCH(s, n) strcmp(section, s) == 0 && strcmp(name, n) == 0
    #define DIFFERS(v, s) ((strcmp(v, "ON") == 0) != s)
    if (MATCH("GC", "CardRestore")
        && DIFFERS(value, ((_s->gc_flags & SETTINGS_GC_FLAGS_CARD_RESTORE) > 0))) {
        _s->gc_flags ^= SETTINGS_GC_FLAGS_CARD_RESTORE;
    } else if (MATCH("GC", "GameID")
        && DIFFERS(value, ((_s->gc_flags & SETTINGS_GC_FLAGS_GAME_ID) > 0))) {
        _s->gc_flags ^= SETTINGS_GC_FLAGS_GAME_ID;
    } else if (MATCH("GC", "Encoding")
        && (strcmp(value, "JAP") == 0) != ((_s->gc_flags & SETTINGS_GC_FLAGS_ENC) > 0)) {
        _s->gc_flags ^= SETTINGS_GC_FLAGS_ENC;
    } else if (MATCH("GC", "CardSize")) {
        int size = atoi(value);
        switch (size) {
            case 4:
            case 8:
            case 16:
            case 32:
            case 64:
                _s->gc_cardsize = (uint8_t)size;
                break;
            default:
                break;
        }
    } else if (MATCH("GC", "MaxChannels")) {
        long max_channels = strtol(value, NULL, 10);
        if (max_channels > 0)
            _s->gc_maxchannels = (uint8_t)(max_channels > UINT8_MAX ? UINT8_MAX : max_channels);
    } else if (MATCH("General", "FlippedScreen")
        && DIFFERS(value, ((_s->sys_flags & SETTINGS_SYS_FLAGS_FLIPPED_DISPLAY) > 0))) {
        _s->sys_flags ^= SETTINGS_SYS_FLAGS_FLIPPED_DISPLAY;
    }
    #undef MATCH
    return 1;
}

static serialized_settings_t settings_snapshot(void) {
    serialized_settings_t result = {settings.gc_flags, settings.sys_flags,
                                    settings.gc_cardsize, settings_get_gc_maxchannels()};
    return result;
}

static bool settings_dirty(void) {
    return dirty_gc_flags || dirty_sys_flags || dirty_cardsize || dirty_maxchannels;
}

static void settings_serialize(void) {
    if (!sd_is_mounted() || !settings_dirty())
        return;

    if (!sd_exists("/.flippermce/"))
        sd_mkdir("/.flippermce/");
    int fd = sd_open(settings_path, O_RDWR | O_CREAT | O_TRUNC);
    if (fd < 0)
        return;

    char text[256];
    int length = snprintf(text, sizeof(text),
        "[General]\nFlippedScreen=%s\n[GC]\nCardRestore=%s\nGameID=%s\n"
        "Encoding=%s\nCardSize=%u\nMaxChannels=%u\n",
        settings_get_display_flipped() ? "ON" : "OFF",
        settings_get_gc_card_restore() ? "ON" : "OFF",
        settings_get_gc_game_id() ? "ON" : "OFF",
        settings_get_gc_encoding() ? "JAP" : "WORLD",
        settings.gc_cardsize, settings_get_gc_maxchannels());
    bool ok = length > 0 && (size_t)length < sizeof(text) &&
              sd_write(fd, text, (size_t)length) == length;
    if (sd_close(fd) != 0)
        ok = false;
    if (ok) {
        dirty_gc_flags = dirty_sys_flags = 0;
        dirty_cardsize = dirty_maxchannels = false;
        if (settings.ini_dirty) {
            settings.ini_dirty = 0;
            settings_write_flash(&settings.ini_dirty, sizeof(settings.ini_dirty));
        }
    }
}

static void settings_reset(void) {
    memset(&settings, 0, sizeof(settings));
    settings.version_magic = SETTINGS_VERSION_MAGIC;
    settings.display_timeout = 0; // off
    settings.display_contrast = 255; // 100%
    settings.display_vcomh = 0x30; // 0.83 x VCC
    settings.gc_flags = SETTINGS_GC_FLAGS_GAME_ID | SETTINGS_GC_FLAGS_CARD_RESTORE;
    settings.gc_cardsize = 64;
    settings.last_state = GC_CM_STATE_NORMAL;
    if (wear_leveling_write(0, &settings, sizeof(settings)) == WEAR_LEVELING_FAILED)
        fatal("failed to reset settings");
}

void settings_load_sd(void) {
    sd_init(false);
    if (!sd_is_mounted())
        return;

    int fd = sd_open(settings_path, O_RDONLY);
    if (fd >= 0) {
        serialized_settings_t local = settings_snapshot();
        serialized_settings_t incoming = local;
        int result = ini_parse_sd_file(fd, parse_card_configuration, &incoming);
        int close_result = sd_close(fd);
        /* A malformed line (result > 0) only loses that line, as before */
        if (result < 0 || close_result != 0)
            return;
        incoming.gc_flags = (incoming.gc_flags & ~dirty_gc_flags) | (local.gc_flags & dirty_gc_flags);
        incoming.sys_flags = (incoming.sys_flags & ~dirty_sys_flags) | (local.sys_flags & dirty_sys_flags);
        if (dirty_cardsize) incoming.gc_cardsize = local.gc_cardsize;
        if (dirty_maxchannels) incoming.gc_maxchannels = local.gc_maxchannels;
        if (memcmp(&incoming, &local, sizeof(local)) != 0) {
            settings.gc_flags = incoming.gc_flags;
            settings.sys_flags = incoming.sys_flags;
            settings.gc_cardsize = incoming.gc_cardsize;
            settings.gc_maxchannels = incoming.gc_maxchannels;
            settings_write_flash(&settings, sizeof(settings));
        }
        observed_settings = settings_snapshot();
    } else if (!sd_exists(settings_path)) {
        /* Create a missing INI even if no field has changed yet. */
        dirty_cardsize = true;
    } else {
        return; /* Existing file could not be opened; leave pending changes intact. */
    }
    settings_serialize();
}

void settings_init(void) {
    printf("Settings - init\n");
    if (wear_leveling_init() == WEAR_LEVELING_FAILED) {
        printf("failed to init wear leveling, reset settings\n");
        settings_reset();

        if (wear_leveling_init() == WEAR_LEVELING_FAILED)
            fatal("cannot init eeprom emu");
    }

    wear_leveling_read(0, &settings, sizeof(settings));

    if (settings.version_magic != SETTINGS_VERSION_MAGIC) {
        printf("version magic mismatch, reset settings\n");
        settings_reset();
    }

    observed_settings = settings_snapshot();
    dirty_gc_flags = settings.ini_dirty & (SETTINGS_GC_FLAGS_CARD_RESTORE |
                     SETTINGS_GC_FLAGS_GAME_ID | SETTINGS_GC_FLAGS_ENC);
    dirty_sys_flags = (settings.ini_dirty & SETTINGS_INI_DIRTY_FLIPPED) ? SETTINGS_SYS_FLAGS_FLIPPED_DISPLAY : 0;
    dirty_cardsize = (settings.ini_dirty & SETTINGS_INI_DIRTY_CARDSIZE) != 0;
    dirty_maxchannels = (settings.ini_dirty & SETTINGS_INI_DIRTY_MAXCHANNELS) != 0;
    selected_mode = saved_mode();
    settings_load_sd();
}

static void settings_write_flash(void *settings_ptr, uint32_t sz) {
    bool lockout = multicore_lockout_victim_is_initialized(1);
    if (lockout)
        multicore_lockout_start_blocking();
    wear_leveling_write((uint32_t)((uint8_t*)settings_ptr - (uint8_t*)&settings), settings_ptr, sz);
    if (lockout)
        multicore_lockout_end_blocking();
}

static void settings_update_part(void *settings_ptr, uint32_t sz) {
    serialized_settings_t current = settings_snapshot();
    dirty_gc_flags |= (current.gc_flags ^ observed_settings.gc_flags) &
                      (SETTINGS_GC_FLAGS_CARD_RESTORE | SETTINGS_GC_FLAGS_GAME_ID | SETTINGS_GC_FLAGS_ENC);
    dirty_sys_flags |= (current.sys_flags ^ observed_settings.sys_flags) & SETTINGS_SYS_FLAGS_FLIPPED_DISPLAY;
    dirty_cardsize |= current.gc_cardsize != observed_settings.gc_cardsize;
    dirty_maxchannels |= current.gc_maxchannels != observed_settings.gc_maxchannels;
    observed_settings = current;
    uint8_t markers = dirty_gc_flags |
                      (dirty_sys_flags ? SETTINGS_INI_DIRTY_FLIPPED : 0) |
                      (dirty_cardsize ? SETTINGS_INI_DIRTY_CARDSIZE : 0) |
                      (dirty_maxchannels ? SETTINGS_INI_DIRTY_MAXCHANNELS : 0);
    if (markers != settings.ini_dirty) {
        settings.ini_dirty = markers;
        /* Persist the changed value and its pending marker together. */
        settings_write_flash(&settings, sizeof(settings));
    } else {
        settings_write_flash(settings_ptr, sz);
    }
    settings_serialize();
}


int settings_get_gc_card(void) {
    if (settings.gc_card < IDX_MIN)
        return IDX_MIN;
    return settings.gc_card;
}

int settings_get_gc_channel(void) {
    if (settings.gc_channel < CHAN_MIN)
        return CHAN_MIN;
    return settings.gc_channel;
}

void settings_get_gc_last_card(uint8_t *state, int *card, int *chan, char* folder_name) {
    if (state) *state = settings.last_state;
    if (card) *card = settings_get_gc_card();
    if (chan) *chan = settings_get_gc_channel();
    if ((folder_name) && (*state != (uint8_t)GC_CM_STATE_NORMAL))
        strlcpy(folder_name, settings.gc_last_folder_name, sizeof(settings.gc_last_folder_name));
    else
        memset(folder_name, 0, sizeof(settings.gc_last_folder_name));
}


uint8_t settings_get_gc_maxchannels(void) {
    return settings.gc_maxchannels ? settings.gc_maxchannels : 8;
}

uint8_t settings_get_gc_cardsize(void) {
    return settings.gc_cardsize;
}

void settings_set_gc_card(int card) {
    if (card != settings.gc_card) {
        settings.gc_card = (uint16_t)card;
        SETTINGS_UPDATE_FIELD(gc_card);
    }
}

void settings_set_gc_channel(int chan) {
    if (chan != settings.gc_channel) {
        settings.gc_channel = (uint8_t)chan;
        SETTINGS_UPDATE_FIELD(gc_channel);
    }
}

void settings_set_gc_last_card(uint8_t state, int card, int chan, char* folder_name) {
    settings.last_state = state;
    settings.gc_card = (uint16_t)card;
    settings.gc_channel = (uint8_t)chan;
    memset(settings.gc_last_folder_name, 0, sizeof(settings.gc_last_folder_name));
    strlcpy(settings.gc_last_folder_name, folder_name, sizeof(settings.gc_last_folder_name));
    SETTINGS_UPDATE_FIELD(last_state);
    SETTINGS_UPDATE_FIELD(gc_card);
    SETTINGS_UPDATE_FIELD(gc_channel);
    SETTINGS_UPDATE_FIELD(gc_last_folder_name);
}

void settings_set_gc_cardsize(uint8_t size) {
    if (size != settings.gc_cardsize) {
        settings.gc_cardsize = size;
        SETTINGS_UPDATE_FIELD(gc_cardsize);
    }
}

bool settings_get_gc_card_restore(void) {
    return (settings.gc_flags & SETTINGS_GC_FLAGS_CARD_RESTORE);
}

void settings_set_gc_card_restore(bool card_restore) {
    if (card_restore != settings_get_gc_card_restore())
        settings.gc_flags ^= SETTINGS_GC_FLAGS_CARD_RESTORE;
    SETTINGS_UPDATE_FIELD(gc_flags);
}

bool settings_get_gc_game_id(void) {
    return (settings.gc_flags & SETTINGS_GC_FLAGS_GAME_ID);
}

void settings_set_gc_game_id(bool enabled) {
    if (enabled != settings_get_gc_game_id())
        settings.gc_flags ^= SETTINGS_GC_FLAGS_GAME_ID;
    SETTINGS_UPDATE_FIELD(gc_flags);
}

bool settings_get_gc_encoding(void) {
    return (settings.gc_flags & SETTINGS_GC_FLAGS_ENC);
}

void settings_set_gc_encoding(bool enabled) {
    if (enabled != settings_get_gc_encoding())
        settings.gc_flags ^= SETTINGS_GC_FLAGS_ENC;
    SETTINGS_UPDATE_FIELD(gc_flags);
}

uint8_t settings_get_display_timeout() {
    return settings.display_timeout;
}

uint8_t settings_get_display_dim_timeout(void) {
    unsigned index = (settings.sys_flags & SETTINGS_SYS_FLAGS_DIM_MASK) >> SETTINGS_SYS_FLAGS_DIM_SHIFT;
    return display_dim_delays[index];
}

uint8_t settings_get_display_contrast() {
    return settings.display_contrast;
}

uint8_t settings_get_display_vcomh() {
    return settings.display_vcomh;
}

bool settings_get_display_flipped() {
    return (settings.sys_flags & SETTINGS_SYS_FLAGS_FLIPPED_DISPLAY);
}

static device_mode_t saved_mode(void) {
    switch (settings.sys_flags & SETTINGS_SYS_FLAGS_START_MODE) {
        case SETTINGS_SYS_FLAGS_SDGECKO: return DEVICE_MODE_SDGECKO;
        case SETTINGS_SYS_FLAGS_USBGECKO: return DEVICE_MODE_USBGECKO;
        case SETTINGS_SYS_FLAGS_START_MODE: return DEVICE_MODE_USBGECKO_FTDI; /* both bits */
        default: return DEVICE_MODE_MC;
    }
}

device_mode_t settings_get_mode(bool current) {
    return current ? selected_mode : saved_mode();
}

void settings_set_mode(device_mode_t mode) {
    selected_mode = mode;
}

void settings_save_mode(void) {
    const device_mode_t mode = selected_mode;
    uint8_t flags = 0;
    if (mode == DEVICE_MODE_SDGECKO)
        flags = SETTINGS_SYS_FLAGS_SDGECKO;
    else if (mode == DEVICE_MODE_USBGECKO)
        flags = SETTINGS_SYS_FLAGS_USBGECKO;
    else if (mode == DEVICE_MODE_USBGECKO_FTDI)
        flags = SETTINGS_SYS_FLAGS_START_MODE;
    if ((settings.sys_flags & SETTINGS_SYS_FLAGS_START_MODE) != flags) {
        settings.sys_flags = (uint8_t)((settings.sys_flags & ~SETTINGS_SYS_FLAGS_START_MODE) | flags);
        SETTINGS_UPDATE_FIELD(sys_flags);
    }
}

bool settings_get_tap_switches_card(void) {
    return (settings.sys_flags & SETTINGS_SYS_FLAGS_TAP_CARD) != 0;
}

void settings_set_display_timeout(uint8_t display_timeout) {
    settings.display_timeout = display_timeout;
    SETTINGS_UPDATE_FIELD(display_timeout);
}

void settings_set_display_dim_timeout(uint8_t timeout) {
    if (timeout == settings_get_display_dim_timeout())
        return;

    for (unsigned index = 0; index < sizeof(display_dim_delays); ++index) {
        if (display_dim_delays[index] == timeout) {
            unsigned flags = settings.sys_flags & ~SETTINGS_SYS_FLAGS_DIM_MASK;
            settings.sys_flags = (uint8_t)(flags | (index << SETTINGS_SYS_FLAGS_DIM_SHIFT));
            SETTINGS_UPDATE_FIELD(sys_flags);
            return;
        }
    }
}

void settings_set_display_contrast(uint8_t display_contrast) {
    settings.display_contrast = display_contrast;
    SETTINGS_UPDATE_FIELD(display_contrast);
}

void settings_set_display_vcomh(uint8_t display_vcomh) {
    settings.display_vcomh = display_vcomh;
    SETTINGS_UPDATE_FIELD(display_vcomh);
}

void settings_set_display_flipped(bool flipped) {
    if (flipped != settings_get_display_flipped())
        settings.sys_flags ^= SETTINGS_SYS_FLAGS_FLIPPED_DISPLAY;
    SETTINGS_UPDATE_FIELD(sys_flags);
}

void settings_set_tap_switches_card(bool switches_card) {
    if (switches_card != settings_get_tap_switches_card()) {
        settings.sys_flags ^= SETTINGS_SYS_FLAGS_TAP_CARD;
        SETTINGS_UPDATE_FIELD(sys_flags);
    }
}
