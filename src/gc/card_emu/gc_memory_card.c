#include "card_emu/gc_memory_card.h"

#include <stdatomic.h>

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "pico/critical_section.h"
#include "pico/multicore.h"
#include "pico/time.h"

#include "card_emu/gc_mc_data_interface.h"
#include "gc_cardman.h"
#include "gc_mc_bus.h"
#include "gc_mc_internal.h"
#include "gc_mc_mmce.h"
#include "gc_unlock.h"
#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"

#if LOG_LEVEL_GC_MC == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GC_MC, level, fmt, ##x)
#endif

/*
 * The GameCube memory card on Core 1: its commands, its lifecycle (Core 0
 * starts and stops it, a card switch takes it off the bus) and the command
 * loop, which hands MMCE requests to gc_mc_mmce.c. The bus is gc_mc_bus.c.
 *
 * INT (gc_mc_raise_interrupt()) for the memory card: an erase/write completes,
 * while the host enabled it (0x81). Clear Status (0x89) only clears the
 * status register's error bits. Erase/write complete after a delay: the card
 * reads busy until then (completion_scheduled, see schedule_completion()).
 */
static bool interrupt_enabled;
static bool completion_scheduled;
static uint32_t completion_deadline;
static uint8_t completion_result;
uint8_t card_state;
static uint8_t _;

/*
 * Core 0 starts and stops the card emulation on Core 1 (gc_memory_card_enter()
 * and gc_memory_card_exit()). Core 1 only stops at a command boundary: Core 0
 * requests MC_EXIT_IDLE, Core 1 claims it as MC_EXIT_NOW in exit_at_idle()
 * once nothing is in flight, under exit_crit so that Core 0 cannot withdraw
 * the request at the same time. That happens only between commands
 * (wait_for_command()), so the bus accesses of a command never see it.
 */
static bool memcard_running;
static volatile enum { MC_EXIT_NONE, MC_EXIT_NOW, MC_EXIT_IDLE } mc_exit_request;
static volatile bool mc_exit_response, mc_enter_request, mc_enter_response;
static critical_section_t exit_crit;

/*
 * Card switch (gc_memory_card_unplug() / gc_memory_card_plug()): the card
 * leaves the bus (presence low) while the next image loads. The console does
 * not select a device whose presence line is low, MMCE included: presence
 * only drops between MMCE requests, and the host's MMCE driver waits for it
 * to come back. Core 0 sets card_wanted, Core 1 follows between commands
 * (card_presence()), under exit_crit.
 */
static volatile bool card_wanted, card_present;

/* Completes a scheduled erase/write; called from the loops that wait for
 * the host */
static void __time_critical_func(service_completion)(void) {
    if (completion_scheduled && (int32_t)(time_us_32() - completion_deadline) >= 0) {
        completion_scheduled = false;
        card_state = (card_state & (uint8_t)~CARD_BUSY) | CARD_READY | completion_result;
        if (interrupt_enabled)
            gc_mc_raise_interrupt();
    }
}

static void __time_critical_func(schedule_completion)(uint8_t result, uint32_t delay_us) {
    card_state = (card_state & (uint8_t)~CARD_READY) | CARD_BUSY;
    completion_result = result;
    completion_deadline = time_us_32() + delay_us;
    completion_scheduled = true;
    service_completion();
}

/*
 * Called between commands while an exit is requested: claims it unless work
 * is in flight (an erase/write still busy, an MMCE request or block transfer,
 * exclusive mode). Does not wait for a deselect: a switched-off console keeps
 * the select line low.
 *
 * Raised interrupts do not hold the exit: int_driver pulls INT low as soon
 * as the card is deselected, and the console latches the edge.
 */
static bool __time_critical_func(exit_at_idle)(void) {
    if (completion_scheduled || mmceman_cmd || gc_mmceman_block_is_exclusive() || !gc_mmceman_block_idle()
        || !card_present)
        return false;

    critical_section_enter_blocking(&exit_crit);
    bool accepted = mc_exit_request == MC_EXIT_IDLE && gc_mc_rx_empty();
    if (accepted) {
        gc_mc_bus_halt();
        mc_exit_request = MC_EXIT_NOW;
    }
    critical_section_exit(&exit_crit);
    return accepted;
}

