#include "card_emu/gc_mc_data_interface.h"
#include "card_emu/gc_memory_card.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "gc_cardman.h"
#include "debug.h"
#include "hardware/gpio.h"
#include "hardware/timer.h"
#include "hardware/clocks.h"
#include "hardware/structs/iobank0.h"

#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "pico/critical_section.h"
#include "pico/multicore.h"
#include "pico.h"
#include "gc_mc_internal.h"
#include "gc_unlock.h"
#include "gc_mc_spi.pio.h"
#include "pico/time.h"

#include <settings.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#if LOG_LEVEL_GC_MC == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GC_MC, level, fmt, ##x)
#endif

static uint64_t gc_us_startup;

volatile int reset;
/* RX FIFO bytes of ended transactions (rx_ended), of which the handler still
 * running may read the first rx_left, see card_deselected(). rx_done: the
 * handler reads no more, the deselect drops them right away. */
static volatile uint8_t rx_ended, rx_left;
static volatile bool rx_done;

typedef struct {
    uint32_t offset;
    uint32_t sm;
} pio_t;

static pio_t cmd_reader, dat_writer, clock_probe, int_driver;

/*
 * The INT line (active low) is driven by the int_driver state machine, see
 * raise_interrupt(): low once the card is deselected, until the next select
 * or for at most 3 ms. The console latches the edge (EXIINT). Raised by
 * - MMCE: a block result is ready (mce_interrupt_pending, which tells the
 *   next MMCE command that a sector waits),
 * - memory card: an erase/write completes, while the host enabled it (0x81).
 *   Clear Status (0x89) only clears the status register's error bits.
 * Erase/write complete after a delay: the card reads busy until then
 * (completion_scheduled, see schedule_completion()).
 */
static bool interrupt_enabled, mce_interrupt_pending;
#define INT_TIMEOUT_US 3000u
static uint32_t int_timeout_count; /* int_driver loop: 2 cycles per count */
static bool completion_scheduled;
static uint32_t completion_deadline;
static uint8_t completion_result;
uint8_t card_state;

/* Sector of the MMCE block read waiting to be sent, and whether the block
 * read DMA is set up for it (see mc_block_dma_setup()) */
static uint8_t *block_buffer;
static bool block_dma_ready;

static dma_channel_config dma_wait_config, dma_write_config, dma_block_read_config;
static uint8_t _;


/*
 * Core 0 starts and stops the card emulation on Core 1 (gc_memory_card_enter()
 * and gc_memory_card_exit()). Core 1 only stops at a command boundary: Core 0
 * requests MC_EXIT_IDLE, Core 1 claims it as MC_EXIT_NOW in exit_at_idle()
 * once nothing is in flight, under exit_crit so that Core 0 cannot withdraw
 * the request at the same time. Every bus access checks for MC_EXIT_NOW.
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

uint dma_wait_chan;
uint dma_write_chan;
uint dma_block_read_chan;

static uint32_t __time_critical_func(exi_sm_mask)(void) {
    return (1u << cmd_reader.sm) | (1u << dat_writer.sm) | (1u << clock_probe.sm);
}

/*
 * The deselect IRQ (card_deselected) ends the transaction: it drops what is
 * left of it in the FIFOs and DMA channels and sets `reset`. Bus accesses
 * therefore check `reset` with interrupts off: otherwise a byte or DMA meant
 * for this transaction could land in the next one. A pending deselect IRQ
 * counts as deselected as well.
 */
static bool __time_critical_func(start_exi_dma)(uint32_t channels) {
    uint32_t irq_state = save_and_disable_interrupts();
    bool selected = !reset && mc_exit_request != MC_EXIT_NOW && !gpio_get(PIN_GC_SEL)
        && !(gpio_get_irq_event_mask(PIN_GC_SEL) & GPIO_IRQ_EDGE_RISE);
    if (selected)
        dma_start_channel_mask(channels);
    restore_interrupts(irq_state);
    return selected;
}

bool __time_critical_func(gc_mc_start_dma)(uint channel) {
    return start_exi_dma(1u << channel);
}

