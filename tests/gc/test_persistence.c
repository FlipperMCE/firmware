#include <stdio.h>
#include <string.h>

#include "rp2040_mock.h"
#include "../../ext/ESP8266SdFatWrapper/include/sd.h"
#include "../../src/settings.h"


typedef int spin_lock_t;
static void spin_lock_unsafe_blocking(spin_lock_t *lock) { (void)lock; }
static void spin_unlock_unsafe(spin_lock_t *lock) { (void)lock; }
#undef gc_dirty_init
#undef gc_dirty_task
#ifdef strlcpy
#undef strlcpy
#endif
static size_t test_strlcpy(char *dest, const char *src, size_t size) {
    size_t length = strlen(src);
    if (size) {
        size_t copied = length < size ? length : size - 1;
        memcpy(dest, src, copied);
        dest[copied] = '\0';
    }
    return length;
}
#define strlcpy test_strlcpy
bool input_is_any_down(void);
void gui_request_refresh(void);
void gc_open_card(void);
#include "../../src/gc/gc_cardman.c"
#include "../../src/gc/mmceman/gc_mmceman.c"

static const char old_image[] = "MemoryCards/GC/Card1/Card1-1.raw";
static uint64_t now = 1;
static bool worker_running = true, mounted = true;
static bool drained = true, synced = true, closed = true, unmounted = true, remounted = true;
static bool image_available = true;
static unsigned flushes, syncs, closes, image_reopens, card_switches;
spin_lock_t *gc_dirty_spin_lock;
volatile uint32_t gc_dirty_lockout;
int gc_dirty_activity;

static uint64_t time_us_64(void) { return now; }

/* Small in-memory image that rejects seeks past EOF, like SdFat. */
static uint8_t test_image[3 * SEGMENT_SIZE];
static uint32_t test_position, test_size;
static unsigned test_seeks;

int sd_seek(int fd, int32_t offset, int whence) {
    assert(fd == 3 && whence == SEEK_SET && offset >= 0);
    ++test_seeks;
    if ((uint32_t)offset > test_size)
        return -1;
    test_position = (uint32_t)offset;
    return 0;
}
int sd_read(int fd, void *buffer, size_t count) {
    assert(fd == 3 && test_position + count <= test_size);
    memcpy(buffer, test_image + test_position, count);
    test_position += count;
    return (int)count;
}
int sd_write(int fd, void *buffer, size_t count) {
    assert(fd == 3 && test_position + count <= sizeof(test_image));
    memcpy(test_image + test_position, buffer, count);
    test_position += count;
    if (test_size < test_position)
        test_size = test_position;
    return (int)count;
}
void sd_flush(int fd) { assert(fd == 3); }
void psram_wait_for_dma(void) {}
void psram_read_dma(uint32_t addr, void *buf, size_t size, void (*cb)(void)) {
    assert(size == SEGMENT_SIZE && !cb);
    memset(buf, (int)(addr / SEGMENT_SIZE + 1), size);
}
void psram_write_dma(uint32_t addr, void *buf, size_t size, void (*cb)(void)) {
    (void)addr; (void)buf; (void)size; (void)cb;
}

/* worker_running: the card is on the bus */
void gc_memory_card_exit(void) {
    assert(worker_running);
    worker_running = false;
}

void gc_memory_card_enter(void) {
    assert(!worker_running && mounted);
    worker_running = true;
}

bool gc_mc_data_interface_flush(void) {
    assert(mounted && gc_cardman_fd == 3);
    ++flushes;
    return drained;
}

bool gc_mc_data_interface_write_occured(void) { return false; }

bool sd_sync_cache(void) {
    assert(mounted && gc_cardman_fd == 3);
    ++syncs;
    return synced;
}

int sd_close(int fd) {
    assert(mounted && fd == 3);
    ++closes;
    /* SdFat closes the handle even if the sync inside close fails. */
    return closed ? 0 : 1;
}