static void mc_generateId(void);

/* The card is (back) on the bus, freshly loaded */
static void __time_critical_func(plug_card)(void) {
    mc_generateId();
    card_state = CARD_READY;
    unlock_stage = 0;
    interrupt_enabled = false;
    gpio_put(PIN_MC_CONNECTED, 1);
    /* libogc2 waits for this INT after leaving exclusive mode. Not during an
     * MMCE block read: the host would take it for the next sector. */
    if (!gc_mc_mmce_block_busy())
        gc_mc_raise_interrupt();
}

/*
 * Called between commands: follows card_wanted. Unplugs with no erase/write
 * busy, no MMCE command waiting for Core 0 and no MMCE block transfer under
 * way (its next command could not reach the card), plugs once the card has
 * loaded. With no command bytes waiting: a host that checks presence after
 * sending knows its command arrived.
 */
static void __time_critical_func(card_presence)(void) {
    if (card_present == card_wanted)
        return;
    if (card_present && (completion_scheduled || mmceman_cmd || gc_mc_mmce_block_busy()))
        return;

    bool plugged = false;
    critical_section_enter_blocking(&exit_crit);
    if (card_present && !card_wanted && gc_mc_rx_empty()) {
        card_present = false;
        gpio_put(PIN_MC_CONNECTED, 0);
    } else if (!card_present && card_wanted && gc_cardman_is_idle()) {
        card_present = plugged = true;
    }
    critical_section_exit(&exit_crit);
    if (plugged)
        plug_card();
}

static uint8_t mc_probe_id[4] = {
    0x00, 0x00, 0x00, 0x00
};

static void mc_generateId(void) {
    uint32_t size = ((gc_cardman_get_card_size() * 8) / (1024 * 1024));
    uint32_t latency = __builtin_ctz(GC_MC_LATENCY_BYTES) - __builtin_ctz(0x4);
    uint32_t sector_size = __builtin_ctz(GC_MC_SECTOR_SIZE) - __builtin_ctz(0x2000);
    uint32_t value = (size & 0xfc) |
        ((_ROTL(latency << 2, 6))) |
        ((_ROTL(sector_size << 2, 9)));
    mc_probe_id[2] = (value >> 8) & 0xFF;
    mc_probe_id[3] = value & 0xFF;
}

/*
* This function is called when the memory card is probed.
* It is returning essential card stuff:
* - card_size = id & 0xfc
* - sector_size = card_sector_size[_ROTL(id,23)&0x1c / 4]
* - latency = card_latency[_ROTL(id,26)&0x1c / 4];
* - blocks = ((card_size * 32) / 8) / sector_size
*
* 64 Mbit, 8 KiB sector configuration: 0x0540
* - card_size 64 MBit
* - Latency 128 filler bytes
*/
static void __time_critical_func(mc_probe)(void) {
    uint8_t _;
    gc_receiveOrNextCmd(&_);
    dma_channel_set_read_addr(dma_block_read_chan, mc_probe_id, false);
    dma_channel_set_trans_count(dma_block_read_chan, sizeof(mc_probe_id), false);
    gc_mc_start_dma(dma_block_read_chan);
    log(LOG_TRACE, "Probe!\n");
}

