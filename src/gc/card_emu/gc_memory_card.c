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
#include "hardware/watchdog.h"

#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "pico/multicore.h"
#include "pico/platform.h"
#include "gc_mc_internal.h"
#include "gc_unlock.h"
#include "gc_mc_spi.pio.h"
#include "pico/time.h"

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
/* The handler reads no more of the transaction: the deselect drops what is
 * left in the RX FIFO, also commands the host sends while the handler waits
 * (an SD read), which would otherwise fill it. */
static volatile bool rx_done;

typedef struct {
    uint32_t offset;
    uint32_t sm;
} pio_t;

static pio_t cmd_reader, dat_writer, clock_probe, int_driver;
static uint8_t interrupt_enable = 0;
uint8_t card_state;

static dma_channel_config dma_wait_config, dma_write_config, dma_block_read_config;
static uint8_t _;

/*
 * Core 0 puts the card on the bus (gc_memory_card_enter()) and takes it off
 * (gc_memory_card_exit()): for a card switch while the next image loads, or
 * before Core 1 is stopped. Core 0 sets card_wanted, Core 1 follows in
 * mc_main(): mc_main_loop() returns at a command boundary (switch_requested()),
 * presence goes low, and mc_off_loop() waits until the card is wanted back
 * and has loaded. The console does not select a device whose presence line
 * is low, MMCE included: presence only drops between MMCE requests, and the
 * host's MMCE driver waits for it to come back.
 */
static volatile bool card_wanted, card_present;
/* Core 0 waits no longer for the console, see gc_memory_card_exit() */
static volatile bool exit_forced;
/* From a command's first byte until its transaction has ended, see
 * gc_receiveFirst() */
static bool transaction_open;

/*
 * The INT line (active low) is driven by the int_driver state machine, see
 * raise_interrupt(): a pulse once the card is deselected (INT_PULSE_US). The
 * console latches the edge (EXIINT). Raised by
 * - MMCE: a block result is ready (mce_interrupt_pending, which tells the
 *   next MMCE command that a sector waits),
 * - memory card: an erase/write completes, while the host enabled it (0x81).
 *   Clear Status (0x89) only clears the status register's error bits.
 * Erase/write complete after a delay: the card reads busy until a timer
 * alarm completes them (completion_scheduled, see schedule_interrupt()).
 */
static bool mce_interrupt_pending;
static volatile bool completion_scheduled;
static uint8_t completion_result;
static uint completion_alarm;

/* Sector of the MMCE block read waiting to be sent, and whether the block
 * read DMA is set up for it (see mc_block_dma_setup()) */
static uint8_t *block_buffer = NULL;
static bool block_dma_ready;

uint DMA_WAIT_CHAN;
uint DMA_WRITE_CHAN;
uint DMA_BLOCK_READ_CHAN;

static uint32_t __time_critical_func(exi_sm_mask)(void) {
    return (1u << cmd_reader.sm) | (1u << dat_writer.sm) | (1u << clock_probe.sm);
}

/*
 * The deselect IRQ (card_deselected) ends the transaction: it stops the DMA
 * channels and sets `reset`. Bus accesses therefore check `reset` with
 * interrupts off: otherwise a byte or DMA meant for this transaction could
 * land in the next one. A pending deselect IRQ counts as deselected as well.
 */