int sd_open(const char *path, int flags) {
    assert(mounted && flags == O_RDWR && strcmp(path, old_image) == 0);
    ++image_reopens;
    return image_available ? 3 : -1;
}

bool sd_unmount_checked(void) {
    assert(mounted && gc_cardman_fd == -1);
    if (unmounted)
        mounted = false;
    return unmounted;
}

bool sd_sync_device(void) {
    assert(!mounted && gc_cardman_fd == -1);
    return true;
}

bool sd_remount(void) {
    assert(!mounted && gc_cardman_fd == -1);
    mounted = remounted;
    return mounted;
}

void gc_open_card(void) {
    assert(!worker_running && mounted && gc_cardman_fd == -1 && !open_path[0]);
    assert(gc_cardman_get_idx() == 2 && gc_cardman_get_channel() == 4);
    ++card_switches;
}

bool input_is_any_down(void) { return false; }
void gui_request_refresh(void) {}
void gc_mmceman_block_reset_status(void) {}
volatile bool gc_mmceman_block_exclusive;
bool settings_get_gc_game_id(void) { return true; }
bool settings_get_gc_card_restore(void) { return true; }
void settings_get_gc_last_card(uint8_t *state, int *card, int *chan, char *folder) {
    *state = GC_CM_STATE_NAMED;
    *card = 1;
    *chan = 4;
    strcpy(folder, "Single");
}
void game_db_extract_game_id(const char *id, char *out) { (void)id; out[0] = '\0'; }

bool try_set_named_card_folder(const char *home, int idx, char *name, size_t size) {
    (void)home;
    (void)idx;
    (void)name;
    (void)size;
    return false;
}

uint8_t card_config_get_max_channels(const char *folder, const char *base) {
    assert(strcmp(folder, base) == 0);
    return strcmp(folder, "Single") == 0 ? 1 : strcmp(folder, "Card2") == 0 ? 4 : 8;
}

void card_config_get_card_folder(const char *id, char *folder, size_t size) {
    (void)id;
    assert(size > 0);
    folder[0] = '\0';
}

void game_db_update_game(const char *id) { (void)id; }
void game_db_get_current_id(const char **id, const char **region) { *id = *region = NULL; }
static const char *current_title = "";
void game_db_get_current_name(char *name, size_t size) { snprintf(name, size, "%s", current_title); }
void game_db_set_game_name(const char *name) { current_title = name; }

static void open_old_image(void) {
    gc_cardman_fd = 3;
    strcpy(open_path, old_image);
    strcpy(folder_name, "Card1");
    card_idx = card_chan = 1;
    cardman_state = GC_CM_STATE_NORMAL;
    cardman_operation = CARDMAN_IDLE;
    gc_cardman_mark_segment_available(17);
}

static void try_switch(void) {
    now += 500001;
    gc_mmceman_task();
    assert(worker_running && mounted);
}

static void assert_old_image(void) {
    assert(card_switches == 0 && gc_cardman_needs_update());
    assert(gc_cardman_is_accessible() && gc_cardman_is_segment_available(17));
    assert(strcmp(open_path, old_image) == 0);
}

static void test_create_image_offsets(void) {
    memset(test_image, 0, sizeof(test_image));
    test_position = test_size = test_seeks = 0;
    gc_cardman_fd = 3;
    card_size = sizeof(test_image);
    cardman_segments_done = 0;
    cardman_operation = CARDMAN_CREATE;
    cardman_cb = NULL;
    gc_cardman_continue();
    assert(cardman_operation == CARDMAN_IDLE);
    assert(test_size == sizeof(test_image) && test_seeks == 3);
    for (size_t i = 0; i < sizeof(test_image); ++i)
        assert(test_image[i] == i / SEGMENT_SIZE + 1);
}

