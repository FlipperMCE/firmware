#pragma once

#include <stdatomic.h>
#include <stdint.h>
#include <stdbool.h>

#define MMCEMAN_CMDS_SET_CARD 0x4
#define MMCEMAN_CMDS_SET_CHANNEL 0x6
#define MMCEMAN_CMDS_SET_GAMEID 0x8
#define MMCEMAN_CMDS_SET_GAMENAME 0x9
#define MMCEMAN_CMDS_SET_ACCESS_MODE 0xA

/* Game name sent by the loader, with terminator */
#define MMCEMAN_GAME_NAME_SIZE 64


#define MMCEMAN_MODE_NUM 0x0
#define MMCEMAN_MODE_NEXT 0x1
#define MMCEMAN_MODE_PREV 0x2

extern void (*mmceman_callback)(void);
extern int mmceman_transfer_stage;

extern volatile bool mmceman_tx_queued;
extern volatile uint8_t mmceman_tx_byte;

extern volatile bool mmceman_op_in_progress;
extern volatile bool mmceman_timeout_detected;
extern volatile bool mmceman_fs_abort_read;



extern volatile uint8_t mmceman_cmd;
extern volatile uint8_t mmceman_mode;
extern volatile uint16_t mmceman_cnum;
extern char mmceman_gameid[251];

/* Mailbox to gc_mmceman_task(): fill in mmceman_mode and the other data first,
 * then post the command. The task clears mmceman_cmd when done. */
static inline void gc_mmceman_post(uint8_t cmd) {
    atomic_thread_fence(memory_order_release);
    mmceman_cmd = cmd;
}

/* Core 0: the posted command is done, Core 1 goes on */
static inline void gc_mmceman_ack(void) {
    atomic_thread_fence(memory_order_release);
    mmceman_cmd = 0;
}

void gc_mmceman_task(void);

/* No card operation in progress. An MMCE read may be: gc_memory_card_exit()
 * lets it finish. */
bool gc_mmceman_storage_idle(void);
/* Core 0 card selection (serial commands), straight through the card manager
 * instead of the EXI mailbox. Only while ready: storage idle, no button held. */
bool gc_mmceman_ready(void);
bool gc_mmceman_select(uint8_t command, uint8_t mode, uint16_t number, uint16_t channel);
bool gc_mmceman_select_game(const char *game_id, uint16_t channel);

void gc_mmceman_set_cb(void (*cb)(void));

bool gc_mmceman_set_gameid(const uint8_t* game_id);
const char* gc_mmceman_get_gameid(void);
bool gc_mmceman_set_gamename(const uint8_t* const game_name);


void gc_mmceman_next_ch(bool delay);
void gc_mmceman_prev_ch(bool delay);
void gc_mmceman_next_idx(bool delay);
void gc_mmceman_prev_idx(bool delay);
