#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "card_config.h"
#include "sd.h"
#include "settings.h"
#include "wear_leveling.h"

static uint8_t flash[48];
static bool core1_resident;
static bool locked;
static unsigned lockouts;
static bool mounted = true, fail_write, fail_open;

bool multicore_lockout_victim_is_initialized(unsigned core) {
    assert(core == 1);
    return core1_resident;
}

void multicore_lockout_start_blocking(void) {
    assert(core1_resident && !locked);
    locked = true;
    ++lockouts;
}

void multicore_lockout_end_blocking(void) {
    assert(locked);
    locked = false;
}

wear_leveling_status_t wear_leveling_init(void) { return WEAR_LEVELING_SUCCESS; }

wear_leveling_status_t wear_leveling_read(uint32_t address, void *data, size_t size) {
    assert(address + size <= sizeof(flash));
    memcpy(data, flash + address, size);
    return WEAR_LEVELING_SUCCESS;
}

wear_leveling_status_t wear_leveling_write(uint32_t address, const void *data, size_t size) {
    assert(address + size <= sizeof(flash) && locked == core1_resident);
    memcpy(flash + address, data, size);
    return WEAR_LEVELING_SUCCESS;
}

void fatal(const char *format, ...) {
    fprintf(stderr, "%s\n", format);
    abort();
}

static const char *sd_path(const char *path) { return path + (*path == '/'); }

void sd_init(bool reinit) { assert(!reinit); }
bool sd_is_mounted(void) { return mounted; }
int sd_open(const char *path, int flags) {
    assert(!locked && mounted);
    if (fail_open && (flags & O_CREAT)) return -1;
    return open(sd_path(path), flags, 0600);
}
int sd_close(int fd) { return close(fd); }
int sd_read(int fd, void *data, size_t size) { return (int)read(fd, data, size); }
int sd_write(int fd, void *data, size_t size) { assert(mounted); return fail_write ? -1 : (int)write(fd, data, size); }
int sd_exists(const char *path) { assert(mounted); return access(sd_path(path), F_OK) == 0; }
int sd_mkdir(const char *path) { assert(mounted); return mkdir(sd_path(path), 0700); }

#if !defined(__APPLE__)
size_t strlcpy(char *dest, const char *src, size_t size) {
    size_t length = strlen(src);
    if (size) {
        size_t copy = length < size ? length : size - 1;
        memcpy(dest, src, copy);
        dest[copy] = '\0';
    }
    return length;
}
#endif

static void expect_encoding(const char *encoding) {
    FILE *file = fopen(".flippermce/settings.ini", "r");
    char text[256] = {0};
    assert(file && fread(text, 1, sizeof(text) - 1, file) > 0);
    fclose(file);
    assert(strstr(text, encoding));
}

