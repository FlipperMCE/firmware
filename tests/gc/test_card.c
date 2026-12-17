#include <stdio.h>
#include <string.h>

#include "rp2040_mock.h"
#include "../../src/gc/card_emu/gc_memory_card.c"
#include "../../src/gc/card_emu/gc_mc_data_interface.c"
#include "../../src/gc/mmceman/gc_mmceman_block_commands.c"
#include "../../ext/mce_common/psram/pio_qspi.c"
#include "../../ext/mce_common/psram/psram.c"

enum { EXI_WAIT, EXI_WRITE, EXI_READ, QSPI_TX_CMD, QSPI_RX_CMD, QSPI_TX, QSPI_RX };
static struct {
    dma_channel_hw_t hw;
    uint32_t reload;
    bool busy, irq;
    const uint8_t *data;
    volatile void *destination;
} channels[7];
static uint32_t now, sel_irq;
static bool irq_masked, pio_enabled, select_irq_enabled, pins[32], dirty_locked;
static unsigned sector_reads, sector_writes;
static uint32_t fail_read_sector, fail_write_sector;
static bool cancel_read_in_flight;
volatile uint8_t mmceman_cmd, mmceman_mode;
static const uint32_t card_size = 8u * 1024 * 1024;
static uint initial_rx_level, rx_level, aborts, clear_count, psram_callbacks;
static uint dirty_count, available_count, psram_writes;
/* int_driver: a raise waits in its TX FIFO until the host selects the card */
static bool int_fifo;
static uint int_raises;
static uint32_t dirty_segments[16], available_segments[16], write_addresses[16];
static uint8_t write_prefix[16];
static void (*on_spin)(void);

static void tight_loop_contents(void) {
    assert(on_spin);
    on_spin();
}

static uint32_t save_and_disable_interrupts(void) {
    bool was_masked = irq_masked;
    irq_masked = true;
    return was_masked;
}

static void restore_interrupts(uint32_t state) { irq_masked = state; }

static void gpio_put(uint pin, bool high) {
    if (pin == PSRAM_CS && !high)
        assert(pins[PSRAM_CS]);
    pins[pin] = high;
}

static void gpio_set_irq_enabled(uint pin, uint32_t events, bool enabled) {
    assert(pin == PIN_GC_SEL && events == GPIO_IRQ_EDGE_RISE);
    select_irq_enabled = enabled;
}

bool gc_cardman_is_accessible(void) { return !gc_mmceman_block_is_exclusive(); }
bool gc_cardman_needs_update(void) { return false; }
static bool cardman_idle = true;
int unlock_stage; /* gc_unlock.c */
/* gc_unlock.c: whether the plugged card needs an unlock (another flash ID,
 * or none unlocked yet) */
static bool unlock_kept;
bool mc_unlock_update_flash_id(void) { return !unlock_kept; }
bool gc_cardman_is_idle(void) { return cardman_idle; }

bool sd_read_sector_timeout(uint32_t sector, uint8_t *buf, uint32_t timeout_ms) {
    assert(timeout_ms > 0 && !irq_masked);
    sector_reads++;
    if (cancel_read_in_flight)
        gc_mmceman_block_cancel();
    memset(buf, (uint8_t)sector, 512);
    return sector != fail_read_sector;
}

bool sd_write_sector_timeout(uint32_t sector, const uint8_t *buf, uint32_t timeout_ms) {
    assert(gc_mmceman_block_is_exclusive() && timeout_ms > 0 && !irq_masked && buf[0] == (uint8_t)sector);
    sector_writes++;
    return sector != fail_write_sector;
}

static unsigned ids, names;
bool gc_mmceman_set_gameid(const uint8_t *game_id) { (void)game_id; ids++; return true; }
bool gc_mmceman_set_gamename(const uint8_t *title) {
    assert(strlen((const char *)title) == 64);
    names++;
    return true;
}
static bool gpio_get(uint pin) { return pins[pin]; }
static uint32_t gpio_get_irq_event_mask(uint pin) { assert(pin == PIN_GC_SEL); return sel_irq; }
static uint32_t time_us_32(void) { return now; }
static uint64_t time_us_64(void) { return now; }

static void critical_section_enter_blocking(critical_section_t *crit) {
    assert(!irq_masked);
    irq_masked = true;
    *crit = 1;
}

static void critical_section_exit(critical_section_t *crit) {
    assert(*crit && irq_masked);
    *crit = 0;
    irq_masked = false;
}