static bool __time_critical_func(start_exi_dma)(uint32_t channels) {
    uint32_t irq_state = save_and_disable_interrupts();
    bool selected = !reset && !gpio_get(PIN_GC_SEL)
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
    /* The deselect stops the channel (card_deselected()), a forced exit only
     * sets reset */
    while (dma_channel_is_busy(channel) && !reset)
        tight_loop_contents();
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

static void __time_critical_func(reset_pio)(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    pio_sm_set_enabled(pio0, int_driver.sm, false);
    pio_sm_clear_fifos(pio0, int_driver.sm);
    pio_sm_restart(pio0, int_driver.sm);
    pio_sm_exec(pio0, int_driver.sm, pio_encode_jmp(int_driver.offset));
    pio_sm_set_pins_with_mask(pio0, int_driver.sm, 1u << PIN_GC_INT, 1u << PIN_GC_INT);
    pio_sm_set_enabled(pio0, int_driver.sm, true);
    
    pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
    stop_exi_dma(DMA_WAIT_CHAN, true);
    stop_exi_dma(DMA_WRITE_CHAN, true);
    stop_exi_dma(DMA_BLOCK_READ_CHAN, false);
    pio_restart_sm_mask(pio0, exi_sm_mask());

    pio_sm_exec(pio0, cmd_reader.sm, pio_encode_jmp(cmd_reader.offset + cmd_reader_wrap_target));
    pio_sm_exec(pio0, dat_writer.sm, pio_encode_jmp(dat_writer.offset));
    pio_sm_exec(pio0, clock_probe.sm, pio_encode_jmp(clock_probe.offset));

    pio_sm_clear_fifos(pio0, cmd_reader.sm);
    pio_sm_clear_fifos(pio0, dat_writer.sm);
    pio_interrupt_clear(pio0, 6);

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

    /* INT is int_driver's until gc_memory_card_unload(), released meanwhile */
    pio_gpio_init(pio0, PIN_GC_INT);
    pio_sm_set_enabled(pio0, int_driver.sm, true);
    gpio_init(PIN_MC_CONNECTED);
    gpio_set_dir(PIN_MC_CONNECTED, GPIO_OUT);

    gpio_put(PIN_MC_CONNECTED, 0);

    DMA_WAIT_CHAN = dma_claim_unused_channel(true);
    dma_wait_config = dma_channel_get_default_config(DMA_WAIT_CHAN);
    channel_config_set_read_increment(&dma_wait_config, false);
    channel_config_set_write_increment(&dma_wait_config, false); // discard every clocked byte into one scratch location
    channel_config_set_transfer_data_size(&dma_wait_config, DMA_SIZE_8);
    channel_config_set_dreq(&dma_wait_config, pio_get_dreq(pio0, cmd_reader.sm, false));
    dma_channel_configure(
        DMA_WAIT_CHAN,                 // Channel to be configured
        &dma_wait_config,         // The configuration we just created
        &_,            // Single byte destination address
        &pio0->rxf[cmd_reader.sm],  // Source address
        GC_MC_LATENCY_BYTES,                    // Number of transfers
        false                   // Start immediately
    );

    DMA_WRITE_CHAN = dma_claim_unused_channel(true);
    dma_write_config = dma_channel_get_default_config(DMA_WRITE_CHAN);
    channel_config_set_read_increment(&dma_write_config, false);
    channel_config_set_write_increment(&dma_write_config, true); // walk the destination buffer as bytes are captured
    channel_config_set_transfer_data_size(&dma_write_config, DMA_SIZE_8);
    channel_config_set_dreq(&dma_write_config, pio_get_dreq(pio0, cmd_reader.sm, false));
    dma_channel_configure(
        DMA_WRITE_CHAN,                 // Channel to be configured
        &dma_write_config,         // The configuration we just created
        &_,            // Single byte destination address
        &pio0->rxf[cmd_reader.sm],  // Source address
        128,                    // Number of transfers
        false                   // Start immediately
    );

    DMA_BLOCK_READ_CHAN = dma_claim_unused_channel(true);
    dma_block_read_config = dma_channel_get_default_config(DMA_BLOCK_READ_CHAN);
    channel_config_set_read_increment(&dma_block_read_config, true);
    channel_config_set_write_increment(&dma_block_read_config, false); // always write to the one PIO TX FIFO register
    channel_config_set_transfer_data_size(&dma_block_read_config, DMA_SIZE_8);
    channel_config_set_dreq(&dma_block_read_config, pio_get_dreq(pio0, dat_writer.sm, true));
    dma_channel_configure(
        DMA_BLOCK_READ_CHAN,                 // Channel to be configured
        &dma_block_read_config,         // The configuration we just created
        ((uint8_t*)&pio0->txf[dat_writer.sm])+3,            // Dest: top byte of the data writer's TX FIFO
        NULL,  // Source buffer, set per transfer
        512,                    // Number of transfers
        false                   // Start immediately
    );
}

/* Drop whatever is queued for MISO: the TX DMA, the FIFO and the byte in the
 * writer. The restarted writer drives DO high and waits for data. */
static void __time_critical_func(restart_writer)(void) {
    stop_exi_dma(DMA_BLOCK_READ_CHAN, false);
    pio_sm_clear_fifos(pio0, dat_writer.sm);
    pio_sm_restart(pio0, dat_writer.sm);
    pio_sm_exec(pio0, dat_writer.sm, pio_encode_jmp(dat_writer.offset));
}

/* Drops what is left in the RX FIFO, all at once (cmd_reader's TX FIFO is
 * unused) */
static void __time_critical_func(drop_rx)(void) {
    pio_sm_clear_fifos(pio0, cmd_reader.sm);
}

/* Every transaction starts with a whole byte: the probe goes back to waiting
 * for the select, the reader drops a partial byte. A console switched off
 * within a byte leaves both in the middle of it. Not once selected again, the
 * next transaction may be clocking already. */
static void __time_critical_func(align_bytes)(void) {
    if (!gpio_get(PIN_GC_SEL))
        return;
    pio_sm_exec(pio0, clock_probe.sm, pio_encode_jmp(clock_probe.offset));
    pio_sm_exec(pio0, cmd_reader.sm, pio_encode_mov(pio_isr, pio_null));
}

/*
 * SEL rising edge, the end of a transaction. Restarts the writer; cmd_reader
 * keeps running: hosts select again right away (libogc2 sends Clear Status
 * 25-125 ns after the deselect of Read Status), and the reader only samples
 * while selected, so the next command arrives whole.
 *
 * The RX FIFO keeps what the host clocked: the handler may still read the
 * last bytes of its command. Once it reads no more (rx_done), the rest is
 * dropped here, see gc_receiveFirst().
 */
static void __time_critical_func(card_deselected)(void) {
    iobank0_hw->intr[PIN_GC_SEL / 8] = GPIO_IRQ_EDGE_RISE << (4 * (PIN_GC_SEL % 8));
    stop_exi_dma(DMA_WAIT_CHAN, true);
    stop_exi_dma(DMA_WRITE_CHAN, true);
    if (rx_done)
        drop_rx();
    restart_writer();
    align_bytes();
    reset = 1;
}

uint8_t __time_critical_func(gc_receive)(uint8_t *cmd) {
    while (pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)) {
        if (reset) {
            return RECEIVE_RESET;
        }
    }
    (*cmd) = (uint8_t)pio_sm_get(pio0, cmd_reader.sm);
    return RECEIVE_OK;
}