bool __time_critical_func(gc_mc_wait_dma)(uint channel) {
    while (dma_channel_is_busy(channel)) {
        if (mc_exit_request == MC_EXIT_NOW) {
            uint32_t irq_state = save_and_disable_interrupts();
            pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
            dma_channel_abort(channel);
            dma_channel_acknowledge_irq0(channel);
            restore_interrupts(irq_state);
            return false;
        }
        tight_loop_contents();
    }
    return dma_channel_hw_addr(channel)->transfer_count == 0;
}

static void __time_critical_func(stop_exi_dma)(uint channel, bool rx) {
    if (dma_channel_is_busy(channel)) {
        /* Let a complete RX payload finish copying after the last clock edge. */
        uint fifo_level = rx ? pio_sm_get_rx_fifo_level(pio0, cmd_reader.sm) : 0;
        if (rx && dma_channel_hw_addr(channel)->transfer_count <= fifo_level) {
            while (dma_channel_is_busy(channel))
                tight_loop_contents();
        } else {
            dma_channel_abort(channel);
        }
    }

    /* EXI channels do not enable completion IRQs. Discard RP2040-E13's flag. */
    dma_channel_acknowledge_irq0(channel);
}

static void __time_critical_func(stop_pio)(void) {
    pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
    stop_exi_dma(dma_wait_chan, true);
    stop_exi_dma(dma_write_chan, true);
    stop_exi_dma(dma_block_read_chan, false);
}

static void __time_critical_func(reset_pio)(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    stop_pio();

    pio_sm_clear_fifos(pio0, cmd_reader.sm);
    pio_sm_clear_fifos(pio0, dat_writer.sm);
    pio_interrupt_clear(pio0, 6);
    pio_restart_sm_mask(pio0, exi_sm_mask());

    pio_sm_exec(pio0, cmd_reader.sm, pio_encode_jmp(cmd_reader.offset));
    pio_sm_exec(pio0, dat_writer.sm, pio_encode_jmp(dat_writer.offset));
    pio_sm_exec(pio0, clock_probe.sm, pio_encode_jmp(clock_probe.offset));
    pio_enable_sm_mask_in_sync(pio0, exi_sm_mask());

    reset = 1;
    restore_interrupts(irq_state);
}