static bool dma_channel_is_busy(uint channel) { return channels[channel].busy; }
static dma_channel_hw_t *dma_channel_hw_addr(uint channel) { return &channels[channel].hw; }
static bool dma_channel_get_irq0_status(uint channel) { return channels[channel].irq; }
static void dma_channel_acknowledge_irq0(uint channel) { channels[channel].irq = false; }

static void dma_channel_abort(uint channel) {
    channels[channel].busy = false;
    channels[channel].irq = true;
    aborts++;
}

static void dma_start_channel_mask(uint32_t mask) {
    for (uint i = 0; i < sizeof(channels) / sizeof(channels[0]); ++i) {
        if (mask & (1u << i)) {
            channels[i].busy = true;
            channels[i].hw.transfer_count = channels[i].reload;
        }
    }

    if (mask == ((1u << QSPI_TX_CMD) | (1u << QSPI_RX))) {
        const uint8_t *cmd = channels[QSPI_TX_CMD].data;
        assert(psram_writes < 16 && cmd[0] == 0x38);
        write_addresses[psram_writes] = (cmd[1] << 16) | (cmd[2] << 8) | cmd[3];
        write_prefix[psram_writes++] = *channels[QSPI_TX].data;
    }
}

static void dma_channel_set_trans_count(uint channel, uint32_t count, bool trigger) {
    channels[channel].reload = count;
    if (trigger)
        dma_start_channel_mask(1u << channel);
}

static void dma_channel_configure(uint channel, const dma_channel_config *config, volatile void *write_addr,
                                  const volatile void *read_addr, uint32_t count, bool trigger) {
    (void)config;
    channels[channel].destination = write_addr;
    channels[channel].data = (const uint8_t *)read_addr;
    dma_channel_set_trans_count(channel, count, trigger);
}

static bool pio_sm_is_rx_fifo_empty(PIO pio, uint sm) {
    return pio == pio0 && pio_sm_get_rx_fifo_level(pio, sm) == 0;
}

static uint pio_sm_get_rx_fifo_level(PIO pio, uint sm) {
    assert(pio == pio0 && sm == cmd_reader.sm);
    return rx_level;
}

static uint32_t pio_sm_get(PIO pio, uint sm) {
    assert(rx_level);
    rx_level--;
    return pio->rxf[sm];
}

static void pio_set_sm_mask_enabled(PIO pio, uint32_t mask, bool enabled) {
    (void)mask;
    assert(pio == pio0);
    pio_enabled = enabled;
}

static void pio_enable_sm_mask_in_sync(PIO pio, uint32_t mask) {
    assert(!dma_channel_is_busy(EXI_WAIT) && !dma_channel_is_busy(EXI_WRITE) && !dma_channel_is_busy(EXI_READ));
    pio_set_sm_mask_enabled(pio, mask, true);
}

static void pio_sm_clear_fifos(PIO pio, uint sm) {
    if (sm == cmd_reader.sm)
        rx_level = 0;
    if (sm == int_driver.sm)
        int_fifo = false;
    pio->rxf[sm] = pio->txf[sm] = 0;
    clear_count++;
}

static bool pio_sm_is_tx_fifo_empty(PIO pio, uint sm) {
    if (pio != pio0) /* PSRAM's: sent at once */
        return true;
    return sm != int_driver.sm || !int_fifo;
}

static void pio_sm_put(PIO pio, uint sm, uint32_t data) {
    assert(pio == pio0);
    if (sm == int_driver.sm) {
        assert(!int_fifo);
        int_fifo = true;
        int_raises++;
    }
}

static void pio_interrupt_clear(PIO pio, uint irq) {
    assert(pio == pio0 && irq == 6 && !pio_enabled);
}

uint32_t gc_cardman_get_card_size(void) { return card_size; }
int gc_cardman_get_card_enc(void) { return 0; }

void gc_cardman_mark_segment_available(uint32_t segment) {
    assert(available_count < 16);
    available_segments[available_count++] = segment;
}

static void gc_dirty_lockout_renew(void) {}
static void gc_dirty_lock(void) { assert(!dirty_locked); dirty_locked = true; }
static void gc_dirty_unlock(void) { assert(dirty_locked); dirty_locked = false; }

static void gc_dirty_mark(uint32_t segment) {
    assert(dirty_locked && dirty_count < 16);
    dirty_segments[dirty_count++] = segment;
}