static bool switch_requested(void);

/*
 * The next command's first byte: waits for the end of the last transaction
 * (the host may keep the card selected, e.g. switched off mid-transaction),
 * drops what its handler left unread, then waits for the select.
 * RECEIVE_EXIT when the card is to go off or back on the bus meanwhile
 * (switch_requested()): a later call goes on waiting. RECEIVE_RESET for a
 * transaction without bytes.
 */
uint8_t __time_critical_func(gc_receiveFirst)(uint8_t *cmd) {
    if (transaction_open) {
        uint32_t irq_state = save_and_disable_interrupts();
        /* The handler returned after the deselect: drop the rest of its transaction */
        if (reset)
            drop_rx();
        rx_done = true;
        restore_interrupts(irq_state);
        while (!reset) {
            if (switch_requested())
                return RECEIVE_EXIT;
        }

        irq_state = save_and_disable_interrupts();
        reset = 0;
        rx_done = false;
        restore_interrupts(irq_state);
        transaction_open = false;
    }

    while (pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)) {
        if (switch_requested())
            return RECEIVE_EXIT;
        if (reset) {
            transaction_open = true;
            return RECEIVE_RESET;
        }
    }
    transaction_open = true;
    (*cmd) = (uint8_t)pio_sm_get(pio0, cmd_reader.sm);
    return RECEIVE_OK;
}

void __time_critical_func(gc_mc_respond)(uint8_t ch) {
    while (pio_sm_is_tx_fifo_full(pio0, dat_writer.sm)) {
        if (reset)
            return;
    }
    uint32_t irq_state = save_and_disable_interrupts();
    if (!reset)
        pio_sm_put(pio0, dat_writer.sm, (uint32_t)ch << 24U);
    restore_interrupts(irq_state);
}

/*
 * A long reply follows that the handler does not read: parks cmd_reader
 * until the deselect, so the clocked bytes cannot fill the RX FIFO. Overrun,
 * the reader lost clock edges and kept part of a byte, which shifted the next
 * command. Parked, nothing arrives until the deselect: the partial byte (ISR)
 * and the bytes already received go right away. Only with at least a byte
 * still to come: parked right at the deselect, the reader could miss a
 * reselect (24 ns).
 * Short replies (up to 8 bytes) fit into the FIFO.
 */
