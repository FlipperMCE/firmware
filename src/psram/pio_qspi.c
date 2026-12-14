/**
 * Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <stdbool.h>
#include <stdatomic.h>

#include "pico/time.h"
#include "pio_qspi.h"
#include "config.h"
#include "hardware/dma.h"
#include "hardware/sync.h"


int PIO_SPI_DMA_TX_CMD_CHAN = -1;
int PIO_SPI_DMA_RX_CMD_CHAN = -1;
int PIO_SPI_DMA_TX_DATA_CHAN = -1;
int PIO_SPI_DMA_RX_DATA_CHAN = -1;

#define WAIT_CYCLES (4)

/*
 * The data pins' direction, with one SET from the state machine (its SET
 * pins are the data pins, see pio_qspi_dma_init()). SCK stays low (side 0).
 * Only while the state machine waits at `out` for data, see wait_cmd_sent().
 */
static inline void __time_critical_func(set_data_pindirs)(const pio_spi_inst_t *spi, bool out) {
    pio_sm_exec(spi->pio, spi->sm, pio_encode_set(pio_pindirs, out ? 0xfu : 0u));
}

/* Until every bit written is on the bus: the TX FIFO is empty and the state
 * machine waits at `out` for more (TXSTALL), with SCK low. The bytes it read
 * meanwhile stay in the RX FIFO: the reads after the command count them as
 * wait cycles (WAIT_CYCLES, `i < 4`). */
static inline void __time_critical_func(wait_cmd_sent)(const pio_spi_inst_t *spi) {
    const uint32_t stall = 1u << (PIO_FDEBUG_TXSTALL_LSB + spi->sm);
    while (!pio_sm_is_tx_fifo_empty(spi->pio, spi->sm))
        tight_loop_contents();
    spi->pio->fdebug = stall;
    while (!(spi->pio->fdebug & stall))
        tight_loop_contents();
}

void __time_critical_func(pio_spi_write8_read8_blocking)(const pio_spi_inst_t *spi, uint8_t *src, size_t srclen, uint8_t *dst,
                                                         size_t dstlen) {
    io_rw_8 *txfifo = (io_rw_8 *) &spi->pio->txf[spi->sm];
    io_rw_8 *rxfifo = (io_rw_8 *) &spi->pio->rxf[spi->sm];

    while (srclen) {
        if (!pio_sm_is_tx_fifo_full(spi->pio, spi->sm)) {
            *txfifo = *src++;
            (void) *rxfifo;
            --srclen;
        }
    }

    while (dstlen) {
        if (!pio_sm_is_rx_fifo_empty(spi->pio, spi->sm)) {
            *txfifo = 0;
            *dst++ = *rxfifo;
            --dstlen;
        }
    }
}

void __time_critical_func(pio_qspi_write8_read8_blocking)(const pio_spi_inst_t *spi, uint8_t *cmd,
                                                          uint8_t *src, size_t srclen,
                                                          uint8_t *dst, size_t dstlen) {
    io_rw_8 *txfifo = (io_rw_8 *) &spi->pio->txf[spi->sm];
    io_rw_8 *rxfifo = (io_rw_8 *) &spi->pio->rxf[spi->sm];

    set_data_pindirs(spi, true);

    for (int i = 0; i < 4;) {
        if (!pio_sm_is_tx_fifo_full(spi->pio, spi->sm)) {
            *txfifo = *cmd++;
            (void) *rxfifo;
            i++;
        }
    }

    while (srclen) {
        if (!pio_sm_is_tx_fifo_full(spi->pio, spi->sm)) {
            *txfifo = *src++;
            (void) *rxfifo;
            --srclen;
        }
    }

    wait_cmd_sent(spi);
    set_data_pindirs(spi, false);

    int i = 0;
    while (dstlen) {
        if (!pio_sm_is_rx_fifo_empty(spi->pio, spi->sm)) {
            if (i < 4)  {
                // wait cycles
                *txfifo = 0;
                (void) *rxfifo;
                ++i;
            } else {
                *txfifo = 0;
                *dst++ = *rxfifo;
                --dstlen;
            }
        }
    }
}

static dma_channel_config dma_tx_data_conf, dma_rx_data_conf,
                          dma_tx_cmd_conf, dma_rx_cmd_conf;
static volatile bool dma_active = false;

static void (*dma_done_cb)(void);