static void test_settings(void) {
    settings_init();
    assert(!settings_get_gc_encoding());
    assert(settings_get_gc_maxchannels() == 8);
    expect_encoding("Encoding=WORLD\n");
    expect_encoding("MaxChannels=8\n");

    settings_set_gc_encoding(true);
    expect_encoding("Encoding=JAP\n");
    settings_set_gc_game_id(false);
    expect_encoding("Encoding=JAP\n");
    settings_init();
    assert(settings_get_gc_encoding() && !settings_get_gc_game_id());

    settings_set_gc_encoding(false);
    expect_encoding("Encoding=WORLD\n");
    settings_init();
    assert(!settings_get_gc_encoding());

    /* The start mode is kept in two system flag bits, next to the others */
    assert(settings_get_mode(false) == DEVICE_MODE_MC && settings_get_mode(true) == DEVICE_MODE_MC);
    settings_set_tap_switches_card(true);
    /* Selected only: saved by the mode once it starts */
    settings_set_mode(DEVICE_MODE_USBGECKO);
    assert(settings_get_mode(true) == DEVICE_MODE_USBGECKO && settings_get_mode(false) == DEVICE_MODE_MC);
    settings_save_mode();
    settings_init();
    assert(settings_get_mode(false) == DEVICE_MODE_USBGECKO && settings_get_tap_switches_card());
    assert(settings_get_mode(true) == DEVICE_MODE_USBGECKO); /* starts in it */
    settings_set_mode(DEVICE_MODE_SDGECKO);
    settings_save_mode();
    settings_init();
    assert(settings_get_mode(false) == DEVICE_MODE_SDGECKO && settings_get_tap_switches_card());
    settings_set_mode(DEVICE_MODE_USBGECKO_FTDI); /* both bits */
    settings_save_mode();
    settings_init();
    assert(settings_get_mode(false) == DEVICE_MODE_USBGECKO_FTDI && settings_get_tap_switches_card());
    settings_set_mode(DEVICE_MODE_USB_STORAGE); /* not a start mode */
    settings_save_mode();
    settings_init();
    assert(settings_get_mode(false) == DEVICE_MODE_MC && settings_get_tap_switches_card());
    settings_set_tap_switches_card(false);
    core1_resident = true;

    FILE *file = fopen(".flippermce/settings.ini", "w");
    assert(file);
    fputs("[GC]\nGameID=ON\nEncoding=JAP\n", file);
    fclose(file);
    settings_load_sd();
    assert(settings_get_gc_encoding() && settings_get_gc_game_id());
    assert(lockouts == 1 && !locked);
    settings_load_sd();
    assert(lockouts == 1);
    settings_set_gc_encoding(false);
    expect_encoding("Encoding=WORLD\n");
    /* The change with its pending marker, then the marker cleared once on the SD */
    assert(lockouts == 3 && !locked);
}

static void test_handoff(void) {
    /* Local changes while the console owns the card must never touch SD. */
    mounted = false;
    settings_set_gc_encoding(true);
    settings_set_display_flipped(true);
    settings_set_display_contrast(42); /* flash-only setting */
    settings_init(); /* reboot while the filesystem remains unavailable */
    assert(settings_get_gc_encoding() && settings_get_display_flipped());
    FILE *file = fopen(".flippermce/settings.ini", "w");
    assert(file);
    fputs("[General]\nFlippedScreen=OFF\n[GC]\nEncoding=WORLD\nGameID=OFF\nMaxChannels=12\n", file);
    fclose(file);
    mounted = true;
    settings_load_sd();
    assert(settings_get_gc_encoding() && settings_get_display_flipped());
    assert(!settings_get_gc_game_id() && settings_get_gc_maxchannels() == 12);
    expect_encoding("Encoding=JAP\n");
    expect_encoding("MaxChannels=12\n");

    /* A failed open leaves the changes pending across the next handoff. */
    fail_open = true;
    settings_set_gc_encoding(false);
    fail_open = false;
    mounted = false;
    file = fopen(".flippermce/settings.ini", "w");
    assert(file);
    fputs("[GC]\nEncoding=JAP\nGameID=ON\n", file);
    fclose(file);
    mounted = true;
    settings_load_sd();
    assert(!settings_get_gc_encoding() && settings_get_gc_game_id());
    expect_encoding("Encoding=WORLD\n");

    /* A short/failed write must remain pending and be retried. */
    fail_write = true;
    settings_set_gc_encoding(true);
    fail_write = false;
    settings_set_display_contrast(43);
    expect_encoding("Encoding=JAP\n");
}

static void load_channel_limit(const char *value) {
    FILE *file = fopen(".flippermce/settings.ini", "w");
    assert(file);
    fprintf(file, "[GC]\nMaxChannels=%s\n", value);
    fclose(file);
    settings_load_sd();
}