static void __time_critical_func(park_reader)(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    if (!reset && !gpio_get(PIN_GC_SEL) && !(gpio_get_irq_event_mask(PIN_GC_SEL) & GPIO_IRQ_EDGE_RISE)) {
        pio_sm_exec(pio0, cmd_reader.sm, pio_encode_jmp(cmd_reader.offset + cmd_reader_offset_skip));
        pio_sm_exec(pio0, cmd_reader.sm, pio_encode_mov(pio_isr, pio_null));
        drop_rx();
    }
    restore_interrupts(irq_state);
}

/* The handler reads no more of this transaction: waits for its end */
static void __time_critical_func(wait_for_deselect)(void) {
    rx_done = true;
    while (!reset)
        tight_loop_contents();
}

/* ------------------------------------------------- interrupt and busy state */

/* Raise INT once. A raise still waiting in the FIFO covers this one too:
 * its pulse comes after this call. */
static void __time_critical_func(raise_interrupt)(void) {
    if (pio_sm_is_tx_fifo_empty(pio0, int_driver.sm))
        pio_sm_put(pio0, int_driver.sm, 0);
}

/* Completes an erase/write: the completion alarm's IRQ on Core 1, or
 * schedule_interrupt() right away */
static void __time_critical_func(trigger_scheduled_interrupt)(void) {
    timer_hw->intr = 1u << completion_alarm;
    card_state = (card_state & (uint8_t)~CARD_BUSY) | CARD_READY | completion_result;
    completion_scheduled = false;
    if (interrupt_enable & 0x01)
        raise_interrupt();
}

/* The card reads busy for delay_us, then the erase/write completes with
 * result and INT (while enabled, 0x81) */
static void __time_critical_func(schedule_interrupt)(uint8_t result, uint32_t delay_us) {
    completion_result = result;
    if (!delay_us) {
        trigger_scheduled_interrupt();
        return;
    }
    uint32_t irq_state = save_and_disable_interrupts();
    card_state = (card_state & (uint8_t)~CARD_READY) | CARD_BUSY;
    completion_scheduled = true;
    timer_hw->alarm[completion_alarm] = time_us_32() + delay_us;
    restore_interrupts(irq_state);
}

/* MMCE: the result is ready. int_driver holds the pulse until the host has
 * deselected; the next MMCE command reads mce_interrupt_pending. */
static void __time_critical_func(notify_mce)(void) {
    mce_interrupt_pending = true;
    raise_interrupt();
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

/* ---------------------------------------------------------- card presence */

/* The card is (back) on the bus, freshly loaded */
static void __time_critical_func(plug_card)(void) {
    bool flashIdChanged = mc_unlock_update_flash_id();
    card_present = true;
    mc_generateId();
    card_state = CARD_READY | (flashIdChanged ? 0 : CARD_UNLOCKED);
    unlock_stage = 0;
    interrupt_enable = 0;
    gpio_put(PIN_MC_CONNECTED, 1);
    /* libogc2 waits for this INT after leaving exclusive mode. Not during an
     * MMCE block read: the host would take it for the next sector. */
    if (!block_buffer && gc_mmceman_block_idle())
        raise_interrupt();
}

static void __time_critical_func(unplug_card)(void) {
    psram_wait_for_dma(); /* Core 1 may be stopped once off the bus */
    if (exit_forced) {
        /* What the console left behind */
        block_buffer = NULL;
        block_dma_ready = false;
        gc_mmceman_block_cancel();
        reset_pio();
        transaction_open = true;
    }
    card_present = false;
    gpio_put(PIN_MC_CONNECTED, 0);
}

/*
 * Whether Core 1 leaves its loop for the card to follow card_wanted, between
 * commands. Off the bus with no erase/write busy and no MMCE block transfer
 * under way (its next command could not reach the card) unless the exit is
 * forced, and with no command bytes waiting: a host that checks presence after
 * sending knows its command arrived. Back on once the card has loaded.
 */
static bool __time_critical_func(switch_requested)(void) {
    if (card_present == card_wanted)
        return false;
    if (!card_present)
        return gc_cardman_is_idle();
    return !completion_scheduled && (exit_forced || (!block_buffer && gc_mmceman_block_idle()))
        && pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm);
}