static void __time_critical_func(gc_mc_read)(void) {
    uint8_t offset[4] = {};
    uint32_t offset_u32 = 0U;

    gc_receiveOrNextCmd(&offset[0]);
    gc_receiveOrNextCmd(&offset[1]);
    gc_receiveOrNextCmd(&offset[2]);
    gc_receiveOrNextCmd(&offset[3]);

    dma_channel_set_trans_count(dma_wait_chan, GC_MC_LATENCY_BYTES, false);
    if (!gc_mc_start_dma(dma_wait_chan))
        return;
    offset_u32 = gc_mc_read_offset(offset);

    /* Unlock messages, see gc_unlock.c. Other reads are served whether the
     * card is unlocked or not: the console reads 0xFF as status when it
     * loses the status read, then takes the card for unlocked. */
    if (gc_mc_is_unlock_start(offset_u32)) {
        card_state = CARD_READY;
        mc_unlock_start(offset_u32 << 12);
        return;
    }
    if (unlock_stage != 0) {
        mc_unlock_continue();
        return;
    }

    // Setup data read
    log(LOG_TRACE, "Offset : %04x Test Offset: %04x\n", offset_u32, offset_u32 << 12);
    log(LOG_TRACE, "Raw: %02x %02x %02x %02x\n", offset[0], offset[1], offset[2], offset[3]);
    gc_mc_data_interface_setup_read_page(offset_u32 / GC_PAGE_SIZE, true);

    volatile gc_mcdi_page_t *page = gc_mc_data_interface_get_page();
    if (page->page_state != PAGE_DATA_AVAILABLE) {
        log(LOG_ERROR, "%s: page %u not available\n", __func__, offset_u32 / GC_PAGE_SIZE);
        return;
    }
    dma_channel_set_read_addr(dma_block_read_chan, page->data, false);
    dma_channel_set_trans_count(dma_block_read_chan, GC_PAGE_SIZE, false);
    if (gc_mc_wait_dma(dma_wait_chan))
        gc_mc_start_dma(dma_block_read_chan);
}

static void __time_critical_func(gc_mc_write)(void) {
    uint8_t data[128];
    uint8_t offset[4] = {};
    uint32_t offset_u32 = 0;
    if (!gc_cardman_is_accessible())
        return;

    gc_mc_respond(0xFF); // out byte 1
    gc_receiveOrNextCmd(&offset[3]);
    gc_mc_respond(0xFF); // out byte 2
    gc_receiveOrNextCmd(&offset[2]);
    gc_mc_respond(0xFF); // out byte 3
    gc_receiveOrNextCmd(&offset[1]);
    gc_mc_respond(0xFF); // out byte 4
    gc_receiveOrNextCmd(&offset[0]);

    gc_mc_capture(data, sizeof(data));

    offset_u32 = (offset[3] << 17) | (offset[2] << 9) | ((offset[1] & 3u) << 7) | (offset[0] & 0x7F);

    if (!gc_mc_start_dma(dma_write_chan) || !gc_mc_wait_dma(dma_write_chan))
        return;
    gc_mc_wait_for_deselect();

    bool written = gc_mc_data_interface_write_mc(offset_u32, data, sizeof(data));
    schedule_completion(written ? CARD_WRITE_DONE : CARD_PROGRAM_ERROR,
                        gc_cardman_get_card_enc() ? 1000 : 0);
}

static void __time_critical_func(mc_erase_sector)(void) {
    if (!gc_cardman_is_accessible())
        return;

    uint8_t page[2] = {};
    gc_receiveOrNextCmd(&page[1]);
    gc_receiveOrNextCmd(&page[0]);

    gc_mc_wait_for_deselect();

    uint32_t addr = (page[1] << 17) | (page[0] << 9);
    bool erased = gc_mc_data_interface_erase(addr);
    schedule_completion(erased ? CARD_WRITE_DONE : CARD_ERASE_ERROR, 1000);
}

/*
 * While the card is off the bus: at power-on while the image loads (booting,
 * presence high, so that a loader finds the MMCE device early), or for a
 * select that started before presence dropped on a card switch. Answers the
 * device ID and, after booting, MMCE.
 */
static void __time_critical_func(mc_no_card_cmd)(uint8_t cmd, bool sector_ready, bool booting) {
    switch (cmd) {
        case GC_MC_PROBE_CMD:
            gc_mc_respond(0x00); // <-- MCP ID
            gc_mc_get_dev_id();
            break;
        case GC_MC_GET_CARD_STATE_CMD:
            if (booting)
                break;
            /* Not busy: the Swiss MMCE patch waits for a busy card's INT */
            gc_mc_respond(0x00);
            gc_mc_respond(0x00);
            break;
        case GC_MCE_CMD_IDENTIFIER:
            if (!booting) {
                gc_mc_mmce_cmd(sector_ready);
            } else if (gc_receive(&cmd) == RECEIVE_OK && cmd == MCE_GET_DEV_ID) {
                gc_mc_get_dev_id();
            }
            break;
        default:
            break;
    }
}

