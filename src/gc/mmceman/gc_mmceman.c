#include "gc_mmceman.h"

#include <game_db/game_db.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "card_emu/gc_mc_data_interface.h"
#include "card_emu/gc_memory_card.h"
#include "debug.h"
#include "hardware/timer.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "pico/time.h"
#include "settings.h"

#include "gui.h"
#include "gc.h"
#include "gc/gc_cardman.h"
#include "gc/gc_dirty.h"

#include "input.h"

#include "pico.h"

#if LOG_LEVEL_MMCEMAN == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_MMCEMAN, level, fmt, ##x)
#endif

void (*mmceman_callback)(void);
int mmceman_transfer_stage = 0;


volatile bool mmceman_op_in_progress = false;
volatile bool mmceman_timeout_detected = false;
volatile bool mmceman_fs_abort_read = false;

volatile uint8_t mmceman_cmd;
volatile uint8_t mmceman_mode;
volatile uint16_t mmceman_cnum;

char mmceman_gameid[251] = {0x00};
char mmceman_game_name[MMCEMAN_GAME_NAME_SIZE] = {0x00};
static uint64_t mmceman_switching_timeout = 0;
static uint64_t card_unplugged_until; /* card switch: closed, opens then */
static bool card_unplugging; /* card switch: waiting for the card to leave the bus */

static bool select_game(const char *requested_id, uint16_t channel) {
    const char *game_id;
    const char *region;
    char previous_id[5] = {0};
    char previous_name[sizeof(mmceman_game_name)];
    if (channel) {
        game_db_get_current_id(&game_id, &region);
        if (game_id)
            memcpy(previous_id, game_id, sizeof(previous_id) - 1);
        game_db_get_current_name(previous_name, sizeof(previous_name));
    }

    game_db_update_game(requested_id);
    game_db_get_current_id(&game_id, &region);
    if (game_id && region && gc_cardman_set_gameid(game_id, region, channel))
        return true;

    if (channel) {
        game_db_update_game(previous_id);
        if (previous_name[0] && strcmp(previous_name, mmceman_game_name) == 0)
            game_db_set_game_name(mmceman_game_name);
    }
    return false;
}

bool gc_mmceman_storage_idle(void) {
    return mmceman_cmd == 0 && gc_cardman_is_idle() && !gc_cardman_needs_update() &&
           !gc_cardman_is_sd_mode() && gc_mmceman_block_idle() &&
           !gc_mc_data_interface_write_occured() && !gc_dirty_activity;
}

/* Card or channel by number, or the next or previous one. A channel along
 * with a card number selects both at once. */
static bool select_card(uint8_t command, uint8_t mode, uint16_t number, uint16_t channel) {
    if (channel && (command != MMCEMAN_CMDS_SET_CARD || mode != MMCEMAN_MODE_NUM))
        return false;
    log(LOG_INFO, "%s: command %u mode %u number %u\n", __func__, command, mode, number);
    if (command == MMCEMAN_CMDS_SET_CARD) {
        if (mode == MMCEMAN_MODE_NUM)
            return gc_cardman_set_idx(number, channel);
        if (mode == MMCEMAN_MODE_NEXT)
            gc_cardman_next_idx();
        else if (mode == MMCEMAN_MODE_PREV)
            gc_cardman_prev_idx();
        else
            return false;
    } else if (command == MMCEMAN_CMDS_SET_CHANNEL) {
        if (mode == MMCEMAN_MODE_NUM)
            return gc_cardman_set_channel(number);
        if (mode == MMCEMAN_MODE_NEXT)
            gc_cardman_next_channel();
        else if (mode == MMCEMAN_MODE_PREV)
            gc_cardman_prev_channel();
        else
            return false;
    } else {
        return false;
    }
    return true;
}

bool gc_mmceman_ready(void) {
    return gc_mmceman_storage_idle() && !input_is_any_down();
}

bool gc_mmceman_select(uint8_t command, uint8_t mode, uint16_t number, uint16_t channel) {
    return gc_mmceman_ready() && select_card(command, mode, number, channel);
}

bool gc_mmceman_select_game(const char *game_id, uint16_t channel) {
    if (!gc_mmceman_ready() || !settings_get_gc_game_id())
        return false;
    return select_game(game_id, channel);
}