/* ------------------------------------------------------- memory card commands */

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
    dma_channel_set_read_addr(DMA_BLOCK_READ_CHAN, mc_probe_id, false);
    dma_channel_set_trans_count(DMA_BLOCK_READ_CHAN, sizeof(mc_probe_id), false);
    gc_mc_start_dma(DMA_BLOCK_READ_CHAN);
    log(LOG_TRACE, "Probe!\n");
}



static void __time_critical_func(gc_mc_read)(void) {
    uint8_t offset[4] = {};
    uint32_t offset_u32 = 0U;

    gc_receiveOrNextCmd(&offset[0]);
    gc_receiveOrNextCmd(&offset[1]);
    gc_receiveOrNextCmd(&offset[2]);
    gc_receiveOrNextCmd(&offset[3]);

    dma_channel_set_trans_count(DMA_WAIT_CHAN, GC_MC_LATENCY_BYTES, false);
    if (!gc_mc_start_dma(DMA_WAIT_CHAN))
        return;
    offset_u32 = gc_mc_read_offset(offset);

    /* Unlock messages, see gc_unlock.c. Other reads are served whether the
     * card is unlocked or not: the console reads 0xFF as status when it
     * loses the status read, then takes the card for unlocked. */
    if (gc_mc_is_unlock_start(offset_u32)) {
        card_state = CARD_READY;
        mc_unlock_stage_0(offset_u32 << 12);
        return;
    }
    if (unlock_stage != 0) {
        mc_unlock();
        /* The rest of the message is not read */
        if (gc_mc_wait_dma(DMA_WAIT_CHAN))
            park_reader();
        return;
    }

    // Setup data read
    log(LOG_TRACE, "Offset : %04x Test Offset: %04x\n", offset_u32, offset_u32 << 12);
    log(LOG_TRACE, "Raw: %02x %02x %02x %02x\n", offset[0], offset[1], offset[2], offset[3]);
    gc_mc_data_interface_setup_read_page(offset_u32 / GC_PAGE_SIZE, true);

    volatile gc_mcdi_page_t *page = gc_mc_data_interface_get_page();
    bool available = page->page_state == PAGE_DATA_AVAILABLE;
    if (available) {
        dma_channel_set_read_addr(DMA_BLOCK_READ_CHAN, page->data, false);
        dma_channel_set_trans_count(DMA_BLOCK_READ_CHAN, GC_PAGE_SIZE, false);
    } else {
        log(LOG_ERROR, "%s: page %u not available\n", __func__, offset_u32 / GC_PAGE_SIZE);
    }
    if (gc_mc_wait_dma(DMA_WAIT_CHAN) && (!available || gc_mc_start_dma(DMA_BLOCK_READ_CHAN)))
        park_reader();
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

    dma_channel_configure(DMA_WRITE_CHAN, &dma_write_config, data, &pio0->rxf[cmd_reader.sm], sizeof(data), false);

    offset_u32 = (offset[3] << 17) | (offset[2] << 9) | ((offset[1] & 3u) << 7) | (offset[0] & 0x7F);

    if (!gc_mc_start_dma(DMA_WRITE_CHAN) || !gc_mc_wait_dma(DMA_WRITE_CHAN))
        return;
    wait_for_deselect();

    bool written = gc_mc_data_interface_write_mc(offset_u32, data, sizeof(data));
    schedule_interrupt(written ? CARD_WRITE_DONE : CARD_PROGRAM_ERROR,
                        gc_cardman_get_card_enc() ? 1000 : 0);
}


static void __time_critical_func(mc_erase_sector)(void) {
    if (!gc_cardman_is_accessible())
        return;

    uint8_t page[2] = {};
    gc_receiveOrNextCmd(&page[1]);
    gc_receiveOrNextCmd(&page[0]);

    wait_for_deselect();

    uint32_t offset_u32 = (page[1] << 17) | (page[0] << 9);
    bool erased = gc_mc_data_interface_erase(offset_u32);
    schedule_interrupt(erased ? CARD_WRITE_DONE : CARD_ERASE_ERROR, 1000);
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
/* Takes all 64 bytes: libogc2 sends them all */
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
}

static void __time_critical_func(mc_get_game_name)(void) {
    uint8_t i = 0;
    uint8_t _;
    (void)gc_receive(&_);
    park_reader();
    while (name[i] != 0x00 && i < 64) {
        gc_mc_respond(name[i++]);
    }
    for (; i < 64; i++) {
        gc_mc_respond(0x00);
    }
    gc_mc_respond(0x00);
    log(LOG_INFO, "Get Game Name: %s\n", name);
}

