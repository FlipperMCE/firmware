#include "gc_mc_bus.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/structs/iobank0.h"
#include "hardware/sync.h"

#include "card_emu/gc_memory_card.h"
#include "gc_mc_internal.h"
#include "gc_mc_spi.pio.h"

/*
 * The EXI bus of the memory card emulation: PIO0 (cmd_reader samples MOSI,
 * dat_writer drives MISO, clock_probe marks byte boundaries, int_driver
 * drives INT), the DMA channels and the deselect IRQ. Core 1.
 */

volatile int reset;
/* RX FIFO bytes of ended transactions (gc_mc_rx_ended), of which the handler still
 * running may read the first gc_mc_rx_left, see card_deselected(). gc_mc_rx_done: the
 * handler reads no more, the deselect drops them right away. */
volatile uint8_t gc_mc_rx_ended, gc_mc_rx_left;
volatile bool gc_mc_rx_done;
uint gc_mc_rx_sm, gc_mc_tx_sm;

typedef struct {
    uint32_t offset;
    uint32_t sm;
} pio_t;

static pio_t cmd_reader, dat_writer, clock_probe, int_driver;

/* INT (active low) is int_driver's from gc_mc_bus_init() to
 * gc_mc_bus_deinit(): low once the card is deselected after a raise, until
 * the next select or for at most INT_TIMEOUT_US. The console latches the
 * edge (EXIINT). */
#define INT_TIMEOUT_US 3000u
static uint32_t int_timeout_count; /* int_driver loop: 2 cycles per count */

static dma_channel_config dma_wait_config, dma_write_config, dma_block_read_config;
static uint8_t dma_scratch;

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
bool __time_critical_func(gc_mc_start_dma_mask)(uint32_t channels) {
    uint32_t irq_state = save_and_disable_interrupts();
    bool selected = !reset && !gpio_get(PIN_GC_SEL)
        && !(gpio_get_irq_event_mask(PIN_GC_SEL) & GPIO_IRQ_EDGE_RISE);
    if (selected)
        dma_start_channel_mask(channels);
    restore_interrupts(irq_state);
    return selected;
}

bool __time_critical_func(gc_mc_start_dma)(uint channel) {
    return gc_mc_start_dma_mask(1u << channel);
}

bool __time_critical_func(gc_mc_wait_dma)(uint channel) {
    /* The deselect stops the channel (card_deselected()) */
    while (dma_channel_is_busy(channel))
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

static void init_pio(void) {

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
    gc_mc_rx_sm = cmd_reader.sm;
    gc_mc_tx_sm = dat_writer.sm;

    clock_probe.offset = pio_add_program(pio0, &clock_probe_program);
    clock_probe.sm = pio_claim_unused_sm(pio0, true);

    int_driver.offset = pio_add_program(pio0, &int_driver_program);
    int_driver.sm = pio_claim_unused_sm(pio0, true);

    cmd_reader_program_init(pio0, cmd_reader.sm, cmd_reader.offset);
    dat_writer_program_init(pio0, dat_writer.sm, dat_writer.offset);
    clock_probe_program_init(pio0, clock_probe.sm, clock_probe.offset);
    int_driver_program_init(pio0, int_driver.sm, int_driver.offset);
    int_timeout_count = clock_get_hz(clk_sys) / 1000000u * INT_TIMEOUT_US / 2u;
    /* INT is int_driver's until gc_memory_card_stop(), released meanwhile */
    pio_gpio_init(pio0, PIN_GC_INT);
    gpio_set_drive_strength(PIN_GC_INT, GPIO_DRIVE_STRENGTH_12MA);
    pio_sm_set_enabled(pio0, int_driver.sm, true);

    gpio_init(PIN_MC_CONNECTED);
    gpio_set_dir(PIN_MC_CONNECTED, GPIO_OUT);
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
        &dma_scratch,  // Single byte destination address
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
        &dma_scratch,  // Single byte destination address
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
 * gc_mc_begin_transaction() drops the rest.
 */
static void __time_critical_func(card_deselected)(void) {
    iobank0_hw->intr[PIN_GC_SEL / 8] = GPIO_IRQ_EDGE_RISE << (4 * (PIN_GC_SEL % 8));
    stop_exi_dma(dma_wait_chan, true);
    stop_exi_dma(dma_write_chan, true);
    /* Overrun: nobody read the bytes clocked (replies), and cmd_reader holds
     * one more until there is room. Drop it all, as for a finished handler. */
    const uint32_t rx_stall = 1u << (PIO_FDEBUG_RXSTALL_LSB + cmd_reader.sm);
    bool stalled = pio0->fdebug & rx_stall;
    if (gc_mc_rx_done || stalled) {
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
        gc_mc_rx_ended = 0;
        gc_mc_rx_left = 0;
    } else {
        gc_mc_rx_ended = (uint8_t)pio_sm_get_rx_fifo_level(pio0, cmd_reader.sm);
        /* Deselected again before the handler caught up: the newer bytes are not its */
        if (!reset)
            gc_mc_rx_left = gc_mc_rx_ended;
    }
    flush_writer();
    pio_sm_exec(pio0, dat_writer.sm, pio_encode_set(pio_pins, 1));
    reset = 1;
}

uint8_t __time_critical_func(gc_receive)(uint8_t *cmd) {
    while (pio_sm_is_rx_fifo_empty(pio0, cmd_reader.sm)) {
        if (reset)
            return RECEIVE_RESET;
    }
    return gc_mc_receive_byte(cmd);
}

/* Raise INT once. A raise still waiting in the FIFO covers this one too:
 * the host has not selected the card since. */
void __time_critical_func(gc_mc_raise_interrupt)(void) {
    if (pio_sm_is_tx_fifo_empty(pio0, int_driver.sm))
        pio_sm_put(pio0, int_driver.sm, int_timeout_count);
}

/* The handler reads no more of this transaction: waits for its end */
void __time_critical_func(gc_mc_wait_for_deselect)(void) {
    gc_mc_rx_done = true;
    while (!reset)
        tight_loop_contents();
}

/*
 * INT belongs to int_driver from gc_memory_card_main() until
 * gc_memory_card_stop(). This releases it and drops a raise that is still
 * waiting for the host.
 */
static void __time_critical_func(int_release)(void) {
    pio_sm_set_enabled(pio0, int_driver.sm, false);
    pio_sm_clear_fifos(pio0, int_driver.sm);
    pio_sm_restart(pio0, int_driver.sm);
    pio_sm_exec(pio0, int_driver.sm, pio_encode_jmp(int_driver.offset + int_driver_offset_idle));
    pio_sm_set_pins_with_mask(pio0, int_driver.sm, 1u << PIN_GC_INT, 1u << PIN_GC_INT);
    pio_sm_set_enabled(pio0, int_driver.sm, true);
}

void __time_critical_func(gc_mc_bus_start)(bool present) {
    int_release();
    gpio_acknowledge_irq(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE);
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, true);
    reset_pio();
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, true);
    gpio_put(PIN_MC_CONNECTED, present);
}