static void __time_critical_func(init_pio)(void) {

    /* Set all pins as floating inputs */
    gpio_set_dir(PIN_GC_SEL, 0);
    gpio_set_dir(PIN_GC_CLK, 0);
    gpio_set_dir(PIN_GC_DI, 0);
    gpio_set_dir(PIN_GC_DO, 0);
    gpio_disable_pulls(PIN_GC_SEL);
    gpio_disable_pulls(PIN_GC_CLK);
    gpio_disable_pulls(PIN_GC_DI);
    gpio_disable_pulls(PIN_GC_DO);

    cmd_reader.offset = pio_add_program(pio0, &cmd_reader_program);
    cmd_reader.sm = pio_claim_unused_sm(pio0, true);

    dat_writer.offset = pio_add_program(pio0, &dat_writer_program);
    dat_writer.sm = pio_claim_unused_sm(pio0, true);

    clock_probe.offset = pio_add_program(pio0, &clock_probe_program);
    clock_probe.sm = pio_claim_unused_sm(pio0, true);

    int_driver.offset = pio_add_program(pio0, &int_driver_program);
    int_driver.sm = pio_claim_unused_sm(pio0, true);

    cmd_reader_program_init(pio0, cmd_reader.sm, cmd_reader.offset);
    dat_writer_program_init(pio0, dat_writer.sm, dat_writer.offset);
    clock_probe_program_init(pio0, clock_probe.sm, clock_probe.offset);
    int_driver_program_init(pio0, int_driver.sm, int_driver.offset);
    int_timeout_count = clock_get_hz(clk_sys) / 1000000u * INT_TIMEOUT_US / 2u;

    gpio_init(PIN_GC_INT);
    gpio_init(PIN_MC_CONNECTED);
    gpio_set_dir(PIN_GC_INT, GPIO_OUT);
    gpio_set_dir(PIN_MC_CONNECTED, GPIO_OUT);

    gpio_put(PIN_GC_INT, 1);
    gpio_put(PIN_MC_CONNECTED, 0);

    dma_wait_chan = dma_claim_unused_channel(true);
    dma_wait_config = dma_channel_get_default_config(dma_wait_chan);
    channel_config_set_read_increment(&dma_wait_config, false);
    channel_config_set_write_increment(&dma_wait_config, false); // discard every clocked byte into one scratch location
    channel_config_set_transfer_data_size(&dma_wait_config, DMA_SIZE_8);
    channel_config_set_dreq(&dma_wait_config, pio_get_dreq(pio0, cmd_reader.sm, false));
    dma_channel_configure(
        dma_wait_chan,                 // Channel to be configured
        &dma_wait_config,         // The configuration we just created
        &_,            // Single byte destination address
        &pio0->rxf[cmd_reader.sm],  // Source address
        GC_MC_LATENCY_BYTES,                    // Number of transfers
        false                   // Start immediately
    );

    dma_write_chan = dma_claim_unused_channel(true);
    dma_write_config = dma_channel_get_default_config(dma_write_chan);
    channel_config_set_read_increment(&dma_write_config, false);
    channel_config_set_write_increment(&dma_write_config, true); // walk the destination buffer as bytes are captured
    channel_config_set_transfer_data_size(&dma_write_config, DMA_SIZE_8);
    channel_config_set_dreq(&dma_write_config, pio_get_dreq(pio0, cmd_reader.sm, false));
    dma_channel_configure(
        dma_write_chan,                 // Channel to be configured
        &dma_write_config,         // The configuration we just created
        &_,            // Single byte destination address
        &pio0->rxf[cmd_reader.sm],  // Source address
        128,                    // Number of transfers
        false                   // Start immediately
    );

    dma_block_read_chan = dma_claim_unused_channel(true);
    dma_block_read_config = dma_channel_get_default_config(dma_block_read_chan);
    channel_config_set_read_increment(&dma_block_read_config, true);
    channel_config_set_write_increment(&dma_block_read_config, false); // always write to the one PIO TX FIFO register
    channel_config_set_transfer_data_size(&dma_block_read_config, DMA_SIZE_8);
    channel_config_set_dreq(&dma_block_read_config, pio_get_dreq(pio0, dat_writer.sm, true));
    dma_channel_configure(
        dma_block_read_chan,                 // Channel to be configured
        &dma_block_read_config,         // The configuration we just created
        ((uint8_t*)&pio0->txf[dat_writer.sm])+3,            // Dest: top byte of the data writer's TX FIFO
        NULL,  // Source buffer, set per transfer
        512,                    // Number of transfers
        false                   // Start immediately
    );
}

/* Drop whatever is queued for MISO: the TX DMA, the FIFO and the rest of
 * the byte in the writer, which then waits for data at its byte loop */
static void __time_critical_func(flush_writer)(void) {
    stop_exi_dma(dma_block_read_chan, false);
    pio_sm_clear_fifos(pio0, dat_writer.sm);
    pio_sm_exec(pio0, dat_writer.sm, pio_encode_out(pio_null, 32));
    pio_sm_exec(pio0, dat_writer.sm, pio_encode_jmp(dat_writer.offset + dat_writer_wrap_target));
}

/*
 * SEL rising edge, the end of a transaction. Hosts select again right away:
 * libogc2 sends Clear Status 25-125 ns after the deselect of Read Status. So
 * nothing here may restart the state machines (a restart lost or garbled the
 * next command). They stay byte-aligned on their own: EXI always clocks whole
 * bytes, and cmd_reader only samples while selected.
 *
 * The RX FIFO keeps what the host clocked: the handler may not have read all
 * of it yet (a long command arrives in one transaction). Everything in there
 * belongs to the transaction that ended, the next command cannot be in there
 * yet: its first byte takes 8 clocks (500 ns at 16 MHz) after the select, and
 * this runs well before that. The handler can read these bytes still;
 * begin_transaction() drops the rest.
 */
