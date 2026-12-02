#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>


#define GC_CARD_IDX_SPECIAL 0

typedef enum  {
    GC_CM_STATE_NAMED,
    GC_CM_STATE_GAMEID,
    GC_CM_STATE_NORMAL
} gc_cardman_state_t;

void gc_cardman_init(void);
void gc_cardman_task(void);
int gc_cardman_read_segment(int segment, void *buf512);
int gc_cardman_write_segment(int segment, void *buf512);
int gc_cardman_write_page(int addr, void *buf128);
bool gc_cardman_is_segment_available(uint32_t segment);
void gc_cardman_mark_segment_available(uint32_t segment);
void gc_cardman_set_priority_segment(uint32_t segment);
void gc_cardman_flush(void);
void gc_cardman_open(void);
/* Save and close the card image */
bool gc_cardman_close(void);
/* Close the card image and unmount the microSD, for raw access by the host or
 * another mode. gc_cardman_reclaim_sd() mounts it again. */
bool gc_cardman_release_sd(void);
bool gc_cardman_reclaim_sd(void);
int gc_cardman_get_idx(void);
int gc_cardman_get_channel(void);
uint32_t gc_cardman_get_card_size(void);

static inline unsigned gc_cardman_size_to_blocks(uint32_t size_bytes) {
    uint32_t blocks = size_bytes / (8u * 1024u);
    return blocks > 5u ? (unsigned)(blocks - 5u) : 0u;
}

bool gc_cardman_set_channel(uint16_t num);
void gc_cardman_next_channel(void);
void gc_cardman_prev_channel(void);

bool gc_cardman_set_idx(uint16_t num, uint16_t channel);
void gc_cardman_next_idx(void);
void gc_cardman_prev_idx(void);

typedef void (*cardman_cb_t)(int, bool);

void gc_cardman_set_progress_cb(cardman_cb_t func);
char *gc_cardman_get_progress_text(void);

bool gc_cardman_set_gameid(const char *card_game_id, const char *region, uint16_t channel);
const char* gc_cardman_get_folder_name(void);
gc_cardman_state_t gc_cardman_get_state(void);
int gc_cardman_get_card_enc(void);


void gc_cardman_set_variant(int variant);

bool gc_cardman_needs_update(void);
bool gc_cardman_is_accessible(void);
bool gc_cardman_is_idle(void);
bool gc_cardman_set_sd_mode(bool sd_mode);
bool gc_cardman_is_sd_mode(void);
