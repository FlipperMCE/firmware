#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

typedef unsigned int uint;
typedef volatile uint8_t io_rw_8;
typedef struct { uint32_t rxf[4], txf[4], irq, fdebug; } mock_pio_t, *PIO;
typedef struct { uint32_t read_addr, transfer_count; } dma_channel_hw_t;
typedef struct { uint32_t ints[4]; } io_bank0_irq_ctrl_hw_t;
typedef struct {
    uint32_t intr[4];
    io_bank0_irq_ctrl_hw_t proc0_irq_ctrl, proc1_irq_ctrl;
} iobank0_mock_t;
typedef void (*gpio_irq_callback_t)(uint, uint32_t);
typedef int dma_channel_config;
typedef int critical_section_t;
/* pio_qspi_dma_abort(); the tests do not cancel transfers */
static struct { volatile uint32_t abort; } dma_hw_mock;
#define dma_hw (&dma_hw_mock)

#define __time_critical_func(name) name
#define __no_inline_not_in_flash_func(name) name
#define DPRINTF(...) ((void)0)
#define QPRINTF(...) ((void)0)
#define fatal(...) abort()
#define PIN_GC_SEL 1
#define PIN_GC_CLK 2
#define PIN_GC_DI 3
#define PIN_GC_DO 4
#define PIN_GC_INT 5
#define PIN_SENSE 6
#define PSRAM_CS 7
#define PSRAM_DAT 8
#define PSRAM_CLK 12
#define PSRAM_CLKDIV 2
#define GPIO_IRQ_EDGE_RISE 8
#define GPIO_FUNC_SIO 5
#define PIO_FDEBUG_RXSTALL_LSB 0
#define PIO_FDEBUG_TXSTALL_LSB 24
#define NUM_CORES 2
#define NUM_BANK0_GPIOS 30
#define check_gpio_param(pin) ((void)(pin))

static mock_pio_t pio_regs[2];
#define pio0 (&pio_regs[0])
#define pio1 (&pio_regs[1])
static iobank0_mock_t *iobank0_hw;
static uint8_t cache[512 * 3];
bool gc_dirty_empty(void);
bool sd_read_sector_timeout(uint32_t sector, uint8_t *buf, uint32_t timeout_ms);
bool sd_write_sector_timeout(uint32_t sector, const uint8_t *buf, uint32_t timeout_ms);

static void tight_loop_contents(void);
static void gpio_put(uint pin, bool high);
static bool gpio_get(uint pin);
static uint32_t gpio_get_irq_event_mask(uint pin);
static uint32_t save_and_disable_interrupts(void);
static void restore_interrupts(uint32_t state);
static void critical_section_enter_blocking(critical_section_t *crit);
static void critical_section_exit(critical_section_t *crit);
static bool dma_channel_is_busy(uint channel);
static dma_channel_hw_t *dma_channel_hw_addr(uint channel);
static void dma_channel_abort(uint channel);
static void dma_channel_acknowledge_irq0(uint channel);
static bool dma_channel_get_irq0_status(uint channel);
static void dma_start_channel_mask(uint32_t mask);
static void dma_channel_set_trans_count(uint channel, uint32_t count, bool trigger);
static void dma_channel_configure(uint channel, const dma_channel_config *config, volatile void *write_addr,
                                  const volatile void *read_addr, uint32_t count, bool trigger);
static bool pio_sm_is_rx_fifo_empty(PIO pio, uint sm);
static uint pio_sm_get_rx_fifo_level(PIO pio, uint sm);
static uint32_t pio_sm_get(PIO pio, uint sm);
static void pio_set_sm_mask_enabled(PIO pio, uint32_t mask, bool enabled);
static void pio_enable_sm_mask_in_sync(PIO pio, uint32_t mask);
static void pio_sm_clear_fifos(PIO pio, uint sm);
static void pio_interrupt_clear(PIO pio, uint irq);
static bool pio_sm_is_tx_fifo_empty(PIO pio, uint sm);
static void pio_sm_put(PIO pio, uint sm, uint32_t data);
static uint32_t time_us_32(void);
static uint64_t time_us_64(void);
static void gc_dirty_lockout_renew(void);
static void gc_dirty_lock(void);
static void gc_dirty_unlock(void);
static void gc_dirty_mark(uint32_t segment);