static void __time_critical_func(card_deselected)(void) {
    iobank0_hw->intr[PIN_GC_SEL / 8] = GPIO_IRQ_EDGE_RISE << (4 * (PIN_GC_SEL % 8));
    stop_exi_dma(dma_wait_chan, true);
    stop_exi_dma(dma_write_chan, true);
    /* Overrun: nobody read the bytes clocked (replies), and cmd_reader holds
     * one more until there is room. Drop it all, as for a finished handler. */
    const uint32_t rx_stall = 1u << (PIO_FDEBUG_RXSTALL_LSB + cmd_reader.sm);
    bool stalled = pio0->fdebug & rx_stall;
    if (rx_done || stalled) {
        while (!pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm))
            (void)pio0->rxf[cmd_reader.sm];
        /* The stalled reader missed clock edges: it keeps part of a byte,
         * which would shift the next command (8B came in as 11 or 01, and
         * the host waited forever for that request's INT). Drop it unless
         * the next transaction started already: its bits are in there then. */
        if (stalled && gpio_get(PIN_GC_SEL))
            pio_sm_exec(pio0, cmd_reader.sm, pio_encode_mov(pio_isr, pio_null));
        /* Only now: a reader still stalled sets the flag again, and the next
         * deselect would drop the bytes of a handler still reading them */
        pio0->fdebug = rx_stall;
        rx_ended = 0;
        rx_left = 0;
    } else {
        rx_ended = (uint8_t)pio_sm_get_rx_fifo_level(pio0, cmd_reader.sm);
        /* Deselected again before the handler caught up: the newer bytes are not its */
        if (!reset)
            rx_left = rx_ended;
    }
    flush_writer();
    pio_sm_exec(pio0, dat_writer.sm, pio_encode_set(pio_pins, 1));
    reset = 1;
}

static inline uint8_t receive_byte(uint8_t *cmd) {
    uint32_t irq_state = save_and_disable_interrupts();
    bool ok = !reset || rx_left;
    if (ok)
        *cmd = (uint8_t)pio_sm_get(pio0, cmd_reader.sm);
    if (ok && reset) {
        rx_left--;
        rx_ended--;
    }
    restore_interrupts(irq_state);
    return ok ? RECEIVE_OK : RECEIVE_RESET;
}

/* After the deselect: drops what the last handler left unread */
static inline __attribute__((always_inline)) void begin_transaction(void) {
    /* Usually the deselect dropped them already. Clear rx_done last: a
     * deselect in between then drops the bytes of that transaction too. */
    if (!rx_ended) {
        reset = 0;
        rx_done = false;
        return;
    }
    uint32_t irq_state = save_and_disable_interrupts();
    for (; rx_ended && !pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm); rx_ended--)
        (void)pio0->rxf[cmd_reader.sm];
    rx_ended = 0;
    rx_left = 0;
    rx_done = false;
    reset = 0;
    restore_interrupts(irq_state);
}

uint8_t __time_critical_func(gc_receive)(uint8_t *cmd) {
    while (pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)) {
        if (reset || mc_exit_request == MC_EXIT_NOW)
            return RECEIVE_RESET;
    }
    return receive_byte(cmd);
}

/* Raise INT once. A raise still waiting in the FIFO covers this one too:
 * the host has not selected the card since. */
static void __time_critical_func(raise_interrupt)(void) {
    if (pio_sm_is_tx_fifo_empty(pio0, int_driver.sm))
        pio_sm_put(pio0, int_driver.sm, int_timeout_count);
}

/* Completes a scheduled erase/write; called from the loops that wait for
 * the host */
static void __time_critical_func(service_completion)(void) {
    if (completion_scheduled && (int32_t)(time_us_32() - completion_deadline) >= 0) {
        completion_scheduled = false;
        card_state = (card_state & (uint8_t)~CARD_BUSY) | CARD_READY | completion_result;
        if (interrupt_enabled)
            raise_interrupt();
    }
}