static void finish_psram_irq(void) {
    assert(!irq_masked && dma_active && !pins[PSRAM_CS]);
    channels[QSPI_RX].busy = false;
    channels[QSPI_RX].irq = true;
    dma_rx_done();
}

static void track_psram_callback(void) {
    assert(pins[PSRAM_CS] && dma_active);
    psram_callbacks++;
}

static void test_psram_completion(void) {
    uint8_t buf[] = { 0x55, 0xaa };
    on_spin = finish_psram_irq;
    psram_write_dma(0x1234, buf, sizeof(buf), track_psram_callback);
    assert(!pins[PSRAM_CS] && psram_writes == 1 && !psram_callbacks);

    /* DMA BUSY can clear before Core 0 has handled completion. */
    channels[QSPI_RX].busy = false;
    psram_write_dma(0x5678, buf, sizeof(buf), NULL);
    assert(!pins[PSRAM_CS] && psram_writes == 2 && psram_callbacks == 1);
    assert(write_addresses[0] == 0x1234 && write_addresses[1] == 0x5678);
    psram_wait_for_dma();
    assert(pins[PSRAM_CS] && !dma_active && psram_callbacks == 1);
    psram_writes = 0;
}

static void test_address_bounds(void) {
    on_spin = finish_psram_irq;
    gc_mc_data_interface_card_changed();

    gc_mc_data_interface_setup_read_page(0, true);
    assert(gc_mc_data_interface_get_page()->page_state == PAGE_DATA_AVAILABLE && !dirty_locked);
    gc_mc_data_interface_setup_read_page(card_size / GC_PAGE_SIZE, true);
    assert(gc_mc_data_interface_get_page()->page_state == PAGE_EMPTY);
    gc_mc_data_interface_setup_read_page(UINT32_MAX, true);
    assert(gc_mc_data_interface_get_page()->page_state == PAGE_EMPTY);

    const uint32_t addresses[] = { 0, 0x4000, 8 * 1024 * 1024 - GC_MC_SECTOR_SIZE };
    for (uint i = 0; i < sizeof(addresses) / sizeof(addresses[0]); ++i) {
        dirty_count = available_count = psram_writes = 0;
        uint32_t address = addresses[i];
        assert(gc_mc_data_interface_erase(address));
        assert(dirty_count == 16 && available_count == 16 && psram_writes == 16);
        for (uint j = 0; j < 16; ++j) {
            assert(dirty_segments[j] == address / GC_PAGE_SIZE + j);
            assert(available_segments[j] == dirty_segments[j]);
            assert(write_addresses[j] == address + j * GC_PAGE_SIZE && write_prefix[j] == 0xff);
        }
    }

    assert(!gc_mc_data_interface_erase(GC_MC_SECTOR_SIZE + GC_PAGE_SIZE));
    assert(!gc_mc_data_interface_erase(card_size));
    assert(!gc_mc_data_interface_erase(UINT32_MAX));
    assert(dirty_count == 16 && psram_writes == 16);

    uint8_t data[128] = { 0x11 };
    assert(!gc_mc_data_interface_write_mc(card_size, data, sizeof(data)));
    assert(!gc_mc_data_interface_write_mc(card_size - 127, data, sizeof(data)));
    assert(!gc_mc_data_interface_write_mc(UINT32_MAX, data, sizeof(data)));
    dirty_count = available_count = psram_writes = 0;
    assert(gc_mc_data_interface_write_mc(GC_PAGE_SIZE - 64, data, sizeof(data)));
    assert(dirty_count == 2 && dirty_segments[0] == 0 && dirty_segments[1] == 1);
    assert(psram_writes == 1 && write_addresses[0] == GC_PAGE_SIZE - 64 && write_prefix[0] == 0x11);
}

/* The RX DMA copies the payload's last bytes still in the FIFO */
static void finish_rx_tail(void) {
    const uint32_t left = channels[EXI_WRITE].hw.transfer_count;
    assert(pio_enabled && left && left <= rx_level);
    channels[EXI_WRITE].hw.transfer_count = 0;
    channels[EXI_WRITE].busy = false;
    rx_level -= left;
}

/* SEL rising edge */
static void deselect(void) {
    assert(!irq_masked && pio_enabled);
    pins[PIN_GC_SEL] = true;
    rx_level = initial_rx_level;
    on_spin = finish_rx_tail;
    card_deselected();
    on_spin = finish_psram_irq;
}