/* ------------------------------------------------------- MMCE block commands */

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

/* Memory card probes and reads reuse its channel, which makes this stale:
 * mc_main_loop() clears block_dma_ready for them. */
static void __time_critical_func(mc_block_dma_setup)(void) {
    dma_channel_set_read_addr(DMA_BLOCK_READ_CHAN, block_buffer, false);
    dma_channel_set_trans_count(DMA_BLOCK_READ_CHAN, GC_PAGE_SIZE, false);
    block_dma_ready = true;
}

static void __time_critical_func(mc_block_read_ready)(void) {
    rx_done = true;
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
        if (reset)
            return false;
    }
    block_dma_ready = false;
    return start_exi_dma(1u << DMA_BLOCK_READ_CHAN);
}

/* Another MCE command came instead: drop the queued sector from the writer */
static void __time_critical_func(mc_block_unqueue)(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    restart_writer();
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
    if (!queued && !gc_mc_start_dma(DMA_BLOCK_READ_CHAN))
        return;
    park_reader();
    /* The host deselects once it has the sector. Cut short, the deselect
     * stopped the DMA: the sector is sent again. */
    wait_for_deselect();
    if (dma_channel_hw_addr(DMA_BLOCK_READ_CHAN)->transfer_count != 0)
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

    dma_channel_configure(DMA_WRITE_CHAN, &dma_write_config, buffer, &pio0->rxf[cmd_reader.sm], GC_PAGE_SIZE, false);
    if (!gc_mc_start_dma(DMA_WRITE_CHAN) || !gc_mc_wait_dma(DMA_WRITE_CHAN))
        return;
    wait_for_deselect();

    if (gc_mmceman_block_write_data())
        notify_mce();
}

static void __time_critical_func(mc_block_set_accessmode)(void) {
    uint8_t mode;
    if (gc_receive(&mode) != RECEIVE_OK)
        return;
    wait_for_deselect();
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
        while (mmceman_cmd == MMCEMAN_CMDS_SET_ACCESS_MODE)
            tight_loop_contents();
        atomic_thread_fence(memory_order_acquire);
    }

    /* Leaving exclusive mode reloads the card: off the bus, then back with
     * INT asserted (plug_card()). libogc2 keeps waiting through that
     * (reattach), so answer only then: the host's shutdown returns with the
     * card ready. */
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

/* The ready sector is for the next MMCE command: memory card commands may
 * come in between */
static bool __time_critical_func(take_sector_ready)(uint8_t cmd) {
    if (cmd != GC_MCE_CMD_IDENTIFIER)
        return false;
    bool ready = mce_interrupt_pending;
    mce_interrupt_pending = false;
    return ready;
}

/*
 * Off the bus (card switch): only a select that started before presence
 * dropped gets here. Answers the device ID, reads not busy (the Swiss MMCE
 * patch waits for a busy card's INT), and MMCE goes on.
 */
