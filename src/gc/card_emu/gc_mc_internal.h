#pragma once

#include "psram.h"
#include "debug.h"


#include <pico.h>
#include "hardware/pio.h"
#include "hardware/sync.h"
#include <stdint.h>
#include <stdbool.h>


extern uint dma_wait_chan;
extern uint dma_write_chan;
extern uint dma_block_read_chan;

bool gc_mc_start_dma(uint channel);
bool gc_mc_wait_dma(uint channel);

#define GC_MC_LATENCY_BYTES  ( 0x80u )
#define GC_MC_SECTOR_SIZE    ( 0x2000 )


#define MCE_GET_DEV_ID                 0x00
#define MCE_GET_ACCESS_MODE            0x01
#define MCE_SET_ACCESS_MODE            0x02
#define MCE_SET_GAME_ID                0x11
#define MCE_GET_GAME_NAME              0x12
#define MCE_SET_GAME_NAME              0x13
#define MCE_CMD_BLOCK_START_READ       0x20
#define MCE_CMD_BLOCK_READ             0x21
#define MCE_CMD_BLOCK_START_WRITE      0x22
#define MCE_CMD_BLOCK_WRITE            0x23

#define GC_MC_PROBE_CMD                0x00
#define GC_MC_READ_CMD                 0x52
#define GC_MC_INTERRUPT_ENABLE_CMD     0x81
#define GC_MC_GET_CARD_STATE_CMD       0x83
#define GC_MC_VENDOR_ID_CMD            0x85
#define GC_MC_CLEAR_CARD_STATE_CMD     0x89
#define GC_MCE_CMD_IDENTIFIER          0x8B
#define GC_MC_ERASE_SECTOR_CMD         0xF1
#define GC_MC_WRITE_CMD                0xF2
#define GC_MC_ERASE_CARD_CMD           0xF4


#define _ROTL(v,s) \
    (s&31 ? ((uint32_t)v<<s)|((uint32_t)v>>(0x20-s)) : v)

enum { RECEIVE_RESET, RECEIVE_EXIT, RECEIVE_OK };

extern volatile int reset;
extern int unlock_stage;
extern uint8_t card_state;

/* card_state bits (Get Status, 0x83) */
enum {
    CARD_READY = 0x01,
    CARD_WRITE_DONE = 0x06,
    CARD_PROGRAM_ERROR = 0x08,
    CARD_ERASE_ERROR = 0x10,
    CARD_UNLOCKED = 0x40,
    CARD_BUSY = 0x80,
};

/* Byte offset of a read (0x52), from its four address bytes */
static inline uint32_t gc_mc_read_offset(const uint8_t addr[4]) {
    return ((uint32_t)addr[0] << 17) | ((uint32_t)addr[1] << 9) | ((addr[2] & 3u) << 7) | (addr[3] & 0x7Fu);
}

/* The first read of an unlock: its address (0x7FEC8000..0x7FECF000 in the
 * unlock encoding) is no card offset */
static inline bool gc_mc_is_unlock_start(uint32_t offset) {
    return offset >= 0x7FEC8 && offset <= 0x7FECF;
}

/*
 * Per-byte bus access (gc_mc_bus.c), inline: the host reselects within
 * 24-148 ns of a deselect and clocks a byte in about 300 ns, so the command
 * path cannot afford a call per byte. The state is gc_mc_bus.c's:
 * gc_mc_rx_ended - RX FIFO bytes of ended transactions, of which the handler
 * still running may read the first gc_mc_rx_left; gc_mc_rx_done - the handler
 * reads no more, the deselect drops them right away (card_deselected()).
 */
extern volatile uint8_t gc_mc_rx_ended, gc_mc_rx_left;
extern volatile bool gc_mc_rx_done;
extern uint gc_mc_rx_sm, gc_mc_tx_sm; /* cmd_reader, dat_writer */

/* The handler reads no more of its transaction */
static inline __attribute__((always_inline)) void gc_mc_handler_done(void) {
    gc_mc_rx_done = true;
}

/* After the deselect: drops what the last handler left unread */
static inline __attribute__((always_inline)) void gc_mc_begin_transaction(void) {
    /* Usually the deselect dropped them already. Clear rx_done last: a
     * deselect in between then drops the bytes of that transaction too. */
    if (!gc_mc_rx_ended) {
        reset = 0;
        gc_mc_rx_done = false;
        return;
    }
    uint32_t irq_state = save_and_disable_interrupts();
    for (; gc_mc_rx_ended && !pio_sm_is_rx_fifo_empty(pio0, gc_mc_rx_sm); gc_mc_rx_ended--)
        (void)pio0->rxf[gc_mc_rx_sm];
    gc_mc_rx_ended = 0;
    gc_mc_rx_left = 0;
    gc_mc_rx_done = false;
    reset = 0;
    restore_interrupts(irq_state);
}

static inline __attribute__((always_inline)) bool gc_mc_rx_empty(void) {
    return pio_sm_is_rx_fifo_empty(pio0, gc_mc_rx_sm);
}

static inline __attribute__((always_inline)) uint gc_mc_rx_level(void) {
    return pio_sm_get_rx_fifo_level(pio0, gc_mc_rx_sm);
}

/* clock_probe's byte boundary flag (IRQ 6): set at a boundary, cleared once
 * the next byte has started */
static inline __attribute__((always_inline)) bool gc_mc_byte_boundary(void) {
    return (pio0->irq & (1u << 6)) != 0;
}

/* Next byte, also one of an ended transaction that the handler may still
 * read: RECEIVE_OK or RECEIVE_RESET */
static inline __attribute__((always_inline)) uint8_t gc_mc_receive_byte(uint8_t *cmd) {
    uint32_t irq_state = save_and_disable_interrupts();
    bool ok = !reset || gc_mc_rx_left;
    if (ok)
        *cmd = (uint8_t)pio_sm_get(pio0, gc_mc_rx_sm);
    if (ok && reset) {
        gc_mc_rx_left--;
        gc_mc_rx_ended--;
    }
    restore_interrupts(irq_state);
    return ok ? RECEIVE_OK : RECEIVE_RESET;
}

static inline __attribute__((always_inline)) void gc_mc_respond(uint8_t ch) {
    while (pio_sm_is_tx_fifo_full(pio0, gc_mc_tx_sm)) {
        if (reset)
            return;
    }
    uint32_t irq_state = save_and_disable_interrupts();
    if (!reset)
        pio_sm_put(pio0, gc_mc_tx_sm, (uint32_t)ch << 24U);
    restore_interrupts(irq_state);
}

extern uint8_t gc_receive(uint8_t *cmd);

#define gc_receiveOrNextCmd(cmd)          \
    if (gc_receive(cmd) == RECEIVE_RESET) {\
    DPRINTF("Reset at %s:%u", __func__, __LINE__); \
    return;}