/* What gc_receiveFirst() leaves for the next command */
static void select_again(void) {
    reset = 0;
    rx_done = false;
    pins[PIN_GC_SEL] = false;
}

static void test_deselect(void) {
    /* A short payload: the DMA stops, the state machines keep running */
    pio_enabled = true;
    select_again();
    dma_channel_set_trans_count(EXI_WRITE, 128, false);
    assert(gc_mc_start_dma(EXI_WRITE));
    channels[EXI_WRITE].hw.transfer_count = 10;
    initial_rx_level = 2;
    on_spin = deselect;
    assert(!gc_mc_wait_dma(EXI_WRITE));
    assert(reset && pio_enabled && aborts == 1 && !channels[EXI_WRITE].irq);

    /* The handler still reads the bytes of its transaction */
    pio0->rxf[cmd_reader.sm] = 0x83;
    uint8_t cmd = 0;
    assert(gc_receive(&cmd) == RECEIVE_OK && cmd == 0x83 && rx_level == 1);
    assert(gc_receive(&cmd) == RECEIVE_OK && rx_level == 0);
    cmd = 0;
    assert(gc_receive(&cmd) == RECEIVE_RESET && cmd == 0);
    assert(!gc_mc_start_dma(EXI_WRITE));

    /* The writer, the probe and the reader start over, only the writer if the
     * host has selected again */
    pio_execs = 0;
    select_again();
    deselect();
    assert(pio_execs == 3);
    select_again();
    card_deselected();
    assert(pio_execs == 4);

    /* Once the handler reads no more, the deselect drops the rest */
    select_again();
    rx_done = true;
    initial_rx_level = 3;
    deselect();
    assert(reset && rx_level == 0);

    /* A pending deselect IRQ counts as deselected */
    select_again();
    sel_irq = GPIO_IRQ_EDGE_RISE;
    assert(!gc_mc_start_dma(EXI_WRITE));
    sel_irq = 0;
    rx_level = 1;
    pio0->rxf[cmd_reader.sm] = 0x83;
    assert(gc_receive(&cmd) == RECEIVE_OK && rx_level == 0 && cmd == 0x83);

    /* The payload's last byte is still in the FIFO: the DMA finishes it */
    assert(gc_mc_start_dma(EXI_WRITE));
    channels[EXI_WRITE].hw.transfer_count = 1;
    initial_rx_level = 1;
    on_spin = deselect;
    assert(gc_mc_wait_dma(EXI_WRITE));
    assert(reset && aborts == 1 && rx_level == 0);

    /* Block read: the wait DMA and the TX DMA stop */
    select_again();
    dma_channel_set_trans_count(EXI_WAIT, 512, false);
    dma_channel_set_trans_count(EXI_READ, 512, false);
    assert(start_exi_dma((1u << EXI_WAIT) | (1u << EXI_READ)));
    initial_rx_level = 0;
    on_spin = deselect;
    assert(!gc_mc_wait_dma(EXI_WAIT) && !gc_mc_wait_dma(EXI_READ));
    assert(aborts == 3 && pio_enabled);
}

static void finish_write_payload(void) {
    assert(channels[EXI_WRITE].busy && channels[EXI_WRITE].reload == 128);
    memset((void *)channels[EXI_WRITE].destination, 0x5a, 128);
    channels[EXI_WRITE].hw.transfer_count = 0;
    channels[EXI_WRITE].busy = false;
    on_spin = deselect;
}

static void test_write_command(void) {
    dirty_count = available_count = psram_writes = 0;
    card_state = CARD_READY | CARD_UNLOCKED;
    interrupt_enable = 1;
    int_fifo = false;
    int_raises = 0;
    initial_rx_level = 0;
    select_again();
    rx_level = 4;
    pio0->rxf[cmd_reader.sm] = 0;
    on_spin = deselect;
    gc_mc_write();
    assert(reset && !psram_writes && !int_raises);

    select_again();
    rx_level = 4;
    on_spin = finish_write_payload;
    /* Complete PSRAM DMA after the full EXI transaction deselects. */
    gc_mc_write();
    assert(reset && psram_writes == 1 && write_prefix[0] == 0x5a);
    assert(int_raises == 1 && (card_state & CARD_READY));
}

static void gc_mmceman_block_task_spin(void) { gc_mmceman_block_task(); }

