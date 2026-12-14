#include "gc_mc_mmce.h"

#include <stdatomic.h>

#include "hardware/dma.h"

#include "card_emu/gc_mc_data_interface.h"
#include "gc_cardman.h"
#include "gc_mc_bus.h"
#include "gc_mc_internal.h"
#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"

#if LOG_LEVEL_GC_MC == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GC_MC, level, fmt, ##x)
#endif

/*
 * MMCE requests (0x8B) on the memory card's bus. Results of block requests
 * raise INT (notify_mce()); mce_interrupt_pending tells the next MMCE command
 * that a sector waits for it. Core 1; Core 0 serves the requests
 * (gc_mmceman.h, gc_mmceman_block_commands.h).
 */
static bool mce_interrupt_pending;

/* Sector of the MMCE block read waiting to be sent, and whether the block
 * read DMA is set up for it (see mc_block_dma_setup()) */
static uint8_t *block_buffer;
static bool block_dma_ready;

void __time_critical_func(gc_mc_mmce_reset)(void) {
    mce_interrupt_pending = false;
    block_buffer = NULL;
    block_dma_ready = false;
}

bool __time_critical_func(gc_mc_mmce_take_sector_ready)(void) {
    bool ready = mce_interrupt_pending;
    mce_interrupt_pending = false;
    return ready;
}

bool __time_critical_func(gc_mc_mmce_block_busy)(void) {
    return block_buffer || !gc_mmceman_block_idle();
}

void __time_critical_func(gc_mc_mmce_dma_reused)(void) {
    block_dma_ready = false;
}

void __time_critical_func(gc_mc_get_dev_id)(void) {
    gc_mc_respond(0x38); // out byte 3
    gc_mc_respond(0x42); // out byte 4
    gc_mc_respond(0x01); // out byte 5
    gc_mc_respond(0x01); // out byte 6
}

/**
 * Command:  Set disc ID
 * Request:  0x8B 11 aa aa aa aa bb bb cc cc dd dd
 * Response: 0xXX XX XX XX XX XX XX XX XX XX XX XX
 *
 * Clears disc name as a side effect.
*/
static void __time_critical_func(mc_set_game_id)(void) {
    uint8_t id[10] = {};
    for (int i = 0; i < 10; i++) {
        (void)gc_receive(&id[i]);
    }
    gc_mmceman_set_gameid(id);
    log(LOG_INFO, "Set Game ID: %.10s\n", id);
}

static uint8_t name[65] = { 0x00 };

/* Takes all 64 bytes: libogc2 sends them all, and bytes left unread after
 * the terminator overrun cmd_reader (see card_deselected()) */
static void __time_critical_func(mc_set_game_name)(void) {
    uint8_t byte;
    bool ended = false;
    for (int i = 0; i < 64; i++) {
        gc_receiveOrNextCmd(&byte);
        ended |= byte == 0x00;
        name[i] = ended ? 0x00 : byte;
    }
    name[64] = 0x00;
    log(LOG_INFO, "Set Game Name: %s\n", name);
    //DPRINTF("NAME: %s\n", name);
}

static void __time_critical_func(mc_get_game_name)(void) {
    uint8_t i = 0;
    uint8_t _;
    (void)gc_receive(&_);
    while (name[i] != 0x00 && i < 64) {
        gc_mc_respond(name[i++]);
    }
    for (; i < 64; i++) {
        gc_mc_respond(0x00);
    }
    gc_mc_respond(0x00);
    log(LOG_INFO, "Get Game Name: %s\n", name);
}

static void __time_critical_func(notify_mce)(void) {
    gc_mc_wait_for_deselect();
    mce_interrupt_pending = true;
    gc_mc_raise_interrupt();
}

static bool __time_critical_func(mc_block_receive_range)(uint32_t *sector, uint16_t *count) {
    uint8_t byte;
    *sector = 0;
    *count = 0;
    for (int i = 0; i < 4; i++) {
        if (gc_receive(&byte) != RECEIVE_OK)
            return false;
        *sector = (*sector << 8) | byte;
    }
    for (int i = 0; i < 2; i++) {
        if (gc_receive(&byte) != RECEIVE_OK)
            return false;
        *count = (*count << 8) | byte;
    }
    return true;
}

/* Memory card probe and reads reuse both channels, which makes this stale:
 * the memory card clears block_dma_ready for them (gc_mc_mmce_dma_reused()). */
static void __time_critical_func(mc_block_dma_setup)(void) {
    dma_channel_set_read_addr(dma_block_read_chan, block_buffer, false);
    dma_channel_set_trans_count(dma_block_read_chan, GC_PAGE_SIZE, false);
    /* TX DMA can finish while bytes are still queued in PIO. Count clocks via RX as well. */
    dma_channel_set_trans_count(dma_wait_chan, GC_PAGE_SIZE, false);
    block_dma_ready = true;
}

static void __time_critical_func(mc_block_read_ready)(void) {
    while (!gc_mmceman_block_read_result(&block_buffer))
        tight_loop_contents();
    if (block_buffer) {
        /* IMM readers clock the sector right after the read command */
        mc_block_dma_setup();
        notify_mce();
    }
}

static void __time_critical_func(mc_block_start_read)(void) {
    uint32_t sector;
    uint16_t count;
    if (mc_block_receive_range(&sector, &count)
        && gc_mmceman_block_request_read_sector(sector, count))
        mc_block_read_ready();
}