/* Timer alarm: the tests arm it through timer_hw and fire it by hand */
typedef struct { uint32_t timerawh, timerawl, alarm[4], armed, intr, inte; } mock_timer_t;
static mock_timer_t mock_timer;
#define timer_hw (&mock_timer)
#define TIMER_IRQ_0 0
#define hw_set_bits(reg, mask) (*(reg) |= (mask))
#define hw_clear_bits(reg, mask) (*(reg) &= ~(mask))
#define hardware_alarm_claim_unused(...) 0
#define hardware_alarm_unclaim(...) ((void)0)
#define critical_section_init(crit) ((void)(crit))
#define critical_section_deinit(crit) ((void)(crit))
#define get_core_num() 1u
#define pio_sm_is_tx_fifo_full(...) false
#define pio_restart_sm_mask(...) ((void)0)
#define pio_encode_jmp(...) 0
static unsigned pio_execs;
#define pio_sm_exec(...) ((void)pio_execs++)
#define pio_sm_set_pindirs_with_mask(...) ((void)0)
#define pio_sm_set_set_pins(...) ((void)0)
#define pio_add_program(...) 0
#define pio_remove_program(...) ((void)0)
#define pio_claim_unused_sm(...) 0
#define pio_sm_unclaim(...) ((void)0)
#define pio_sm_claim(...) ((void)0)
#define pio_encode_out(...) 0
#define pio_null 0
#define dat_writer_wrap_target 0
#define cmd_reader_wrap_target 1
#define cmd_reader_offset_skip 0
#define pio_get_dreq(...) 0
#define pio_spi_init(...) ((void)0)
#define pio_qspi_init(...) ((void)0)
#define cmd_reader_program_init(...) ((void)0)
#define dat_writer_program_init(...) ((void)0)
#define clock_probe_program_init(...) ((void)0)
#define int_driver_program_init(...) ((void)0)
#define pio_encode_set(...) 0
#define pio_pins 0
#define pio_sm_set_enabled(...) ((void)0)
#define pio_sm_restart(...) ((void)0)
#define pio_sm_set_pins_with_mask(...) ((void)0)
#define pio_gpio_init(...) ((void)0)
#define gpio_set_function(...) ((void)0)
#define clk_sys 0
#define clock_get_hz(...) 125000000u
#define gpio_init(...) ((void)0)
#define gpio_set_dir(...) ((void)0)
#define gpio_disable_pulls(...) ((void)0)
#define gpio_set_drive_strength(...) ((void)0)
#define gpio_set_slew_rate(...) ((void)0)
static void gpio_set_irq_enabled(uint pin, uint32_t events, bool enabled);
#define gpio_acknowledge_irq(...) ((void)0)
#define pio_sm_set_consecutive_pindirs(...) ((void)0)
#define irq_add_shared_handler(...) ((void)0)
#define irq_remove_handler(...) ((void)0)
#define irq_set_enabled(...) ((void)0)
#define irq_set_exclusive_handler(...) ((void)0)
#define dma_claim_unused_channel(...) 0
#define dma_channel_unclaim(...) ((void)0)
#define dma_channel_get_default_config(...) 0
#define dma_channel_set_irq0_enabled(...) ((void)0)
#define dma_channel_set_read_addr(...) ((void)0)
#define channel_config_set_read_increment(...) ((void)0)
#define channel_config_set_write_increment(...) ((void)0)
#define channel_config_set_transfer_data_size(...) ((void)0)
#define channel_config_set_dreq(...) ((void)0)
#define channel_config_set_chain_to(...) ((void)0)
#define sleep_ms(...) ((void)0)
#define multicore_lockout_victim_init() ((void)0)
#define multicore_reset_core1() ((void)0)
#define watchdog_reboot(...) abort()
#define multicore_launch_core1(...) ((void)0)
#define gc_dirty_task() ((void)0)
#define gc_dirty_init() ((void)0)