static void test_card_completion(void) {
    card_state = CARD_READY | CARD_UNLOCKED;
    interrupt_enable = 1;
    int_fifo = false;
    int_raises = 0;
    now = UINT32_MAX - 990;
    schedule_interrupt(CARD_ERASE_ERROR, 1000);
    assert(card_state == (CARD_BUSY | CARD_UNLOCKED) && !int_raises);
    assert(completion_scheduled && mock_timer.alarm[2] == now + 1000);
    /* The alarm fires */
    trigger_scheduled_interrupt();
    assert(!completion_scheduled && int_raises == 1);
    assert(card_state == (CARD_READY | CARD_UNLOCKED | CARD_ERASE_ERROR));

    /* A raise still waiting for the select covers the next completion */
    card_state = CARD_READY | CARD_UNLOCKED;
    schedule_interrupt(CARD_WRITE_DONE, 0);
    assert(int_raises == 1 && card_state == (CARD_READY | CARD_UNLOCKED | CARD_WRITE_DONE));

    /* Only while the host enabled the interrupt (0x81) */
    int_fifo = false;
    interrupt_enable = 0;
    schedule_interrupt(CARD_WRITE_DONE, 0);
    assert(int_raises == 1 && !int_fifo);
    interrupt_enable = 1;
    schedule_interrupt(CARD_WRITE_DONE, 0);
    assert(int_raises == 2 && int_fifo);
}

/* What mc_main() does once mc_main_loop() or mc_off_loop() returned for a
 * switch (RECEIVE_EXIT) */
static void core1_switch(void) {
    if (!switch_requested())
        return;
    if (card_present)
        unplug_card();
    else
        plug_card();
}

/* Core 1's turn while gc_memory_card_exit() waits: ms later, core1 runs */
static void (*core1)(void);
static unsigned core1_ms = 1, core1_turns;
void gc_cardman_task(void) {
    now += core1_ms * 1000u;
    core1_turns++;
    if (core1)
        core1();
}

/* An exit, with step as Core 1's turns. Returns how long it took in ms. */
static uint32_t exit_card(void (*step)(void)) {
    const uint32_t start = now;
    core1 = step;
    core1_turns = 0;
    gc_memory_card_exit();
    core1 = NULL;
    assert(!card_present && !card_wanted && !pins[PIN_MC_CONNECTED]);
    return (now - start) / 1000u;
}

static void enter_card(void) {
    gc_memory_card_enter();
    core1_switch();
    assert(card_present && pins[PIN_MC_CONNECTED]);
    int_fifo = false;
}

/* An erase/write completes first */
static void complete_then_switch(void) {
    core1_switch();
    assert(card_present == completion_scheduled);
    if (core1_turns == 3)
        completion_scheduled = false;
}

/* Core 1 waits in Set Access Mode until Core 0 answers: refused */
static void access_mode_then_switch(void) {
    if (core1_turns == 1) {
        gc_mmceman_post(MMCEMAN_CMDS_SET_ACCESS_MODE);
        return;
    }
    assert(!mmceman_cmd && !gc_mmceman_block_is_exclusive());
    core1_switch();
}

/* The console reads on: a sector per turn, Core 0 serves it meanwhile */
static void read_then_switch(void) {
    core1_switch();
    if (!card_present)
        return;
    uint8_t *buffer;
    assert(gc_mmceman_block_read_result(&buffer) && buffer);
    gc_mmceman_block_next_read();
}

/* The exit takes the card off the bus at the next command boundary between
 * MMCE requests. A console that does not go on with one cannot hold it. */