void __time_critical_func(gc_mc_bus_stop)(void) {
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, false);
    stop_pio();
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, false);
    gpio_put(PIN_MC_CONNECTED, 0);
    int_release();
}

void __time_critical_func(gc_mc_capture)(uint8_t *dst, uint count) {
    dma_channel_configure(dma_write_chan, &dma_write_config, dst, &pio0->rxf[cmd_reader.sm], count, false);
}

void __time_critical_func(gc_mc_unqueue_writer)(void) {
    uint32_t irq_state = save_and_disable_interrupts();
    flush_writer();
    restore_interrupts(irq_state);
}

/* Off the bus at once, between commands: no deselect IRQ, no state machine */
void __time_critical_func(gc_mc_bus_halt)(void) {
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, false);
    pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
}

void gc_mc_bus_init(void) {
    init_pio();
    /* Core 1 owns IO_IRQ_BANK0 while the card runs (as SDGecko Mode does) */
    irq_set_exclusive_handler(IO_IRQ_BANK0, card_deselected);
    irq_set_enabled(IO_IRQ_BANK0, true);
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, false);
    gpio_set_slew_rate(PIN_GC_DO, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_GC_DO, GPIO_DRIVE_STRENGTH_12MA);
}

/* Everything gc_mc_bus_init() took, for another mode. Core 1 is stopped. */
void gc_mc_bus_deinit(void) {
    irq_remove_handler(IO_IRQ_BANK0, card_deselected);

    pio_set_sm_mask_enabled(pio0, exi_sm_mask(), false);
    pio_sm_set_consecutive_pindirs(pio0, dat_writer.sm, PIN_GC_DO, 1, false);
    pio_remove_program(pio0, &cmd_reader_program, cmd_reader.offset);
    pio_remove_program(pio0, &dat_writer_program, dat_writer.offset);
    pio_remove_program(pio0, &clock_probe_program, clock_probe.offset);
    pio_sm_unclaim(pio0, cmd_reader.sm);
    pio_sm_unclaim(pio0, dat_writer.sm);
    pio_sm_unclaim(pio0, clock_probe.sm);
    /* INT back to SIO, released */
    pio_sm_set_enabled(pio0, int_driver.sm, false);
    gpio_init(PIN_GC_INT);
    gpio_put(PIN_GC_INT, 1);
    gpio_set_dir(PIN_GC_INT, GPIO_OUT);
    pio_remove_program(pio0, &int_driver_program, int_driver.offset);
    pio_sm_unclaim(pio0, int_driver.sm);

    const uint channels[] = {dma_wait_chan, dma_write_chan, dma_block_read_chan};
    for (unsigned i = 0; i < sizeof(channels) / sizeof(channels[0]); ++i) {
        dma_channel_abort(channels[i]);
        dma_channel_acknowledge_irq0(channels[i]);
        dma_channel_unclaim(channels[i]);
    }
    gpio_put(PIN_MC_CONNECTED, 0);
}
