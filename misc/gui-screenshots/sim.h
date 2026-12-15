#pragma once
/* Fake device state the stubs report to the GUI; scenarios set it before rendering. */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t card_size;    /* bytes */
    int card_enc;          /* 0 = Western, 1 = Japanese */
    int card_idx, channel, card_state; /* GC_CM_STATE_* */
    const char *folder;    /* card folder, e.g. "Card1" or a game ID folder */
    const char *title;     /* channel / game name shown on the main screen */
    uint32_t sd_sectors, sd_read, sd_written, sd_write_errors; /* SD Gecko status */
    uint32_t mmce_read, mmce_written, mmce_errors;             /* MMCE exclusive mode */
    uint32_t gecko_from_gc, gecko_to_gc;                       /* USB Gecko status */
    uint32_t gecko_backlog;
    bool gecko_port_open;
    int mode;              /* device_mode_t */
    uint8_t cardsize, contrast, display_timeout, dim_timeout;
    bool tap_switches_card, flipped, card_restore, game_id, encoding;
} sim_state_t;

extern sim_state_t sim;
extern uint64_t sim_clock_us;
extern uint8_t sim_fb[64][128];

void sim_push_key(int key);