static void test_exit(void) {
    card_present = card_wanted = pins[PIN_MC_CONNECTED] = true;
    cardman_idle = true;
    completion_scheduled = false;
    block_buffer = NULL;
    rx_level = 0;
    on_spin = NULL;
    core1_ms = 1;

    assert(exit_card(core1_switch) <= 2 && !exit_forced);
    enter_card();
    completion_scheduled = true;
    assert(exit_card(complete_then_switch) <= 5 && !exit_forced);
    enter_card();
    assert(exit_card(access_mode_then_switch) <= 3 && !exit_forced);
    enter_card();

    /* An MMCE read of any length while the console fetches its sectors */
    core1_ms = 100;
    assert(gc_mmceman_block_request_read_sector(8, 12));
    assert(exit_card(read_then_switch) > EXIT_SILENT_US / 1000u && !exit_forced && gc_mmceman_block_idle());
    enter_card();
    /* But not for ever */
    assert(gc_mmceman_block_request_read_sector(8, 1000));
    assert(exit_card(read_then_switch) >= EXIT_FORCE_US / 1000u && exit_forced);
    assert(gc_mmceman_block_idle());
    enter_card();

    /* The console went off before it fetched the sector that waits for it */
    core1_ms = 1;
    assert(gc_mmceman_block_request_read_sector(8, 2));
    on_spin = gc_mmceman_block_task_spin;
    mc_block_read_ready();
    on_spin = NULL;
    assert(block_buffer && !gc_mmceman_block_idle());
    const uint32_t ms = exit_card(core1_switch);
    assert(ms >= EXIT_SILENT_US / 1000u && ms < EXIT_SILENT_US / 1000u + 5 && exit_forced);
    assert(!block_buffer && gc_mmceman_block_idle() && transaction_open);
    enter_card();

    /* The next exit waits for the console again */
    assert(exit_card(core1_switch) <= 2 && !exit_forced);
    enter_card();
    sector_reads = 0;
}

/* What gc_memory_card_exit() does once the console is silent */
static void force_exit(void) {
    exit_forced = true;
    reset = 1;
}

static void check_forced_exit(void) {
    uint8_t cmd;
    assert(gc_receiveFirst(&cmd) == RECEIVE_EXIT);
    unplug_card();
    reset = 0;
    rx_level = 0;
    enter_card();
    exit_forced = false;
}

/* The console went off in the middle of a transaction and left the card
 * selected: no deselect comes. Every wait ends, and Core 1 answers the exit. */
static void test_exit_in_transaction(void) {
    uint8_t byte;

    /* For the next byte of a command */
    transaction_open = true;
    select_again();
    rx_level = 0;
    card_wanted = false;
    force_exit();
    assert(gc_receive(&byte) == RECEIVE_RESET);
    check_forced_exit();

    /* For a payload */
    transaction_open = true;
    select_again();
    card_wanted = false;
    dma_channel_configure(DMA_WRITE_CHAN, &dma_write_config, &byte, &pio0->rxf[cmd_reader.sm], 1, false);
    assert(gc_mc_start_dma(DMA_WRITE_CHAN));
    on_spin = force_exit;
    assert(!gc_mc_wait_dma(DMA_WRITE_CHAN));
    pio_enabled = true;
    check_forced_exit();
    assert(!dma_channel_is_busy(DMA_WRITE_CHAN));

    /* For the end of an MMCE sector */
    assert(gc_mmceman_block_request_read_sector(8, 2));
    on_spin = gc_mmceman_block_task_spin;
    mc_block_read_ready();
    transaction_open = true;
    select_again();
    card_wanted = false;
    rx_level = 1;
    on_spin = force_exit;
    mc_block_read();
    assert(block_buffer && channels[EXI_READ].hw.transfer_count != 0);
    rx_level = 0;
    check_forced_exit();
    assert(!block_buffer && gc_mmceman_block_idle() && !dma_channel_is_busy(DMA_BLOCK_READ_CHAN));

    /* For the deselect, with bytes nobody reads */
    transaction_open = true;
    select_again();
    card_wanted = false;
    rx_level = 2;
    assert(!switch_requested());
    force_exit();
    check_forced_exit();

    on_spin = NULL;
    pins[PIN_GC_SEL] = true;
    sector_reads = 0;
}

/* mc_main_loop() returns from waiting for a command when the card is to go
 * off the bus; mc_off_loop() goes on waiting in the same transaction */
static void test_receive_exit(void) {
    card_present = pins[PIN_MC_CONNECTED] = true;
    card_wanted = true;
    completion_scheduled = false;
    block_buffer = NULL;
    on_spin = NULL;

    /* The last transaction ended (deselect), no command yet */
    transaction_open = true;
    reset = 1;
    rx_level = 0;
    card_wanted = false;
    uint8_t cmd = 0;
    assert(gc_receiveFirst(&cmd) == RECEIVE_EXIT && !transaction_open && !reset);
    unplug_card();
    assert(!card_present && !pins[PIN_MC_CONNECTED]);

    /* The next command arrives without another deselect */
    rx_level = 1;
    pio0->rxf[cmd_reader.sm] = 0x52;
    assert(gc_receiveFirst(&cmd) == RECEIVE_OK && cmd == 0x52 && transaction_open);
    gc_memory_card_enter();
}