/* IMM readers clock a ready sector right after 8B 21 00, sooner than the
 * command can be decoded. Queue it once the third byte started (byte boundary
 * IRQ 6 cleared after the second byte): the writer then sends it from the
 * next byte boundary on. Called after 0x8B, before the second byte is read,
 * for the first command after the ready INT only: the second byte decides
 * late, and Get Device ID answers from the third byte on. */
static bool __time_critical_func(mc_block_queue)(void) {
    /* Set up already unless memory card commands came in between */
    if (!block_dma_ready)
        mc_block_dma_setup();
    while (gc_mc_rx_empty() || (gc_mc_byte_boundary() && gc_mc_rx_level() < 2)) {
        if (reset)
            return false;
    }
    block_dma_ready = false;
    return gc_mc_start_dma_mask(1u << dma_block_read_chan);
}

/* Another MCE command came instead: drop the queued sector from the writer */
static void __time_critical_func(mc_block_unqueue)(void) {
    gc_mc_unqueue_writer();
}

static void __time_critical_func(mc_block_read)(bool queued) {
    uint8_t _;
    gc_receiveOrNextCmd(&_);
    if (!block_buffer)
        return;

    if (!queued && !block_dma_ready)
        mc_block_dma_setup();
    block_dma_ready = false;
    if (!gc_mc_start_dma_mask((queued ? 0 : 1u << dma_block_read_chan) | (1u << dma_wait_chan))
        || !gc_mc_wait_dma(dma_wait_chan) || !gc_mc_wait_dma(dma_block_read_chan))
        return;

    block_buffer = NULL;
    if (gc_mmceman_block_next_read())
        mc_block_read_ready();
}

static void __time_critical_func(mc_block_start_write)(void) {
    uint32_t sector;
    uint16_t count;
    if (mc_block_receive_range(&sector, &count)
        && gc_mmceman_block_request_write_sector(sector, count))
        notify_mce();
}

static void __time_critical_func(mc_block_write)(void) {
    uint8_t *buffer = gc_mmceman_block_write_buffer();
    if (!buffer)
        return;

    gc_mc_capture(buffer, GC_PAGE_SIZE);
    if (!gc_mc_start_dma(dma_write_chan) || !gc_mc_wait_dma(dma_write_chan))
        return;
    gc_mc_wait_for_deselect();

    if (gc_mmceman_block_write_data())
        notify_mce();
}

static void __time_critical_func(mc_block_set_accessmode)(void) {
    uint8_t mode;
    if (gc_receive(&mode) != RECEIVE_OK)
        return;
    gc_mc_wait_for_deselect();
    /* Refused while a card loads: Core 0 has the microSD for it */
    if (!gc_mc_card_present())
        return;

    /* No further EXI commands are admitted while Core 0 changes SD ownership. */
    block_buffer = NULL;
    gc_mmceman_block_cancel();
    bool exclusive = mode != 0;
    if (exclusive != gc_mmceman_block_is_exclusive()) {
        mmceman_mode = exclusive;
        gc_mmceman_post(MMCEMAN_CMDS_SET_ACCESS_MODE);
        while (mmceman_cmd == MMCEMAN_CMDS_SET_ACCESS_MODE) {
            gc_mc_service_completion();
            tight_loop_contents();
        }
        atomic_thread_fence(memory_order_acquire);
    }

    /* Leaving exclusive mode reloads the card: off the bus, then back with
     * INT asserted (plug_card()). libogc2 keeps waiting through that (reattach),
     * so answer only then: the host's shutdown returns with the card ready. */
    bool switched = exclusive == gc_mmceman_block_is_exclusive();
    bool card_reload_pending = !exclusive && gc_cardman_needs_update();
    if (switched && !card_reload_pending)
        notify_mce();
}

void __time_critical_func(gc_mc_mmce_cmd)(bool sector_ready) {
    uint8_t cmd;
    uint8_t mode;
    /* After its ready INT a sector is fetched with 0x21 next, see mc_block_queue() */
    bool queued = sector_ready && block_buffer;
    if (queued && !mc_block_queue())
        return;
    gc_receiveOrNextCmd(&cmd);
    if (queued && cmd != MCE_CMD_BLOCK_READ)
        mc_block_unqueue();
    switch (cmd) {
        case MCE_GET_DEV_ID:
            gc_mc_get_dev_id();
            break;
        case MCE_GET_ACCESS_MODE:
            mode = gc_mmceman_block_is_exclusive() ? 1 : 0;
            (void)gc_receive(&cmd); // buffer byte
            gc_mc_respond(mode);
            break;
        case MCE_SET_ACCESS_MODE:
            mc_block_set_accessmode();
            break;
        case MCE_SET_GAME_ID:
            mc_set_game_id();
            break;
        case MCE_GET_GAME_NAME:
            mc_get_game_name();
            break;
        case MCE_SET_GAME_NAME:
            mc_set_game_name();
            break;
        case MCE_CMD_BLOCK_START_READ:
            mc_block_start_read();
            break;
        case MCE_CMD_BLOCK_READ:
            mc_block_read(queued);
            break;
        case MCE_CMD_BLOCK_START_WRITE:
            mc_block_start_write();
            break;
        case MCE_CMD_BLOCK_WRITE:
            mc_block_write();
            break;
        default:
            DPRINTF("MCE: Unknown command: %02x ", cmd);
            break;
    }
}