/*
 * Work that waits for a command boundary, while the host leaves the card
 * alone: erase/write completion, the card switch, the end of booting and the
 * exit. True once the exit is taken.
 */
static bool __time_critical_func(between_commands)(bool *booting) {
    service_completion();
    if (*booting) {
        if (!gc_cardman_is_idle() || !gc_mmceman_block_idle())
            return false;
        /* Loaded: off the bus for a moment, then the card is plugged
         * (card_presence()), which the console sees as an insertion */
        gc_mc_bus_stop();
        sleep_ms(10);
        gc_mc_bus_start(false);
        *booting = false;
    }
    card_presence();
    return mc_exit_request != MC_EXIT_NONE && exit_at_idle();
}

/*
 * The next command's first byte: waits for the end of the last transaction
 * (the host may keep the card selected, e.g. switched off mid-transaction),
 * drops what its handler left unread, then waits for the select. RECEIVE_EXIT
 * once Core 0's exit is taken, RECEIVE_RESET for a transaction without bytes.
 */
static uint8_t __time_critical_func(wait_for_command)(uint8_t *cmd, bool *booting) {
    gc_mc_handler_done();
    while (!reset) {
        if (between_commands(booting))
            return RECEIVE_EXIT;
    }
    gc_mc_begin_transaction();
    while (gc_mc_rx_empty()) {
        if (between_commands(booting))
            return RECEIVE_EXIT;
        if (reset)
            return RECEIVE_RESET;
    }
    return gc_mc_receive_byte(cmd);
}

/* Until Core 0's exit is taken. Starts without the card: card_presence()
 * plugs it once it has loaded. */
static void __time_critical_func(mc_main_loop)(bool booting) {
    completion_scheduled = false;
    gc_mc_mmce_reset();
    uint8_t cmd;

    for (;;) {
        const uint8_t res = wait_for_command(&cmd, &booting);
        if (res == RECEIVE_EXIT)
            return;
        if (res == RECEIVE_RESET)
            continue;

        /* The ready sector is for the next MMCE command: memory card commands
         * may come in between (a game's, while Swiss's MMCE patch goes on
         * without the EXI lock its card library holds) */
        const bool sector_ready = cmd == GC_MCE_CMD_IDENTIFIER && gc_mc_mmce_take_sector_ready();
        service_completion();
        if (!card_present) {
            mc_no_card_cmd(cmd, sector_ready, booting);
            continue;
        }
        /* An unlock is a series of reads: any other memory card command
         * ends it. Not the ID probe or MMCE requests: the MMCE driver uses
         * them while the game's card library waits for its DSP mid-unlock. */
        if (cmd != GC_MC_READ_CMD && cmd != GC_MC_PROBE_CMD && cmd != GC_MCE_CMD_IDENTIFIER)
            unlock_stage = 0;
        /* These reuse the MMCE block read's DMA channels */
        if (cmd == GC_MC_PROBE_CMD || cmd == GC_MC_READ_CMD)
            gc_mc_mmce_dma_reused();
        switch (cmd) {
            case GC_MC_PROBE_CMD:
                mc_probe();
                break;
            case GC_MC_READ_CMD:
                gc_mc_read();
                break;
            case GC_MC_INTERRUPT_ENABLE_CMD: {
                uint8_t enable;
                if (gc_receive(&enable) == RECEIVE_OK)
                    interrupt_enabled = (enable & 1u) != 0;
                break;
            }
            case GC_MC_GET_CARD_STATE_CMD:
                /* The host clocks the second byte already: answer from the third */
                gc_mc_respond(card_state);
                gc_mc_respond(card_state);
                break;
            case GC_MC_VENDOR_ID_CMD: /* Wii only */
                gc_receiveOrNextCmd(&_);
                gc_mc_respond(0x01); // out byte 3
                gc_mc_respond(0x01); // out byte 4
                break;
            case GC_MC_CLEAR_CARD_STATE_CMD:
                card_state &= CARD_UNLOCKED | CARD_BUSY | CARD_READY;
                break;
            case GC_MCE_CMD_IDENTIFIER:
                gc_mc_mmce_cmd(sector_ready);
                break;
            case GC_MC_ERASE_SECTOR_CMD:
                if (!completion_scheduled)
                    mc_erase_sector();
                break;
            case GC_MC_WRITE_CMD:
                if (!completion_scheduled)
                    gc_mc_write();
                break;
            case GC_MC_ERASE_CARD_CMD:
                DPRINTF("ERASE CARD ");
                break;
            default:
                break;
        }
    }
}