static void __time_critical_func(schedule_completion)(uint8_t result, uint32_t delay_us) {
    card_state = (card_state & (uint8_t)~CARD_READY) | CARD_BUSY;
    completion_result = result;
    completion_deadline = time_us_32() + delay_us;
    completion_scheduled = true;
    service_completion();
}

static bool __time_critical_func(wait_for_deselect)(void) {
    rx_done = true;
    while (!reset) {
        if (mc_exit_request == MC_EXIT_NOW)
            return false;
        tight_loop_contents();
    }
    return true;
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
    bool accepted = mc_exit_request == MC_EXIT_IDLE && pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm);
    if (accepted) {
        gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, false);
        pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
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
    if (!block_buffer && gc_mmceman_block_idle())
        raise_interrupt();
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
    if (card_present && (completion_scheduled || mmceman_cmd || block_buffer || !gc_mmceman_block_idle()))
        return;

    bool plugged = false;
    critical_section_enter_blocking(&exit_crit);
    if (card_present && !card_wanted && pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)) {
        card_present = false;
        gpio_put(PIN_MC_CONNECTED, 0);
    } else if (!card_present && card_wanted && gc_cardman_is_idle()) {
        card_present = plugged = true;
    }
    critical_section_exit(&exit_crit);
    if (plugged)
        plug_card();
}

uint8_t __time_critical_func(gc_receiveFirst)(uint8_t *cmd) {
    while (pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)) {
        service_completion();
        card_presence();
        if (mc_exit_request == MC_EXIT_NOW)
            return RECEIVE_EXIT;
        if (reset)
            return RECEIVE_RESET;
        if (mc_exit_request != MC_EXIT_NONE && exit_at_idle())
            return RECEIVE_EXIT;
    }
    return receive_byte(cmd);
}

void __time_critical_func(gc_mc_respond)(uint8_t ch) {
    while (pio_sm_is_tx_fifo_full(pio0, dat_writer.sm)) {
        if (reset || mc_exit_request == MC_EXIT_NOW)
            return;
    }
    uint32_t irq_state = save_and_disable_interrupts();
    if (!reset)
        pio_sm_put(pio0, dat_writer.sm, (uint32_t)ch << 24U);
    restore_interrupts(irq_state);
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

    dma_channel_configure(dma_write_chan, &dma_write_config, data, &pio0->rxf[cmd_reader.sm], sizeof(data), false);

    offset_u32 = (offset[3] << 17) | (offset[2] << 9) | ((offset[1] & 3u) << 7) | (offset[0] & 0x7F);

    if (!gc_mc_start_dma(dma_write_chan) || !gc_mc_wait_dma(dma_write_chan) || !wait_for_deselect())
        return;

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

    if (!wait_for_deselect())
        return;

    uint32_t addr = (page[1] << 17) | (page[0] << 9);
    bool erased = gc_mc_data_interface_erase(addr);
    schedule_completion(erased ? CARD_WRITE_DONE : CARD_ERASE_ERROR, 1000);
}


static void __time_critical_func(mc_get_dev_id)(void) {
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
    if (wait_for_deselect()) {
        mce_interrupt_pending = true;
        raise_interrupt();
    }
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
 * mc_main_loop() clears block_dma_ready for them. */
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
    while (pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)
           || ((pio0->irq & (1u << 6)) && pio_sm_get_rx_fifo_level(pio0, cmd_reader.sm) < 2)) {
        if (reset || mc_exit_request == MC_EXIT_NOW)
            return false;
    }
    block_dma_ready = false;
    return start_exi_dma(1u << dma_block_read_chan);
}

/* Another MCE command came instead: drop the queued sector from the writer */
static void __time_critical_func(mc_block_unqueue)(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    flush_writer();
    restore_interrupts(irq_state);
}