void __time_critical_func(pio_qspi_write8_dma)(const pio_spi_inst_t *spi, uint32_t addr, uint8_t *src, size_t srclen, void (*cb)(void)) {
    io_rw_8 *txfifo = (io_rw_8 *) &spi->pio->txf[spi->sm];
    io_rw_8 *rxfifo = (io_rw_8 *) &spi->pio->rxf[spi->sm];

    dma_active = true;
    dma_done_cb = cb;
    gpio_put(spi->cs_pin, 0);

    set_data_pindirs(spi, true);

    static uint8_t cmd_write[4] = { 0x38 };
    cmd_write[1] = (addr & 0xFF0000) >> 16;
    cmd_write[2] = (addr & 0xFF00) >> 8;
    cmd_write[3] = (addr & 0xFF);

    //dma_claim_mask(1 << PIO_SPI_DMA_TX_DATA_CHAN | 1 << PIO_SPI_DMA_TX_CMD_CHAN | 1 << PIO_SPI_DMA_RX_DATA_CHAN | 1 << PIO_SPI_DMA_RX_CMD_CHAN );

    static uint8_t zero = 0;
    channel_config_set_write_increment(&dma_tx_data_conf, false);
    channel_config_set_read_increment(&dma_tx_data_conf, true);
    dma_channel_configure((uint8_t)PIO_SPI_DMA_TX_DATA_CHAN, &dma_tx_data_conf, txfifo, src, srclen, false);

    channel_config_set_write_increment(&dma_tx_cmd_conf, false);
    channel_config_set_read_increment(&dma_tx_cmd_conf, true);
    channel_config_set_chain_to(&dma_tx_cmd_conf, (uint8_t)PIO_SPI_DMA_TX_DATA_CHAN);
    dma_channel_configure((uint8_t)PIO_SPI_DMA_TX_CMD_CHAN, &dma_tx_cmd_conf, txfifo, cmd_write, sizeof(cmd_write), false);

    channel_config_set_write_increment(&dma_rx_data_conf, false);
    channel_config_set_read_increment(&dma_rx_data_conf, false);
    dma_channel_configure((uint8_t)PIO_SPI_DMA_RX_DATA_CHAN, &dma_rx_data_conf, &zero, rxfifo, sizeof(cmd_write) + srclen, false);

    dma_start_channel_mask(1 << PIO_SPI_DMA_TX_CMD_CHAN | 1 << PIO_SPI_DMA_RX_DATA_CHAN);
}

void __time_critical_func(pio_qspi_read8_dma)(const pio_spi_inst_t *spi, uint32_t addr, uint8_t *dst, size_t dstlen, void (*cb)(void)) {
    io_rw_8 *txfifo = (io_rw_8 *) &spi->pio->txf[spi->sm];
    io_rw_8 *rxfifo = (io_rw_8 *) &spi->pio->rxf[spi->sm];

    dma_active = true;
    dma_done_cb = cb;
    gpio_put(spi->cs_pin, 0);

    set_data_pindirs(spi, true);

    uint8_t cmd_read[4] = { 0xEB, (addr & 0xFF0000) >> 16, (addr & 0xFF00) >> 8, (addr & 0xFF) };
    for (int i = 0; i < 4;) {
        if (!pio_sm_is_tx_fifo_full(spi->pio, spi->sm)) {
            *txfifo = cmd_read[i];
            (void) *rxfifo;
            i++;
        }
    }

    /* The command is out before the data pins turn around */
    wait_cmd_sent(spi);
    set_data_pindirs(spi, false);

//    dma_claim_mask(1 << PIO_SPI_DMA_TX_DATA_CHAN | 1 << PIO_SPI_DMA_TX_CMD_CHAN | 1 << PIO_SPI_DMA_RX_DATA_CHAN | 1 << PIO_SPI_DMA_RX_CMD_CHAN );

    static uint8_t zero = 0;
    channel_config_set_write_increment(&dma_tx_data_conf, false);
    channel_config_set_read_increment(&dma_tx_data_conf, false);
    channel_config_set_write_increment(&dma_rx_data_conf, true);
    channel_config_set_read_increment(&dma_rx_data_conf, false);
    dma_channel_configure((uint8_t)PIO_SPI_DMA_TX_DATA_CHAN, &dma_tx_data_conf, txfifo, &zero, dstlen, false);
    dma_channel_configure((uint8_t)PIO_SPI_DMA_RX_DATA_CHAN, &dma_rx_data_conf, dst, rxfifo, dstlen, false);

    channel_config_set_write_increment(&dma_tx_cmd_conf, false);
    channel_config_set_read_increment(&dma_tx_cmd_conf, false);
    channel_config_set_write_increment(&dma_rx_cmd_conf, false);
    channel_config_set_read_increment(&dma_rx_cmd_conf, false);
    channel_config_set_chain_to(&dma_tx_cmd_conf, (uint8_t)PIO_SPI_DMA_TX_DATA_CHAN);
    channel_config_set_chain_to(&dma_rx_cmd_conf, (uint8_t)PIO_SPI_DMA_RX_DATA_CHAN);
    dma_channel_configure((uint8_t)PIO_SPI_DMA_TX_CMD_CHAN, &dma_tx_cmd_conf, txfifo, &zero, WAIT_CYCLES, true);
    dma_channel_configure((uint8_t)PIO_SPI_DMA_RX_CMD_CHAN, &dma_rx_cmd_conf, &zero, rxfifo, WAIT_CYCLES, true);
}