static void test_channel_limit(void) {
    load_channel_limit("1");
    assert(settings_get_gc_maxchannels() == 1);
    assert(card_config_get_max_channels("missing", "missing") == 1);
    settings_init();
    assert(settings_get_gc_maxchannels() == 1);
    settings_set_gc_game_id(!settings_get_gc_game_id());
    expect_encoding("MaxChannels=1\n");

    load_channel_limit("0");
    assert(settings_get_gc_maxchannels() == 1);
    load_channel_limit("-1");
    assert(settings_get_gc_maxchannels() == 1);
    load_channel_limit("999");
    assert(settings_get_gc_maxchannels() == 255);
    load_channel_limit("3");
    assert(settings_get_gc_maxchannels() == 3);
}

/* A malformed line, e.g. a user's note, loses only that line */
static void test_malformed_line(void) {
    FILE *file = fopen(".flippermce/settings.ini", "w");
    assert(file);
    fputs("[GC]\nEncoding=WORLD\n", file);
    fclose(file);
    settings_load_sd();
    assert(!settings_get_gc_encoding());
    file = fopen(".flippermce/settings.ini", "w");
    assert(file);
    fputs("[GC]\n// my settings\nEncoding=JAP\nMaxChannels=5\n", file);
    fclose(file);
    settings_load_sd();
    assert(settings_get_gc_encoding() && settings_get_gc_maxchannels() == 5);
}

static void write_image(const char *path, uint8_t value, size_t size) {
    FILE *file = fopen(path, "wb");
    assert(file);
    for (size_t i = 0; i < size; ++i)
        assert(fputc(value, file) != EOF);
    fclose(file);
}

static void expect_image(const uint8_t *image, uint8_t value) {
    for (size_t i = 0; i < 1032; ++i)
        assert(image[i] == value);
}

static void test_card_config(void) {
    const char folder[] = "1234567890123456789012345678901";
    char dir[64], path[128], channel_path[128];
    assert(sd_mkdir("MemoryCards") == 0);
    assert(sd_mkdir("MemoryCards/GC") == 0);
    snprintf(dir, sizeof(dir), "MemoryCards/GC/%s", folder);
    assert(sd_mkdir(dir) == 0);
    snprintf(path, sizeof(path), "%s/%s.ini", dir, folder);
    FILE *file = fopen(path, "w");
    assert(file);
    fprintf(file, "[ChannelName]\n1=%0127d\n[Settings]\nCardSize=16\nMaxChannels=12\n", 0);
    fclose(file);
    assert(card_config_get_gc_cardsize(folder, folder) == 16);
    assert(card_config_get_max_channels(folder, folder) == 12);
    file = fopen(path, "w");
    assert(file);
    fputs("[ChannelName]\n1=", file);
    fprintf(file, "%0127d\n[Settings]\nCardSize=16\nMaxChannels=256\n", 0);
    fclose(file);
    assert(card_config_get_max_channels(folder, folder) == 255); /* capped, as in settings.ini */

    char title[127] = {0};
    card_config_read_channel_name(folder, folder, "1", title, sizeof(title));
    assert(strlen(title) == sizeof(title) - 1);
    assert(title[0] == '0');
    card_config_read_channel_name(folder, folder, "1", NULL, 0);

    snprintf(path, sizeof(path), "%s/%s.bin", dir, folder);
    snprintf(channel_path, sizeof(channel_path), "%s/%s-255.bin", dir, folder);
    uint8_t image[1032];
    write_image(path, 0x45, sizeof(image));
    write_image(channel_path, 0x78, sizeof(image));
    assert(card_config_read_image(image, folder, folder, 255));
    expect_image(image, 0x78);

    write_image(channel_path, 0x78, 10);
    assert(card_config_read_image(image, folder, folder, 255));
    expect_image(image, 0x45);

    write_image(path, 0x45, 1031);
    assert(!card_config_read_image(image, folder, folder, 255));
    expect_image(image, 0);
}

int main(void) {
    test_settings();
    test_handoff();
    test_channel_limit();
    test_malformed_line();
    test_card_config();
    puts("Settings and card configuration tests passed");
    return 0;
}