static void __time_critical_func(mc_no_card_cmd)(uint8_t cmd, bool sector_ready) {
    switch (cmd) {
        case GC_MC_PROBE_CMD:
            gc_mc_respond(0x00); // <-- MCP ID
            mc_get_dev_id();
            break;
        case GC_MC_GET_CARD_STATE_CMD:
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

/* ------------------------------------------------------------------ loops */

/* Power-on, while the image loads: presence high, so that a loader finds the
 * MMCE device early. Answers the probe and the MMCE device ID only. */
static void __time_critical_func(mc_pre_loop)(void) {
    uint8_t cmd = 0;

    if (gc_receiveFirst(&cmd) != RECEIVE_OK)
        return;

    switch (cmd) {
        case GC_MC_PROBE_CMD:
            gc_mc_respond(0x00); // <-- MCP ID
            mc_get_dev_id();
            break;
        case GC_MCE_CMD_IDENTIFIER:
            if (gc_receive(&cmd) == RECEIVE_OK && cmd == MCE_GET_DEV_ID)
                mc_get_dev_id();
            break;
        default:
            break;
    }
}

/* Off the bus, until the card is wanted back and has loaded */
static void __time_critical_func(mc_off_loop)(void) {
    uint8_t cmd;
    uint8_t res;

    while (1) {
        cmd = 0;
        res = gc_receiveFirst(&cmd);
        if (res == RECEIVE_EXIT)
            return;
        if (res == RECEIVE_OK)
            mc_no_card_cmd(cmd, take_sector_ready(cmd));
    }
}

/* On the bus, until Core 0 wants the card off */
static void __time_critical_func(mc_main_loop)(void) {
    uint8_t cmd;
    uint8_t res;

    while (1) {
        cmd = 0;
        res = gc_receiveFirst(&cmd);
        if (res == RECEIVE_EXIT)
            return;
        if (res != RECEIVE_OK)
            continue;

        bool sector_ready = take_sector_ready(cmd);

        /* An unlock is a series of reads: any other memory card command
         * ends it. Not the ID probe or MMCE requests: the MMCE driver uses
         * them while the game's card library waits for its DSP mid-unlock. */
        if (cmd != GC_MC_READ_CMD && cmd != GC_MC_PROBE_CMD && cmd != GC_MCE_CMD_IDENTIFIER)
            unlock_stage = 0;
        /* These reuse the MMCE block read's DMA channel */
        if (cmd == GC_MC_PROBE_CMD || cmd == GC_MC_READ_CMD)
            block_dma_ready = false;

        switch (cmd) {
            case GC_MC_PROBE_CMD:
                mc_probe();
                break;
            case GC_MC_READ_CMD:
                gc_mc_read();
                break;
            case GC_MC_INTERRUPT_ENABLE_CMD:
                gc_receive(&interrupt_enable);
                break;
            case GC_MC_GET_CARD_STATE_CMD: // Get card state
                // GC is already transferring second byte - we need to respond with 3rd byte
                gc_mc_respond(card_state);
                gc_mc_respond(card_state);
                break;
            case GC_MC_VENDOR_ID_CMD: // Vendor ID, wii only
                gc_receiveOrNextCmd(&_);
                gc_mc_respond(0x01); // out byte 3
                gc_mc_respond(0x01); // out byte 4
                break;
            case GC_MC_CLEAR_CARD_STATE_CMD: { // Clear card state
                /* not while the completion alarm sets the state */
                uint32_t irq_state = save_and_disable_interrupts();
                card_state &= CARD_UNLOCKED | CARD_BUSY | CARD_READY;
                restore_interrupts(irq_state);
                break;
            }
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
                break;
        }
    }
}

static void __no_inline_not_in_flash_func(mc_main)(void) {
    card_present = false;
    mce_interrupt_pending = false;
    completion_scheduled = false;
    block_buffer = NULL;
    block_dma_ready = false;

    /* Power-on: MMCE right away, while the image loads */
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, true);
    reset_pio();
    transaction_open = true;
    gpio_put(PIN_MC_CONNECTED, 1);

    while (!gc_cardman_is_idle() || !gc_mmceman_block_idle()) {
        mc_pre_loop();
    }

    /* Loaded: off the bus for a moment, then the card is plugged, which the
     * console sees as an insertion */
    gpio_put(PIN_MC_CONNECTED, 0);
    sleep_ms(10);
    reset_pio();
    transaction_open = true;

    /* Until Core 0 stops Core 1 */
    while (1) {
        mc_off_loop();
        plug_card();
        mc_main_loop();
        unplug_card();
    }
}

void gc_memory_card_main(void) {
    multicore_lockout_victim_init();
    init_pio();
    gpio_set_drive_strength(PIN_GC_INT, GPIO_DRIVE_STRENGTH_12MA);

    gc_us_startup = time_us_64();
    log(LOG_TRACE, "Secondary core!\n");

    /* Core 1 owns IO_IRQ_BANK0 while the card runs (as SDGecko Mode does) */
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, true);
    irq_set_exclusive_handler(IO_IRQ_BANK0, card_deselected);
    irq_set_enabled(IO_IRQ_BANK0, true);

    /* Erase/write completion, see schedule_interrupt(). Its IRQ on Core 1. */
    completion_alarm = (uint)hardware_alarm_claim_unused(true);
    irq_set_exclusive_handler(TIMER_IRQ_0 + completion_alarm, trigger_scheduled_interrupt);
    hw_set_bits(&timer_hw->inte, 1u << completion_alarm);
    irq_set_enabled(TIMER_IRQ_0 + completion_alarm, true);

    gpio_set_slew_rate(PIN_GC_DO, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_GC_DO, GPIO_DRIVE_STRENGTH_12MA);

    mc_main();
}