static void __time_critical_func(mc_block_read)(bool queued) {
    uint8_t _;
    gc_receiveOrNextCmd(&_);
    if (!block_buffer)
        return;

    if (!queued && !block_dma_ready)
        mc_block_dma_setup();
    block_dma_ready = false;
    if (!start_exi_dma((queued ? 0 : 1u << dma_block_read_chan) | (1u << dma_wait_chan))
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

    dma_channel_configure(dma_write_chan, &dma_write_config, buffer, &pio0->rxf[cmd_reader.sm], GC_PAGE_SIZE, false);
    if (!gc_mc_start_dma(dma_write_chan) || !gc_mc_wait_dma(dma_write_chan) || !wait_for_deselect())
        return;

    if (gc_mmceman_block_write_data())
        notify_mce();
}

static void __time_critical_func(mc_block_set_accessmode)(void) {
    uint8_t mode;
    if (gc_receive(&mode) != RECEIVE_OK || !wait_for_deselect())
        return;
    /* Refused while a card loads: Core 0 has the microSD for it */
    if (!card_present)
        return;

    /* No further EXI commands are admitted while Core 0 changes SD ownership. */
    block_buffer = NULL;
    gc_mmceman_block_cancel();
    bool exclusive = mode != 0;
    if (exclusive != gc_mmceman_block_is_exclusive()) {
        mmceman_mode = exclusive;
        gc_mmceman_post(MMCEMAN_CMDS_SET_ACCESS_MODE);
        while (mmceman_cmd == MMCEMAN_CMDS_SET_ACCESS_MODE) {
            service_completion();
            tight_loop_contents();
        }
        atomic_thread_fence(memory_order_acquire);
    }

    /* Leaving exclusive mode reloads the card: off the bus, then back with
     * INT asserted (mc_main). libogc2 keeps waiting through that (reattach),
     * so answer only then: the host's shutdown returns with the card ready. */
    bool switched = exclusive == gc_mmceman_block_is_exclusive();
    bool card_reload_pending = !exclusive && gc_cardman_needs_update();
    if (switched && !card_reload_pending)
        notify_mce();
}

static void __time_critical_func(mc_mce_cmd)(bool sector_ready) {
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
            mc_get_dev_id();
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


/* Next byte of a transaction while the card loads. False when deselected, on
 * exit, or once the card and the MMCE block layer are ready (mc_main_loop
 * takes over). */
static bool __time_critical_func(pre_loop_receive)(uint8_t *cmd) {
    while (pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)) {
        if (reset || mc_exit_request == MC_EXIT_NOW || (gc_cardman_is_idle() && gc_mmceman_block_idle()))
            return false;
    }
    return receive_byte(cmd) == RECEIVE_OK;
}

/*
 * Runs at boot while the memory card image is still loading: answers only
 * the device ID (memory card probe and MMCE Get Device ID), so a loader finds
 * the MMCE device before the memory card itself is available.
 */
static void __time_critical_func(mc_pre_loop)(void) {
    uint8_t cmd = 0;

    if (!wait_for_deselect())
        return;

    begin_transaction();

    if (!pre_loop_receive(&cmd))
        return;

    switch (cmd) {
        case GC_MC_PROBE_CMD:
            gc_mc_respond(0x00); // <-- MCP ID
            mc_get_dev_id();
            break;
        case GC_MCE_CMD_IDENTIFIER:
            if (!pre_loop_receive(&cmd))
                return;
            if (cmd == MCE_GET_DEV_ID)
                mc_get_dev_id();
            break;
        default:
            break;
    }
}


/* Without a card, for a select that started before presence dropped: MMCE,
 * and the device ID as while booting (mc_pre_loop()) */
static void __time_critical_func(mc_no_card_cmd)(uint8_t cmd, bool sector_ready) {
    switch (cmd) {
        case GC_MC_PROBE_CMD:
            gc_mc_respond(0x00); // <-- MCP ID
            mc_get_dev_id();
            break;
        case GC_MC_GET_CARD_STATE_CMD:
            /* Not busy: the Swiss MMCE patch waits for a busy card's INT */
            gc_mc_respond(0x00);
            gc_mc_respond(0x00);
            break;
        case GC_MCE_CMD_IDENTIFIER:
            mc_mce_cmd(sector_ready);
            break;
        default:
            break;
    }
}

/* Starts without the card: card_presence() plugs it once it has loaded */
static void __time_critical_func(mc_main_loop)(void) {
    mce_interrupt_pending = false;
    completion_scheduled = false;
    block_buffer = NULL;
    block_dma_ready = false;
    uint8_t cmd;
    uint8_t res;

    while (mc_exit_request != MC_EXIT_NOW) {
        /* Between commands: also take a pending exit while the console keeps
         * the card selected (switched off during a transaction) */
        rx_done = true;
        while (!reset) {
            if (mc_exit_request == MC_EXIT_NOW
                || (mc_exit_request != MC_EXIT_NONE && exit_at_idle()))
                return;
            service_completion();
            card_presence();
        }

        begin_transaction();

        res = gc_receiveFirst(&cmd);
        if (res == RECEIVE_EXIT)
            return;
        if (res == RECEIVE_RESET)
            continue;

        /* The ready sector is for the next MMCE command: memory card commands
         * may come in between (a game's, while Swiss's MMCE patch goes on
         * without the EXI lock its card library holds) */
        bool sector_ready = false;
        if (cmd == GC_MCE_CMD_IDENTIFIER) {
            sector_ready = mce_interrupt_pending;
            mce_interrupt_pending = false;
        }
        service_completion();
        if (!card_present) {
            mc_no_card_cmd(cmd, sector_ready);
            continue;
        }
        /* An unlock is a series of reads: any other memory card command
         * ends it. Not the ID probe or MMCE requests: the MMCE driver uses
         * them while the game's card library waits for its DSP mid-unlock. */
        if (cmd != GC_MC_READ_CMD && cmd != GC_MC_PROBE_CMD && cmd != GC_MCE_CMD_IDENTIFIER)
            unlock_stage = 0;
        /* These reuse the MMCE block read's DMA channels */
        if (cmd == GC_MC_PROBE_CMD || cmd == GC_MC_READ_CMD)
            block_dma_ready = false;
        switch (cmd) {
            case GC_MC_PROBE_CMD:
                //gc_mc_respond(0xFF); // <-- this is second byte of the response already
                mc_probe();
                break;
            case GC_MC_READ_CMD:
                gc_mc_read();
                break;
            case GC_MC_INTERRUPT_ENABLE_CMD: {
                uint8_t enable;
                if (gc_receive(&enable) == RECEIVE_OK) {
                    interrupt_enabled = (enable & 1u) != 0;
                }
                break;
            }
            case GC_MC_GET_CARD_STATE_CMD: // Get card state
                // GC is already transferring second byte - we need to respond with 3rd byte
                gc_mc_respond(card_state);
                gc_mc_respond(card_state);
                break;
            case GC_MC_VENDOR_ID_CMD: // Vendor ID, wii only
                //gc_mc_respond(0xFF); // <-- this is second byte of the response already
                gc_receiveOrNextCmd(&_);
                gc_mc_respond(0x01); // out byte 3
                gc_mc_respond(0x01); // out byte 4
                break;
            case GC_MC_CLEAR_CARD_STATE_CMD: // Clear card state
                card_state &= CARD_UNLOCKED | CARD_BUSY | CARD_READY;
                break;
            case GC_MCE_CMD_IDENTIFIER:
                mc_mce_cmd(sector_ready);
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
                //DPRINTF("Unknown command: %02x ", cmd);
                break;
        }
    }
}
/* INT back to Core 1 (SIO), released */
static void __time_critical_func(int_to_sio)(void) {
    pio_sm_set_enabled(pio0, int_driver.sm, false);
    gpio_put(PIN_GC_INT, 1);
    gpio_set_dir(PIN_GC_INT, GPIO_OUT);
    gpio_set_function(PIN_GC_INT, GPIO_FUNC_SIO);
}

/* int_driver takes INT, released, with no raise pending */
static void __time_critical_func(int_to_pio)(void) {
    pio_sm_set_enabled(pio0, int_driver.sm, false);
    pio_sm_clear_fifos(pio0, int_driver.sm);
    pio_sm_restart(pio0, int_driver.sm);
    pio_sm_exec(pio0, int_driver.sm, pio_encode_jmp(int_driver.offset + int_driver_offset_idle));
    pio_sm_set_pins_with_mask(pio0, int_driver.sm, 1u << PIN_GC_INT, 1u << PIN_GC_INT);
    pio_sm_set_consecutive_pindirs(pio0, int_driver.sm, PIN_GC_INT, 1, true);
    pio_gpio_init(pio0, PIN_GC_INT);
    pio_sm_set_enabled(pio0, int_driver.sm, true);
}

static void __time_critical_func(start_exi)(bool present) {
    int_to_pio();
    gpio_acknowledge_irq(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE);
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, true);
    reset_pio();
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, true);
    gpio_put(PIN_MC_CONNECTED, present);
}