void gc_mmceman_task(void) {
    if ((mmceman_cmd != 0) && (!gc_mc_data_interface_write_occured())) {
        atomic_thread_fence(memory_order_acquire);
        switch (mmceman_cmd) {
            case MMCEMAN_CMDS_SET_CARD:
            case MMCEMAN_CMDS_SET_CHANNEL:
                select_card(mmceman_cmd, mmceman_mode, mmceman_cnum, 0);
                break;

            case MMCEMAN_CMDS_SET_GAMEID:
                select_game(mmceman_gameid, 0);
                /* fall through */
            case MMCEMAN_CMDS_SET_GAMENAME: {
                char game_name[MMCEMAN_GAME_NAME_SIZE] = {0x00};
                game_db_get_current_name(game_name, sizeof(game_name));
                if (!game_name[0] && mmceman_game_name[0]) {
                    game_db_set_game_name(mmceman_game_name);
                    log(LOG_INFO, "%s: set game name %s\n", __func__, mmceman_game_name);
                }
                break;
            }

            case MMCEMAN_CMDS_SET_ACCESS_MODE:
                if (gc_cardman_set_sd_mode(mmceman_mode)) {
                    if (mmceman_mode) {
                        gc_mmceman_block_reset_status();
                        gui_activate_sd_mode();
                    } else {
                        const char *game_id;
                        const char *region;
                        game_db_get_current_id(&game_id, &region);
                        if (game_id && region)
                            gc_cardman_set_gameid(game_id, region, 0);
                    }
                } else {
                    log(LOG_ERROR, "%s: SD access mode transition failed\n", __func__);
                }
                break;

            default: break;
        }

        atomic_thread_fence(memory_order_release);
        mmceman_cmd = 0;
    }

    /* The card leaves the bus while the next one loads. gc_task() keeps
     * serving MMCE block requests until it has. */
    if (card_unplugged_until) {
        if (time_us_64() >= card_unplugged_until) {
            card_unplugged_until = 0;
            gui_request_refresh();
            gc_open_card();
            gc_memory_card_plug();
        }
    } else if (card_unplugging
        || (gc_cardman_needs_update()
            && gc_cardman_is_idle()
            && (mmceman_switching_timeout < time_us_64())
            && !input_is_any_down())) {
        card_unplugging = !gc_memory_card_unplug();
        if (card_unplugging)
            return;

        log(LOG_INFO, "%s Switching card now\n", __func__);

        if (!gc_cardman_close()) {
            log(LOG_ERROR, "%s: could not persist the current card\n", __func__);
            mmceman_switching_timeout = time_us_64() + 500000;
            gc_memory_card_plug();
            return;
        }

        /* Long enough for the game to see the card removed */
        card_unplugged_until = time_us_64() + 500000;
    }
}

void gc_mmceman_set_cb(void (*cb)(void))
{
    mmceman_callback = cb;
}

bool __time_critical_func(gc_mmceman_set_gameid)(const uint8_t* const game_id) {
    char sanitized_game_id[5] = {0};
    bool ret = false;
    log(LOG_INFO, "Original ID: %s\n", game_id);
    memcpy(sanitized_game_id, game_id, sizeof(sanitized_game_id) - 1);
    if (game_id[0] != 0x00) {
        log(LOG_INFO, "Game ID: %s\n", sanitized_game_id);
        snprintf(mmceman_gameid, sizeof(mmceman_gameid), "%s", sanitized_game_id);
        mmceman_switching_timeout = 0U;
        memset(mmceman_game_name, 0, sizeof(mmceman_game_name));
        gc_mmceman_post(MMCEMAN_CMDS_SET_GAMEID);
        ret = true;
    }
    return ret;
}


bool __time_critical_func(gc_mmceman_set_gamename)(const uint8_t* const game_name) {
    bool ret = false;
    log(LOG_INFO, "Game Name: %s\n", game_name);
    if (game_name && game_name[0] != 0x00) {
        snprintf(mmceman_game_name, sizeof(mmceman_game_name), "%s", game_name);
        mmceman_switching_timeout = 0U;
        gc_mmceman_post(MMCEMAN_CMDS_SET_GAMENAME);
        ret = true;
    }
    return ret;
}

const char* gc_mmceman_get_gameid(void) {
    if (gc_cardman_is_accessible())
        return mmceman_gameid;
    else
        return NULL;
}

void gc_mmceman_next_ch(bool delay) {
    mmceman_switching_timeout = time_us_64() + (delay ? 1500 * 1000 : 0);
    mmceman_mode = MMCEMAN_MODE_NEXT;
    gc_mmceman_post(MMCEMAN_CMDS_SET_CHANNEL);
}

void gc_mmceman_prev_ch(bool delay) {
    mmceman_switching_timeout = time_us_64() + (delay ? 1500 * 1000 : 0);
    mmceman_mode = MMCEMAN_MODE_PREV;
    gc_mmceman_post(MMCEMAN_CMDS_SET_CHANNEL);
}

void gc_mmceman_next_idx(bool delay) {
    mmceman_switching_timeout = time_us_64() + (delay ? 1500 * 1000 : 0);
    mmceman_mode = MMCEMAN_MODE_NEXT;
    gc_mmceman_post(MMCEMAN_CMDS_SET_CARD);
}

void gc_mmceman_prev_idx(bool delay) {
    mmceman_switching_timeout = time_us_64() + (delay ? 1500 * 1000 : 0);
    mmceman_mode = MMCEMAN_MODE_PREV;
    gc_mmceman_post(MMCEMAN_CMDS_SET_CARD);
}