static void test_channel_switches(void) {
    set_default_card();
    assert(strcmp(folder_name, "Single") == 0 && card_chan == 1);
    strcpy(folder_name, "Single");
    card_chan = 1;
    needs_update = false;
    gc_cardman_next_channel();
    assert(card_chan == 1 && !needs_update);
    gc_cardman_prev_channel();
    assert(card_chan == 1 && !needs_update);

    needs_update = true;
    gc_cardman_next_channel();
    gc_cardman_prev_channel();
    assert(card_chan == 1 && needs_update);

    strcpy(folder_name, "Card2");
    needs_update = false;
    gc_cardman_prev_channel();
    assert(card_chan == 4 && needs_update);
    needs_update = false;
    gc_cardman_next_channel();
    assert(card_chan == 1 && needs_update);
    needs_update = false;
    gc_cardman_next_channel();
    assert(card_chan == 2 && needs_update);

    /* MaxChannels lowered on the microSD while on a higher channel */
    card_chan = 8;
    gc_cardman_prev_channel();
    assert(card_chan == 4);
    card_chan = 8;
    gc_cardman_next_channel();
    assert(card_chan == 1);
    needs_update = false;
}

static void test_normal_switch(void) {
    open_old_image();
    assert(!gc_cardman_set_idx(2, 5));
    assert(gc_cardman_get_idx() == 1 && gc_cardman_get_channel() == 1);
    assert(gc_cardman_set_idx(2, 4));

    /* Not before the console's access mode request is answered (gc.c) */
    mmceman_cmd = MMCEMAN_CMDS_SET_ACCESS_MODE;
    now += 500001;
    gc_mmceman_task();
    assert(worker_running && flushes == 0 && closes == 0);
    assert_old_image();
    mmceman_cmd = 0;

    drained = false;
    try_switch();
    assert_old_image();
    assert(gc_cardman_fd == 3 && flushes == 1 && syncs == 0 && closes == 0);

    drained = true;
    synced = false;
    try_switch();
    assert_old_image();
    assert(gc_cardman_fd == 3 && flushes == 2 && syncs == 1 && closes == 0);

    synced = true;
    closed = false;
    image_available = false;
    try_switch();
    assert_old_image();
    assert(gc_cardman_fd == -1 && syncs == 2 && closes == 1 && image_reopens == 1);
    try_switch();
    assert_old_image();
    assert(gc_cardman_fd == -1 && closes == 1 && image_reopens == 2);

    /* Closed, then off the bus for a while before the next card opens */
    closed = image_available = true;
    now += 500001;
    gc_mmceman_task();
    assert(!worker_running && card_switches == 0 && image_reopens == 3 && closes == 2);
    now += 499999;
    gc_mmceman_task();
    assert(!worker_running && card_switches == 0);
    try_switch();
    assert(card_switches == 1 && image_reopens == 3 && closes == 2);
}

/* MMCE exclusive mode: the image is closed while the console owns the
 * microSD, and reloaded when it gives it back */
static void test_exclusive_handoff(void) {
    open_old_image();
    assert(gc_cardman_close());
    assert(gc_cardman_fd == -1 && gc_cardman_close());
    gc_cardman_request_reload();
    assert(gc_cardman_needs_update());
}

int main(void) {
    assert(gc_mmceman_set_gameid((const uint8_t *)"NEWE010000"));
    assert(gc_mmceman_set_gamename((const uint8_t *)"Loader title"));
    assert(mmceman_cmd == MMCEMAN_CMDS_SET_GAMEID);
    gc_mmceman_task();
    assert(!mmceman_cmd && !strcmp(current_title, "Loader title"));
    current_title = "Database title";
    assert(gc_mmceman_set_gamename((const uint8_t *)"Another title"));
    gc_mmceman_task();
    assert(!strcmp(current_title, "Database title"));
    test_create_image_offsets();
    test_channel_switches();
    test_normal_switch();
    test_exclusive_handoff();
    puts("GameCube card persistence tests passed");
}