static void test_card_switch(void) {
    card_present = card_wanted = pins[PIN_MC_CONNECTED] = true;
    cardman_idle = true;
    int_fifo = false;
    on_spin = NULL;

    /* An MMCE block read holds the card on the bus: its next command could not
     * reach the card. A sector waiting for its fetch, or command bytes waiting,
     * too. */
    card_wanted = false;
    assert(gc_mmceman_block_request_read_sector(8, 2));
    core1_switch();
    assert(card_present);
    gc_mmceman_block_cancel();
    uint8_t sector[512];
    block_buffer = sector;
    core1_switch();
    assert(card_present);
    block_buffer = NULL;
    rx_level = 1;
    core1_switch();
    assert(card_present);
    rx_level = 0;
    core1_switch();
    assert(!card_present && !pins[PIN_MC_CONNECTED]);

    /* A select that started before presence dropped still gets MMCE */
    assert(gc_mmceman_block_request_read_sector(8, 2));

    /* Set Access Mode is refused while the card loads */
    select_again();
    rx_level = 1;
    pio0->rxf[cmd_reader.sm] = 1;
    on_spin = deselect;
    int_fifo = false;
    mc_block_set_accessmode();
    assert(mmceman_cmd == 0 && !int_fifo && !gc_mmceman_block_idle());

    /* Back once requested and loaded, without an INT during the block read */
    core1_switch();
    assert(!card_present);
    cardman_idle = false;
    gc_memory_card_enter();
    core1_switch();
    assert(!card_present && !pins[PIN_MC_CONNECTED]);
    cardman_idle = true;
    card_state = 0;
    interrupt_enable = 1;
    core1_switch();
    assert(card_present && pins[PIN_MC_CONNECTED] && card_state == CARD_READY && !interrupt_enable);
    assert(!int_fifo);
    gc_mmceman_block_cancel();

    /* With MMCE idle, the INT tells the host the card is back */
    exit_card(core1_switch);
    gc_memory_card_enter();
    core1_switch();
    assert(card_present && int_fifo);
    int_fifo = false;

    /* A card with the flash ID of the last unlock comes back unlocked */
    unlock_kept = true;
    exit_card(core1_switch);
    gc_memory_card_enter();
    core1_switch();
    assert(card_present && card_state == (CARD_READY | CARD_UNLOCKED));
    unlock_kept = false;
    int_fifo = false;
}

static void test_block_reads(void) {
    fail_read_sector = 8;
    int_fifo = false;
    on_spin = gc_mmceman_block_task_spin;
    assert(gc_mmceman_block_request_read_sector(8, 1));
    mc_block_read_ready();
    assert(!block_buffer && !int_fifo && gc_mmceman_block_idle());
    gc_mmceman_block_task();
    assert(sector_reads == 1);

    fail_read_sector = 10;
    assert(gc_mmceman_block_request_read_sector(9, 3));
    gc_mmceman_block_task();
    assert(gc_mmceman_block_read_result(&block_buffer) && block_buffer[0] == 9);
    assert(!gc_mmceman_block_idle());
    assert(gc_mmceman_block_next_read());
    mc_block_read_ready();
    assert(!block_buffer && !int_fifo && gc_mmceman_block_idle());
    gc_mmceman_block_task();
    assert(sector_reads == 3);

    /* A sector nobody fetched (console off) does not get into the device ID */
    assert(gc_mmceman_block_request_read_sector(11, 1));
    on_spin = gc_mmceman_block_task_spin;
    mc_block_read_ready();
    assert(block_buffer && int_fifo);
    select_again();
    rx_level = 1;
    pio0->rxf[cmd_reader.sm] = MCE_GET_DEV_ID;
    mc_mce_cmd();
    assert(block_buffer && !dma_channel_is_busy(DMA_BLOCK_READ_CHAN));
    block_buffer = NULL;
    block_dma_ready = int_fifo = false;
    gc_mmceman_block_cancel();

    cancel_read_in_flight = true;
    assert(gc_mmceman_block_request_read_sector(9, 2));
    gc_mmceman_block_task();
    assert(gc_mmceman_block_read_result(&block_buffer) && !block_buffer);
    assert(gc_mmceman_block_idle() && sector_reads == 5);
    cancel_read_in_flight = false;

    assert(gc_mmceman_block_request_read_sector(9, 1));
    gc_mmceman_block_task();
    assert(gc_mmceman_block_read_result(&block_buffer) && block_buffer[0] == 9);
    assert(!gc_mmceman_block_idle());
    assert(!gc_mmceman_block_next_read() && gc_mmceman_block_idle());
    block_buffer = NULL;
}