static void __time_critical_func(stop_exi)(void) {
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, false);
    stop_pio();
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, false);
    gpio_put(PIN_MC_CONNECTED, 0);
    int_to_sio();
}

static void __no_inline_not_in_flash_func(mc_main)(void) {
    bool initial_boot = true;
    while (1) {
        while (!mc_enter_request)
            tight_loop_contents();
        atomic_thread_fence(memory_order_acquire);
        mc_enter_response = true;
        while (mc_enter_request)
            tight_loop_contents();

        if (initial_boot) {
            start_exi(true);
            while (mc_exit_request != MC_EXIT_NOW
                   && (!gc_cardman_is_idle() || !gc_mmceman_block_idle()))
                mc_pre_loop();
            stop_exi();
            initial_boot = false;
            sleep_ms(10);
        }

        /* MMCE right away, the card once it has loaded */
        card_present = false;
        if (mc_exit_request != MC_EXIT_NOW) {
            start_exi(false);
            mc_main_loop();
        }

        stop_exi();
        psram_wait_for_dma();
        log(LOG_TRACE, "%s exit\n", __func__);
        atomic_thread_fence(memory_order_release);
        mc_exit_response = true;
        /* Keep the GC PIO and DMA allocation for the next card. */
    }
}

void gc_memory_card_main(void) {
    multicore_lockout_victim_init();
    init_pio();
    gpio_set_dir(PIN_GC_INT, true);
    gpio_put(PIN_GC_INT, 1);
    gpio_set_drive_strength(PIN_GC_INT, GPIO_DRIVE_STRENGTH_12MA);

    gc_us_startup = time_us_64();
    log(LOG_TRACE, "Secondary core!\n");

    /* Core 1 owns IO_IRQ_BANK0 while the card runs (as SDGecko Mode does) */
    irq_set_exclusive_handler(IO_IRQ_BANK0, card_deselected);
    irq_set_enabled(IO_IRQ_BANK0, true);
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, false);
    critical_section_init(&exit_crit);

    gpio_set_slew_rate(PIN_GC_DO, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_GC_DO, GPIO_DRIVE_STRENGTH_12MA);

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

    irq_remove_handler(IO_IRQ_BANK0, card_deselected);
    critical_section_deinit(&exit_crit);

    pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, false);
    pio_remove_program(pio0, &cmd_reader_program, cmd_reader.offset);
    pio_remove_program(pio0, &dat_writer_program, dat_writer.offset);
    pio_remove_program(pio0, &clock_probe_program, clock_probe.offset);
    pio_sm_unclaim(pio0, cmd_reader.sm);
    pio_sm_unclaim(pio0, dat_writer.sm);
    pio_sm_unclaim(pio0, clock_probe.sm);
    int_to_sio();
    pio_remove_program(pio0, &int_driver_program, int_driver.offset);
    pio_sm_unclaim(pio0, int_driver.sm);

    const uint channels[] = {dma_wait_chan, dma_write_chan, dma_block_read_chan};
    for (unsigned i = 0; i < sizeof(channels) / sizeof(channels[0]); ++i) {
        dma_channel_abort(channels[i]);
        dma_channel_acknowledge_irq0(channels[i]);
        dma_channel_unclaim(channels[i]);
    }

    gpio_put(PIN_MC_CONNECTED, 0);
    gpio_put(PIN_GC_INT, 1);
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
