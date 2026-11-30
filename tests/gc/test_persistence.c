#include <stdio.h>
#include <string.h>

#include "rp2040_mock.h"
#include "../../ext/ESP8266SdFatWrapper/include/sd.h"
#include "../../src/settings.h"

static struct {
    uint32_t timerawh, timerawl;
} timer_registers;
#define timer_hw (&timer_registers)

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
void gui_activate_sd_mode(void);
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

bool gc_memory_card_exit(void) {
    assert(worker_running);
    worker_running = false;
    return true;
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
void gui_activate_sd_mode(void) {}
bool settings_get_gc_game_id(void) { return true; }

bool try_set_named_card_folder(const char *home, int idx, char *name, size_t size) {
    (void)home;
    (void)idx;
    (void)name;
    (void)size;
    return false;
}

uint8_t card_config_get_max_channels(const char *folder, const char *base) {
    assert(strcmp(folder, base) == 0);
    return strcmp(folder, "Card2") == 0 ? 4 : 8;
}

void card_config_get_card_folder(const char *id, char *folder, size_t size) {
    (void)id;
    assert(size > 0);
    folder[0] = '\0';
}

void game_db_update_game(const char *id) { (void)id; }
void game_db_get_current_id(const char **id, const char **region) { *id = *region = NULL; }
void game_db_get_current_name(char *name, size_t size) { assert(size > 0); name[0] = '\0'; }
void game_db_set_game_name(const char *name) { (void)name; }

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

static void test_normal_switch(void) {
    open_old_image();
    assert(!gc_cardman_set_idx(2, 5));
    assert(gc_cardman_get_idx() == 1 && gc_cardman_get_channel() == 1);
    assert(gc_cardman_set_idx(2, 4));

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

    closed = image_available = true;
    try_switch();
    assert(card_switches == 1 && image_reopens == 3 && closes == 2);
}

static void test_raw_handoff(void) {
    open_old_image();
    unmounted = false;
    assert(!gc_cardman_set_sd_mode(true));
    assert(gc_cardman_is_idle() && gc_cardman_is_accessible() && mounted && gc_cardman_fd == 3);
    assert(strcmp(open_path, old_image) == 0);
    assert(gc_cardman_is_segment_available(17));

    unmounted = true;
    assert(gc_cardman_set_sd_mode(true));
    assert(gc_cardman_is_sd_mode() && !mounted && !gc_cardman_is_accessible());

    remounted = false;
    assert(!gc_cardman_set_sd_mode(false));
    assert(gc_cardman_is_sd_mode() && !mounted && !gc_cardman_is_accessible());

    remounted = true;
    assert(gc_cardman_set_sd_mode(false));
    assert(gc_cardman_is_idle() && mounted && gc_cardman_needs_update());
    assert(!gc_cardman_is_accessible());
}

int main(void) {
    test_normal_switch();
    test_raw_handoff();
    puts("GameCube card persistence tests passed");
}