static void test_block_writes(void) {
    assert(!gc_mmceman_block_request_write_sector(70, 2));
    assert(!gc_mmceman_block_write_buffer() && !gc_mmceman_block_write_data());
    assert(sector_writes == 0);

    gc_mmceman_block_set_exclusive(true);
    fail_write_sector = 71;
    on_spin = gc_mmceman_block_task_spin;
    /* A new request replaces one the host gave up on, both ways */
    assert(gc_mmceman_block_request_write_sector(70, 3));
    assert(gc_mmceman_block_request_read_sector(8, 1) && !gc_mmceman_block_write_buffer());
    assert(gc_mmceman_block_request_write_sector(70, 3) && gc_mmceman_block_write_buffer());
    gc_mmceman_block_write_buffer()[0] = 70;
    assert(gc_mmceman_block_write_data() && !gc_mmceman_block_idle());
    gc_mmceman_block_write_buffer()[0] = 71;
    assert(!gc_mmceman_block_write_data() && gc_mmceman_block_idle());
    assert(!gc_mmceman_block_write_buffer() && sector_writes == 2);
    gc_mmceman_block_task();
    assert(sector_writes == 2);

    /* A mode change cancels the unwritten tail before Core 0 remounts. */
    assert(gc_mmceman_block_request_write_sector(70, 2));
    unsigned writes_before = psram_writes;
    gc_mc_write();
    mc_erase_sector();
    assert(psram_writes == writes_before);
}

static void finish_readonly_transition(void) {
    assert(mmceman_cmd == MMCEMAN_CMDS_SET_ACCESS_MODE && mmceman_mode == 0);
    assert(gc_mmceman_block_idle() && !gc_mmceman_block_write_buffer() && !block_buffer);
    gc_mmceman_block_set_exclusive(false);
    mmceman_cmd = 0;
}

static void deselect_readonly(void) {
    deselect();
    on_spin = finish_readonly_transition;
}

static void test_readonly_cancels_blocks(void) {
    assert(gc_mmceman_block_is_exclusive() && !gc_mmceman_block_idle());
    pio_enabled = true;
    select_again();
    initial_rx_level = 0;
    rx_level = 1;
    pio0->rxf[cmd_reader.sm] = 0;
    int_fifo = false;
    on_spin = deselect_readonly;
    mc_block_set_accessmode();
    assert(!gc_mmceman_block_is_exclusive() && int_fifo && gc_mmceman_block_idle());
    assert(!gc_mmceman_block_write_buffer() && sector_writes == 2);
}

int main(void) {
    dat_writer.sm = 1;
    clock_probe.sm = 2;
    int_driver.sm = 3;
    completion_alarm = 2;
    static iobank0_mock_t iobank0;
    iobank0_hw = &iobank0;
    DMA_WAIT_CHAN = EXI_WAIT;
    DMA_WRITE_CHAN = EXI_WRITE;
    DMA_BLOCK_READ_CHAN = EXI_READ;
    PIO_SPI_DMA_TX_CMD_CHAN = QSPI_TX_CMD;
    PIO_SPI_DMA_RX_CMD_CHAN = QSPI_RX_CMD;
    PIO_SPI_DMA_TX_DATA_CHAN = QSPI_TX;
    PIO_SPI_DMA_RX_DATA_CHAN = QSPI_RX;
    pins[PSRAM_CS] = true;

    test_psram_completion();
    test_address_bounds();
    test_deselect();
    test_write_command();
    test_card_completion();
    test_exit();
    test_exit_in_transaction();
    test_receive_exit();
    test_card_switch();
    test_block_reads();
    test_block_writes();
    test_readonly_cancels_blocks();
    /* Deselect after nine ID bytes must not publish a partial ID. */
    reset = 1;
    pio0->rxf[cmd_reader.sm] = 'A';
    rx_level = 9;
    mc_set_game_id();
    assert(!ids);
    rx_level = 10;
    mc_set_game_id();
    assert(ids == 1);
    rx_level = 64;
    mc_set_game_name();
    assert(names == 1 && !rx_level);
    puts("GameCube card, EXI DMA, and PSRAM regression tests passed");
    return 0;
}
