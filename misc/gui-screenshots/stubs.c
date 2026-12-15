/* Host stand-ins for the hardware, storage and card manager APIs the GUI calls. */
#include <stdio.h>
#include <string.h>

#include "sim.h"
#include "gc/gc_cardman.h"
#include "gc/sdgecko/sdgecko.h"
#include "gc/mmceman/gc_mmceman_block_commands.h"
#include "gc/usbgecko/usbgecko.h"
#include "main.h"
#include "input.h"
#include "sd.h"

sim_state_t sim;
uint64_t sim_clock_us;
uint8_t sim_fb[64][128];

uint64_t time_us_64(void) { return sim_clock_us; }

/* Display */
int oled_init(void) { return 1; }
void oled_clear(void) { memset(sim_fb, 0, sizeof(sim_fb)); }
void oled_write_pixels(int x, int y, int w, int h, const uint8_t *pixels) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i)
            sim_fb[y + j][x + i] = pixels[j * w + i] ? 1 : 0;
}
void oled_show(void) {}
void oled_flip(bool flip) { (void)flip; }
bool oled_is_powered_on(void) { return true; }
void oled_set_contrast(uint8_t v) { (void)v; }
void oled_update_last_action_time(void) {}

/* Buttons: one queued key per read, then a release. */
static int key_queue[16], key_head, key_tail;
void sim_push_key(int key) { key_queue[key_tail++ % 16] = key; }
int input_get_pressed(void) { return key_head == key_tail ? 0 : key_queue[key_head++ % 16]; }
void input_flush(void) {}
void input_flip(void) {}
void input_update_display(lv_obj_t *line) { lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN); }
void input_wait_button_release(void) {}

/* Settings */
uint8_t settings_get_gc_cardsize(void) { return sim.cardsize; }
void settings_set_gc_cardsize(uint8_t size) { sim.cardsize = size; }
bool settings_get_gc_card_restore(void) { return sim.card_restore; }
void settings_set_gc_card_restore(bool v) { sim.card_restore = v; }
bool settings_get_gc_game_id(void) { return sim.game_id; }
void settings_set_gc_game_id(bool v) { sim.game_id = v; }
bool settings_get_gc_encoding(void) { return sim.encoding; }
void settings_set_gc_encoding(bool v) { sim.encoding = v; }
device_mode_t settings_get_mode(bool current) { (void)current; return (device_mode_t)sim.mode; }
bool settings_get_tap_switches_card(void) { return sim.tap_switches_card; }
void settings_set_tap_switches_card(bool v) { sim.tap_switches_card = v; }
uint8_t settings_get_display_contrast(void) { return sim.contrast; }
void settings_set_display_contrast(uint8_t v) { sim.contrast = v; }
uint8_t settings_get_display_timeout(void) { return sim.display_timeout; }
void settings_set_display_timeout(uint8_t v) { sim.display_timeout = v; }
uint8_t settings_get_display_dim_timeout(void) { return sim.dim_timeout; }
void settings_set_display_dim_timeout(uint8_t v) { sim.dim_timeout = v; }
bool settings_get_display_flipped(void) { return sim.flipped; }
void settings_set_display_flipped(bool v) { sim.flipped = v; }

/* Card manager */
uint32_t gc_cardman_get_card_size(void) { return sim.card_size; }
int gc_cardman_get_card_enc(void) { return sim.card_enc; }
int gc_cardman_get_idx(void) { return sim.card_idx; }
int gc_cardman_get_channel(void) { return sim.channel; }
const char *gc_cardman_get_folder_name(void) { return sim.folder; }
gc_cardman_state_t gc_cardman_get_state(void) { return (gc_cardman_state_t)sim.card_state; }
char *gc_cardman_get_progress_text(void) { static char t[] = "Rd 1843.20 kB/s"; return t; }
void gc_cardman_set_progress_cb(cardman_cb_t func) { (void)func; }
bool gc_mc_data_interface_write_occured(void) { return false; }
bool gc_mmceman_storage_idle(void) { return true; }
void gc_mmceman_next_ch(bool d) { (void)d; }
void gc_mmceman_prev_ch(bool d) { (void)d; }
void gc_mmceman_next_idx(bool d) { (void)d; }
void gc_mmceman_prev_idx(bool d) { (void)d; }

/* SD Gecko */
void sdgecko_get_status(sdgecko_status_t *status) {
    *status = (sdgecko_status_t){sim.sd_sectors, sim.sd_read, sim.sd_written, sim.sd_write_errors};
}
uint32_t sd_sector_count(void) { return sim.sd_sectors; }

/* MMCE exclusive mode */
void gc_mmceman_block_get_status(gc_mmceman_block_status_t *status) {
    *status = (gc_mmceman_block_status_t){sim.mmce_read, sim.mmce_written, sim.mmce_errors};
}

device_mode_t main_mode_running(void) { return (device_mode_t)sim.mode; }
bool main_mode_request(device_mode_t mode) { (void)mode; return true; }
bool gecko_mode_running(void) { return sim.mode != DEVICE_MODE_MC; }

/* USB Gecko */
void usbgecko_get_status(usbgecko_status_t *status) {
    *status = (usbgecko_status_t){sim.gecko_from_gc, sim.gecko_to_gc};
}
bool usb_gecko_connected(void) { return sim.gecko_port_open; }
uint32_t usb_gecko_backlog(void) { return sim.gecko_backlog; }


/* Names and images */
void card_config_read_channel_name(const char *folder, const char *base, const char *channel, char *name,
                                   size_t max) {
    (void)folder; (void)base; (void)channel;
    snprintf(name, max, "%s", sim.title ? sim.title : "");
}
void game_db_get_current_name(char *name, size_t size) { snprintf(name, size, "%s", sim.title ? sim.title : ""); }
void game_db_get_game_name(const char *id, char *name) { (void)id; strcpy(name, sim.title ? sim.title : ""); }

#include "splash_data.inc" /* generated from src/gui/splash.c by render.sh */
uint8_t splash_img[sizeof(default_splash)];
bool splash_game_image_available;
bool custom_boot_splash_available; /* screenshots show the default splash */
void splash_init(void) { memcpy(splash_img, default_splash, sizeof(splash_img)); }
void splash_load_usb(void) {}
bool splash_reset_default(void) { return false; }
void splash_update_current(const char *f, const char *b, int c) { (void)f; (void)b; (void)c; }

sd_cid_t sd_get_CID(void) {
    sd_cid_t cid = {0};
    cid.mid = 0x0003;
    cid.oid[0] = 'S';
    cid.oid[1] = 'D';
    cid.mdt_month = 6;
    cid.mdt_year_low = 24;
    return cid;
}

#ifndef SIM_VERSION
#define SIM_VERSION "1.0.0"
#endif
const char *flippermce_version = SIM_VERSION;
const char *flippermce_commit = "0000000";