static void __no_inline_not_in_flash_func(mc_main)(void) {
    bool booting = true; /* power-on: the image is still loading */
    while (1) {
        while (!mc_enter_request)
            tight_loop_contents();
        atomic_thread_fence(memory_order_acquire);
        mc_enter_response = true;
        while (mc_enter_request)
            tight_loop_contents();

        /* MMCE right away, the card once it has loaded */
        card_present = false;
        gc_mc_bus_start(booting);
        mc_main_loop(booting);
        booting = false;

        gc_mc_bus_stop();
        psram_wait_for_dma();
        log(LOG_TRACE, "%s exit\n", __func__);
        atomic_thread_fence(memory_order_release);
        mc_exit_response = true;
        /* Keep the GC PIO and DMA allocation for the next card. */
    }
}

void gc_memory_card_main(void) {
    multicore_lockout_victim_init();
    gc_mc_bus_init();
    critical_section_init(&exit_crit);
    log(LOG_TRACE, "Secondary core!\n");
    mc_main();
}

static void wait_for_exit(void) {
    while (!mc_exit_response)
        tight_loop_contents();
    atomic_thread_fence(memory_order_acquire);
    mc_exit_request = MC_EXIT_NONE;
    mc_exit_response = false;
    memcard_running = false;
}

/* Stop the memory card at the next command boundary. Gives up after 250 ms
 * when the GameCube keeps it busy; the caller may try again. */
bool gc_memory_card_exit(void) {
    if (!memcard_running)
        return true;
    if (mmceman_cmd || gc_mmceman_block_is_exclusive() || !gc_mmceman_block_idle() || !card_present || !card_wanted)
        return false;

    uint64_t deadline = time_us_64() + 250000;
    mc_exit_request = MC_EXIT_IDLE;
    while (mc_exit_request != MC_EXIT_NOW && !mmceman_cmd && gc_mmceman_block_idle()
           && time_us_64() < deadline)
        tight_loop_contents();

    critical_section_enter_blocking(&exit_crit);
    bool accepted = mc_exit_request == MC_EXIT_NOW;
    if (!accepted)
        mc_exit_request = MC_EXIT_NONE;
    critical_section_exit(&exit_crit);

    if (accepted)
        wait_for_exit();
    return accepted;
}

/*
 * After a successful gc_memory_card_exit(): stop Core 1 and give back
 * everything gc_memory_card_main() took (PIO0 programs and state machines,
 * DMA channels, the GPIO IRQ handler, the exit spin lock), so another mode
 * can use Core 1 and PIO0. gc_memory_card_main() can be launched again.
 */
void gc_memory_card_stop(void) {
    if (memcard_running)
        return;

    multicore_reset_core1();
    critical_section_deinit(&exit_crit);
    gc_mc_bus_deinit();
}

/*
 * Asks for the card to leave the bus for a switch, at the next command
 * boundary between MMCE requests. True once it has: call again until then.
 * Does not wait, as Core 1 may be waiting for Core 0 in an MMCE block read.
 */
bool gc_memory_card_unplug(void) {
    if (!memcard_running)
        return true;
    if (card_wanted) {
        if (mmceman_cmd || gc_mmceman_block_is_exclusive())
            return false;
        card_wanted = false;
    }
    return !card_present;
}

/* Back on the bus once the card has loaded */
void gc_memory_card_plug(void) {
    card_wanted = true;
}

void gc_memory_card_enter(void) {
    if (memcard_running)
        return;

    card_wanted = true;
    atomic_thread_fence(memory_order_release);
    mc_enter_request = true;
    while (!mc_enter_response)
        tight_loop_contents();
    mc_enter_response = false;
    mc_enter_request = false;
    memcard_running = true;
}

bool __time_critical_func(gc_mc_card_present)(void) {
    return card_present;
}

void __time_critical_func(gc_mc_service_completion)(void) {
    service_completion();
}