static void __time_critical_func(dma_rx_done)(void) {
    /* note that this irq is called by core0 despite most dma tx started by core1 */
    if (dma_channel_get_irq0_status((uint8_t)PIO_SPI_DMA_RX_DATA_CHAN)) {
        dma_channel_acknowledge_irq0((uint8_t)PIO_SPI_DMA_RX_DATA_CHAN);
        gpio_put(PSRAM_CS, 1);
        if (dma_done_cb)
            dma_done_cb();

        /* The next transfer can start only after CS and the callback are done. */
        atomic_thread_fence(memory_order_release);
        dma_active = false;
    }
}

bool __time_critical_func(pio_qspi_dma_active)(void) {
    return dma_active;
}

void pio_qspi_dma_init(const pio_spi_inst_t *spi) {
    /* set_data_pindirs(): the program uses no SET otherwise */
    pio_sm_set_set_pins(spi->pio, spi->sm, PSRAM_DAT, 4);
    //dma_claim_mask(1 << PIO_SPI_DMA_TX_DATA_CHAN | 1 << PIO_SPI_DMA_TX_CMD_CHAN | 1 << PIO_SPI_DMA_RX_DATA_CHAN | 1 << PIO_SPI_DMA_RX_CMD_CHAN );
    PIO_SPI_DMA_TX_DATA_CHAN = dma_claim_unused_channel(true);
    PIO_SPI_DMA_RX_CMD_CHAN = dma_claim_unused_channel(true);
    PIO_SPI_DMA_TX_CMD_CHAN = dma_claim_unused_channel(true);
    PIO_SPI_DMA_RX_DATA_CHAN = dma_claim_unused_channel(true);

    dma_tx_cmd_conf = dma_channel_get_default_config((uint8_t)PIO_SPI_DMA_TX_CMD_CHAN);
    channel_config_set_transfer_data_size(&dma_tx_cmd_conf, DMA_SIZE_8);
    channel_config_set_dreq(&dma_tx_cmd_conf, pio_get_dreq(spi->pio, spi->sm, true));

    dma_rx_cmd_conf = dma_channel_get_default_config((uint8_t)PIO_SPI_DMA_RX_CMD_CHAN);
    channel_config_set_transfer_data_size(&dma_rx_cmd_conf, DMA_SIZE_8);
    channel_config_set_dreq(&dma_rx_cmd_conf, pio_get_dreq(spi->pio, spi->sm, false));

    dma_tx_data_conf = dma_channel_get_default_config((uint8_t)PIO_SPI_DMA_TX_DATA_CHAN);
    channel_config_set_transfer_data_size(&dma_tx_data_conf, DMA_SIZE_8);
    channel_config_set_dreq(&dma_tx_data_conf, pio_get_dreq(spi->pio, spi->sm, true));

    dma_rx_data_conf = dma_channel_get_default_config((uint8_t)PIO_SPI_DMA_RX_DATA_CHAN);
    channel_config_set_transfer_data_size(&dma_rx_data_conf, DMA_SIZE_8);
    channel_config_set_dreq(&dma_rx_data_conf, pio_get_dreq(spi->pio, spi->sm, false));
    dma_channel_set_irq0_enabled((uint8_t)PIO_SPI_DMA_RX_DATA_CHAN, true);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_rx_done);
    irq_set_enabled(DMA_IRQ_0, true);
}