/* ------------------------------------------------------------------ Core 0 */

/* A console that clocks no MMCE sector for this long does not finish its
 * request or transaction any more: it is off or was reset */
#define EXIT_SILENT_US 500000u
/* Nor is one waited for longer than this */
#define EXIT_FORCE_US 3000000u
/* Core 1 always answers by then */
#define EXIT_TIMEOUT_US 6000000u

/*
 * Takes the card off the bus: for a card switch, or so that Core 1 can be
 * stopped (multicore_reset_core1(), gc_memory_card_unload()). Core 1 leaves
 * at the next command boundary between MMCE requests. Until then Core 0
 * serves what Core 1 may be waiting for. Once the console has gone silent,
 * its transaction ends here as with a deselect, which every wait on Core 1
 * ends with, and its MMCE request is dropped. Not in exclusive mode.
 */
void gc_memory_card_exit(void) {
    const uint64_t start = time_us_64();
    uint64_t served_at = start;

    exit_forced = false;
    card_wanted = false;
    while (card_present) {
        const uint64_t now = time_us_64();
        if (now - start >= EXIT_TIMEOUT_US) {
            log(LOG_ERROR, "MEMCARD EXIT TIMEOUT! This is an unrecoverable error! Rebooting...\n");
            watchdog_reboot(0, 0, 0);
            while (true)
                tight_loop_contents();
        }
        if (now - served_at >= EXIT_SILENT_US || now - start >= EXIT_FORCE_US) {
            exit_forced = true;
            reset = 1;
        }

        /* Refused: Core 1 sends no INT */
        if (mmceman_cmd == MMCEMAN_CMDS_SET_ACCESS_MODE)
            gc_mmceman_ack();
        if (gc_mmceman_block_task())
            served_at = time_us_64();
        gc_cardman_task();
        if (gc_cardman_is_idle())
            gc_mc_data_interface_task();
    }
    log(LOG_TRACE, "MEMCARD EXIT END!\n");
}

/* Back on the bus once the card has loaded: after
 * multicore_launch_core1(gc_memory_card_main), or after an exit */
void gc_memory_card_enter(void) {
    card_wanted = true;
}

/*
 * After gc_memory_card_exit() and multicore_reset_core1(): gives
 * back everything gc_memory_card_main() took (PIO0 programs and state
 * machines, DMA channels, the GPIO IRQ handler), so another mode can use
 * Core 1 and PIO0.
 */
void gc_memory_card_unload(void) {
    irq_remove_handler(IO_IRQ_BANK0, card_deselected);
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, false);

    hw_clear_bits(&timer_hw->inte, 1u << completion_alarm);
    timer_hw->armed = 1u << completion_alarm;
    timer_hw->intr = 1u << completion_alarm;
    irq_remove_handler(TIMER_IRQ_0 + completion_alarm, trigger_scheduled_interrupt);
    hardware_alarm_unclaim(completion_alarm);

    pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, false);
    pio_remove_program(pio0, &cmd_reader_program, cmd_reader.offset);
    pio_sm_unclaim(pio0, cmd_reader.sm);
    pio_remove_program(pio0, &dat_writer_program, dat_writer.offset);
    pio_sm_unclaim(pio0, dat_writer.sm);
    pio_remove_program(pio0, &clock_probe_program, clock_probe.offset);
    pio_sm_unclaim(pio0, clock_probe.sm);

    /* INT back to SIO, released */
    pio_sm_set_enabled(pio0, int_driver.sm, false);
    gpio_init(PIN_GC_INT);
    gpio_put(PIN_GC_INT, 1);
    gpio_set_dir(PIN_GC_INT, GPIO_OUT);
    pio_remove_program(pio0, &int_driver_program, int_driver.offset);
    pio_sm_unclaim(pio0, int_driver.sm);

    const uint channels[] = {DMA_WAIT_CHAN, DMA_WRITE_CHAN, DMA_BLOCK_READ_CHAN};
    for (unsigned i = 0; i < sizeof(channels) / sizeof(channels[0]); ++i) {
        dma_channel_abort(channels[i]);
        dma_channel_acknowledge_irq0(channels[i]);
        dma_channel_unclaim(channels[i]);
    }

    gpio_put(PIN_MC_CONNECTED, 0);
}
