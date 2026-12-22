/*
 * SDGecko Mode, Core 1 side: EXI transport and SD SPI-mode protocol.
 *
 * Transport model:
 *  - sdg_reader (PIO1) pushes every MOSI byte clocked while selected.
 *  - sdg_writer (PIO0) shifts out whatever is in its TX FIFO and 0xFF when it
 *    is empty, so idle/NCR/NAC bytes need no CPU. All response and data bytes
 *    are fed by one DMA channel.
 *  - Like a real card, the writer shifts on every clock, also while CS is
 *    high: in slot B and SP2 libogc2 (DMA transfer mode) and Swiss (sd-v2)
 *    read responses, tokens and data with EXI_SelectSD, i.e. without CS, so
 *    that the data block can use EXI DMA. In slot A they read with CS.
 *  - Byte alignment of the writer therefore has to survive without CS edges.
 *    Nothing touches its program flow while the host may be clocking, except
 *    entering the write receiver, which re-aligns itself on the start token.
 *    A CS rising edge only re-aligns it if it is found mid-byte and sdg_cswatch
 *    shows that no clock has happened since the deselect.
 *
 * Host behaviour this relies on (libogc2 sdgecko.c, Swiss sdgecko/sd.c):
 *  - MOSI is 0xFF while the host reads, so command starts are unambiguous.
 *  - R1 and the 0xFE data token are polled, so response latency is free.
 *  - A command is sent within one selection.
 *  - An EXI ID probe (0x00 0x00, then 4 bytes read, at 1 MHz) comes before the
 *    card is mounted, also after the console was switched off in the middle of
 *    a read. An SD Gecko loses its power then; FlipperMCE may not.
 *  - In slot A, clocks for other devices on EXI channel 0 also reach the
 *    writer. They consume MISO bytes just as they would from a real card, so
 *    the host must not interleave them with a pending response (libogc2 and
 *    Swiss hold the EXI lock per transaction).
 *
 * Writes (CMD24/CMD25): the data response must be the byte right after the
 * CRC (Swiss reads exactly that byte, in the same transaction), which is far
 * too fast for the CPU. The writer state machine therefore runs a small
 * receiver (see sdgecko_spi.pio): it shifts out R1, finds the start token's
 * first 0 bit and counts the block bits itself, then drives the data
 * response and busy. Core 1 only receives the payload by DMA, hands it to
 * Core 0 and ends busy once the sector is written.
 */
#include "sdgecko.h"
#include <stdatomic.h>
#include "sdgecko_internal.h"

#include <string.h>

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/structs/iobank0.h"
#include "hardware/sync.h"
#include "pico/multicore.h"

#include "sdgecko_spi.pio.h"

/* The writer needs a whole instruction memory: PIO0, which the memory card
 * mode releases. Reader and cswatch share PIO1 with the PSRAM driver. */
#define SDG_PIO_IN  pio1 /* reader, cswatch */
#define SDG_PIO_OUT pio0 /* writer */

#define R1_IDLE      0x01u
#define R1_ILLEGAL   0x04u
#define R1_CRC       0x08u
#define R1_ADDRESS   0x20u
#define R1_PARAMETER 0x40u

#define DRESP_ACCEPTED 0xE5u /* data response "accepted"; bits 7..5 undefined */
#define DRESP_WRITE    0xEDu

/* Payload and CRC16 bits after the token's last bit, minus 1 (jmp x-- loop) */
#define WRX_COUNT (SDG_BLOCK_SIZE * 8u + 16u - 1u)

static uint reader_sm, cswatch_sm, writer_sm;
static uint reader_offset, cswatch_offset, writer_offset;
static uint tx_dma, rx_dma;
/* absolute writer PCs */
static uint pc_wrx_r1, pc_wrx, pc_wrx_bit0, pc_stop, pc_byte_start, pc_boundary;

/* Protocol state (Core 1 only) */
static bool idle;
static bool app_cmd;
static bool crc_enabled;
static uint8_t cmd_buf[6];
static uint8_t cmd_len;
static volatile bool id_probed; /* realign the writer on the next deselect */

/* Active read */
static bool reading;
static bool holding;       /* tx_dma is streaming slots[tail] */
static uint32_t read_gen;
static uint32_t read_lba;  /* next block to send */
static uint32_t read_left; /* blocks still to send */

/* Active write */
enum { WR_IDLE, WR_TOKEN, WR_DATA, WR_COMMIT };
static uint8_t wr_state;
static bool wr_multi;
static bool wr_reject;          /* CMD25: an earlier block failed, refuse the rest */
static bool wr_failed;          /* reported (and cleared) by CMD13 */
static uint32_t wr_lba;

/* Response buffer: R1 [+R2/R3/R7] or R1, 0xFF, token, up to 64 bytes, CRC16 */
static uint8_t resp[72];

/* -------------------------------------------------------------- transport */

static inline void __time_critical_func(writer_exec)(uint instr) {
    pio_sm_exec(SDG_PIO_OUT, writer_sm, instr);
}

static inline uint __time_critical_func(writer_pc)(void) {
    return pio_sm_get_pc(SDG_PIO_OUT, writer_sm);
}

static inline bool __time_critical_func(writer_fifo_empty)(void) {
    return pio_sm_is_tx_fifo_empty(SDG_PIO_OUT, writer_sm);
}

/* Empty the writer's TX FIFO without stopping it: changing the FIFO join
 * flushes the FIFOs. */
static inline void __time_critical_func(writer_clear_fifo)(void) {
    hw_xor_bits(&SDG_PIO_OUT->sm[writer_sm].shiftctrl, PIO_SM0_SHIFTCTRL_FJOIN_TX_BITS);
    hw_xor_bits(&SDG_PIO_OUT->sm[writer_sm].shiftctrl, PIO_SM0_SHIFTCTRL_FJOIN_TX_BITS);
}

/* Writer must be stopped: OSR = v */
static inline void __time_critical_func(writer_load_osr)(uint32_t v) {
    pio_sm_put(SDG_PIO_OUT, writer_sm, v);
    writer_exec(pio_encode_pull(false, true));
}

static inline bool __time_critical_func(writer_in_receiver)(uint pc) {
    return pc < pc_byte_start;
}

/* Restart the byte loop on a boundary with a 0xFF byte; queued bytes follow */
static inline void __time_critical_func(writer_realign)(void) {
    writer_exec(pio_encode_mov_not(pio_osr, pio_null));
    writer_exec(pio_encode_mov_not(pio_pins, pio_null));
    writer_exec(pio_encode_jmp(pc_byte_start));
}

/*
 * CS rising edge. The host deselects on a byte boundary, so this is where
 * stray state is cleaned up: a token search that sampled just before the
 * deselect, a writer that lost its byte alignment (the receiver took a command
 * for a token, or the host abandoned a data block).
 * All of it is only safe while no clock has followed the deselect: hosts
 * often select again or read CS-less within a few hundred ns, and the IRQ can
 * be later than that. sdg_cswatch tells; otherwise the edge is left alone.
 * The host may start clocking right after that check, too, so a deselect with
 * nothing to clean up must not touch the state machines at all.
 */
static void __time_critical_func(cs_irq_handler)(void) {
    const uint32_t events = GPIO_IRQ_EDGE_RISE;
    iobank0_hw->intr[PIN_GC_SEL / 8] = events << (4 * (PIN_GC_SEL % 8));
    sdg_stats.deselects = sdg_stats.deselects + 1;
    const bool probed = id_probed;
    id_probed = false;

    /* Read the writer first: its position only counts if the watch then still
     * shows that no clock has followed the deselect. */
    const uint pc = writer_pc();
    if (pio_sm_get_pc(SDG_PIO_IN, cswatch_sm) != cswatch_offset + sdg_cswatch_offset_idle)
        return; /* the host is already clocking again */

    /* After an ID probe: drop a partial MOSI byte ("mov isr, null" also clears
     * the shift count) and start the writer on a new byte even if it seems to
     * be at a boundary: it waits for the clock there and within a byte alike.
     * Both are left over when the console was switched off within a byte. */
    if (probed)
        pio_sm_exec(SDG_PIO_IN, reader_sm, pio_encode_mov(pio_isr, pio_null));

    if (pc >= pc_wrx && pc < pc_wrx_bit0) {
        writer_exec(pio_encode_jmp(pc_wrx));      /* token search: start over */
    } else if (pc >= pc_wrx_bit0 && pc < pc_stop) {
        writer_exec(pio_encode_mov(pio_x, pio_null)); /* abandoned data block */
        writer_realign();
    } else if (!writer_in_receiver(pc) && (probed || pc != pc_boundary)) {
        writer_realign();                         /* byte loop mid-byte */
    }
}

static inline bool __time_critical_func(tx_busy)(void) {
    return dma_channel_is_busy(tx_dma);
}

static inline void __time_critical_func(tx_start)(const uint8_t *data, uint32_t len) {
    dma_channel_set_read_addr(tx_dma, data, false);
    dma_channel_set_trans_count(tx_dma, len, true);
}

/*
 * Discard everything queued for MISO (DMA, FIFO and the rest of the
 * look-ahead byte) and return to 0xFF fill. The writer keeps running: every
 * step is a single exec'd instruction that does not touch its program flow,
 * so byte alignment survives even if the host is clocking right now (the
 * byte in flight then turns into a mix of old bits and 1s). Leaving the write
 * receiver does need a jump; hosts only abort a write between transactions.
 */
static void __time_critical_func(tx_flush)(void) {
    uint32_t irq = save_and_disable_interrupts();

    dma_channel_abort(tx_dma);
    writer_clear_fifo();
    writer_exec(pio_encode_mov_not(pio_x, pio_null));   /* fill 0xFF, not busy */
    const uint pc = writer_pc();
    if (writer_in_receiver(pc) && pc != pc_stop)        /* stop: resumes aligned */
        writer_exec(pio_encode_jmp(pc_byte_start));      /* host idle: new byte */
    writer_exec(pio_encode_mov_not(pio_osr, pio_null));  /* rest of byte: 1s */
    writer_exec(pio_encode_mov_not(pio_pins, pio_null)); /* current bit: 1 */

    restore_interrupts(irq);
    sdg_stats.flushes = sdg_stats.flushes + 1;
}

static inline bool __time_critical_func(tx_pending)(void) {
    return holding || tx_busy() || !writer_fifo_empty();
}

/* ------------------------------------------------------------------ reads */

static void __time_critical_func(read_request)(uint32_t lba, uint32_t count) {
    sdg_ring.req_lba = lba;
    sdg_ring.req_count = count;
    atomic_thread_fence(memory_order_release);
    sdg_ring.req_gen = sdg_ring.req_gen + 1;
    read_gen = sdg_ring.req_gen;
}

static void __time_critical_func(read_stop)(void) {
    if (reading || holding) {
        reading = false;
        if (holding) {
            holding = false;
            sdg_ring.tail = sdg_ring.tail + 1;
        }
        read_request(0, 0); /* invalidates all prefetched slots */
    }
}

static void __time_critical_func(read_start)(uint32_t lba, uint32_t count) {
    reading = true;
    read_lba = lba;
    read_left = count;
    read_request(lba, count);
}

static void __time_critical_func(read_service)(void) {
    if (holding) {
        if (tx_busy())
            return;
        /* Last byte is in the FIFO; the slot can be reused. */
        const sdg_slot_t *slot = &sdg_ring.slots[sdg_ring.tail % SDG_SLOT_COUNT];
        const bool error = slot->len != SDG_FRAME_SIZE;
        holding = false;
        sdg_ring.tail = sdg_ring.tail + 1;
        sdg_stats.blocks_sent = sdg_stats.blocks_sent + 1;
        ++read_lba;
        if (--read_left == 0 || error)
            reading = false;
    }

    /* Drop slots of earlier requests */
    while (sdg_ring.tail != sdg_ring.head) {
        atomic_thread_fence(memory_order_acquire);
        if (sdg_ring.slots[sdg_ring.tail % SDG_SLOT_COUNT].gen == read_gen)
            break;
        sdg_ring.tail = sdg_ring.tail + 1;
    }

    if (!reading || tx_busy() || sdg_ring.tail == sdg_ring.head)
        return;

    const sdg_slot_t *slot = &sdg_ring.slots[sdg_ring.tail % SDG_SLOT_COUNT];
    if (slot->lba != read_lba) {
        /* Cannot happen with a consistent producer; resynchronise. */
        read_start(read_lba, read_left);
        return;
    }
    holding = true;
    tx_start(slot->frame, slot->len);
}

/* ----------------------------------------------------------------- writes */

/*
 * CMD24/CMD25 accepted: replace the look-ahead byte by R1 and start the write
 * receiver behind it. Called right after the command. With libogc2 the host
 * is between transactions then; Swiss polls R1 at once, and clocks missed
 * while the writer is stopped only shift where R1 shows up: Swiss takes the
 * first byte with bit 7 clear, and the receiver re-aligns on the token.
 */
static void __time_critical_func(wrx_start_with_r1)(bool multi, uint8_t dresp) {
    uint32_t irq = save_and_disable_interrupts();

    dma_channel_abort(tx_dma);
    pio_sm_set_enabled(SDG_PIO_OUT, writer_sm, false);
    writer_clear_fifo();
    writer_load_osr(WRX_COUNT);
    writer_exec(pio_encode_mov(pio_x, pio_osr));
    writer_load_osr(0);                                  /* R1 = 0x00 */
    writer_exec(pio_encode_out(pio_pins, 1));            /* its bit 7 */
    writer_exec(pio_encode_set(pio_y, 6));
    pio_sm_put(SDG_PIO_OUT, writer_sm, ((uint32_t)multi << 31) | ((uint32_t)dresp << 23));
    writer_exec(pio_encode_jmp(pc_wrx_r1));
    pio_sm_set_enabled(SDG_PIO_OUT, writer_sm, true);

    restore_interrupts(irq);
}

/*
 * CMD25: wait for the next block. Ends busy (DO high) at the same time; a
 * byte clocked during the switch reads as a mix of busy and 1s, which both
 * hosts treat as "not 0xFF yet" (Swiss) or "not busy" (libogc2).
 */
static void __time_critical_func(wrx_start_next)(uint8_t dresp) {
    uint32_t irq = save_and_disable_interrupts();

    pio_sm_set_enabled(SDG_PIO_OUT, writer_sm, false);
    writer_clear_fifo();
    writer_load_osr(WRX_COUNT);
    writer_exec(pio_encode_mov(pio_x, pio_osr));
    writer_load_osr((uint32_t)dresp << 24);
    writer_exec(pio_encode_set(pio_y, 1));               /* CMD25 */
    writer_exec(pio_encode_mov_not(pio_pins, pio_null)); /* DO high */
    writer_exec(pio_encode_jmp(pc_wrx));
    pio_sm_set_enabled(SDG_PIO_OUT, writer_sm, true);

    restore_interrupts(irq);
}

/* End busy: the fill becomes 0xFF again from the next byte on */
static inline void __time_critical_func(writer_release_busy)(void) {
    writer_exec(pio_encode_mov_not(pio_x, pio_null));
}

static void __time_critical_func(write_end)(void) {
    tx_flush();
    wr_state = WR_IDLE;
}

/*
 * Token seen: the payload and CRC follow back to back. The writer counts them
 * and then shifts out the data response; a busy byte queued behind it marks
 * when the response has been clocked out (the FIFO runs empty), with or
 * without CS.
 */
static void __time_critical_func(write_data_start)(void) {
    dma_channel_set_write_addr(rx_dma, sdg_wbuf.data, false);
    dma_channel_set_trans_count(rx_dma, SDG_BLOCK_SIZE + 2u, true);
    pio_sm_put(SDG_PIO_OUT, writer_sm, 0); /* busy */
    wr_state = WR_DATA;
}

static void __time_critical_func(write_data_service)(void) {
    if (dma_channel_is_busy(rx_dma)) {
        /* Token, payload and CRC come in one transaction. The pin, not the
         * CS IRQ, tells: the IRQ of an earlier deselect may run late. */
        if (!gpio_get(PIN_GC_SEL))
            return;
        /* Deselected: let bytes still in flight land, else the host aborted */
        for (int i = 0; i < 100 && dma_channel_is_busy(rx_dma); ++i)
            tight_loop_contents();
        if (dma_channel_is_busy(rx_dma)) {
            dma_channel_abort(rx_dma);
            sdg_stats.write_errors = sdg_stats.write_errors + 1;
            write_end();
            return;
        }
    }

    wr_state = WR_COMMIT;

    const uint8_t *d = sdg_wbuf.data;
    if (crc_enabled &&
        sdg_crc16(d, SDG_BLOCK_SIZE) != (uint16_t)((d[SDG_BLOCK_SIZE] << 8) | d[SDG_BLOCK_SIZE + 1])) {
        /* The response "accepted" is already on its way and cannot be taken
         * back reliably without CS; the error is reported by CMD13 instead
         * (libogc2, the only host with CRC on, checks it after every write). */
        sdg_stats.write_errors = sdg_stats.write_errors + 1;
        wr_failed = true;
        wr_reject = true;     /* fail the rest of a CMD25 visibly */
        return;               /* not written; wbuf stays FREE */
    }
    if (wr_reject)
        return;               /* reported as write error, not written */

    sdg_wbuf.lba = wr_lba;
    atomic_thread_fence(memory_order_release);
    sdg_wbuf.state = SDG_WBUF_PENDING;
}

/* Busy until Core 0 has written the block, then end busy or await the next */
static void __time_critical_func(write_commit_service)(void) {
    const uint32_t state = sdg_wbuf.state;
    if (state == SDG_WBUF_PENDING)
        return;
    if (state != SDG_WBUF_FREE) {
        atomic_thread_fence(memory_order_acquire);
        if (state == SDG_WBUF_DONE_OK) {
            sdg_stats.blocks_written = sdg_stats.blocks_written + 1;
        } else {
            sdg_stats.write_errors = sdg_stats.write_errors + 1;
            wr_failed = true;
            wr_reject = true;
        }
        sdg_wbuf.state = SDG_WBUF_FREE;
    }

    if (!wr_multi) {
        writer_release_busy();
        wr_state = WR_IDLE;
        return;
    }
    /* The response byte must have been clocked out before it is replaced */
    if (!writer_fifo_empty())
        return;
    ++wr_lba;
    wrx_start_next(wr_reject || wr_lba >= sdg_card.sectors ? DRESP_WRITE : DRESP_ACCEPTED);
    if (wr_lba >= sdg_card.sectors)
        wr_reject = true;
    wr_state = WR_TOKEN;
}

/* A command arrived while a write was in progress */
static void __time_critical_func(write_abort)(void) {
    if (wr_state == WR_DATA) {
        dma_channel_abort(rx_dma);
    } else if (wr_state == WR_COMMIT) {
        while (sdg_wbuf.state == SDG_WBUF_PENDING)
            tight_loop_contents();
        wr_multi = false;
        write_commit_service(); /* records the result */
    }
    write_end();
}

/* --------------------------------------------------------------- commands */

static void __time_critical_func(trace)(uint8_t cmd, uint32_t arg, uint8_t r1) {
    uint32_t head = sdg_trace.head;
    if ((uint32_t)(head - sdg_trace.tail) >= SDG_TRACE_COUNT) {
        sdg_trace.dropped = sdg_trace.dropped + 1;
        return;
    }
    sdg_trace_t *t = &sdg_trace.entries[head % SDG_TRACE_COUNT];
    t->cmd = cmd;
    t->arg = arg;
    t->r1 = r1;
    atomic_thread_fence(memory_order_release);
    sdg_trace.head = head + 1;
}

static inline uint8_t __time_critical_func(r1_base)(void) {
    return idle ? R1_IDLE : 0;
}

/* Append a data block (NAC, token, payload, CRC16) after n response bytes */
static uint32_t __time_critical_func(append_data_block)(uint32_t n, const uint8_t *data, uint32_t len) {
    resp[n++] = 0xFF; /* NAC */
    resp[n++] = SDG_TOKEN_START;
    memcpy(&resp[n], data, len);
    n += len;
    const uint16_t crc = sdg_crc16(data, len);
    resp[n++] = (uint8_t)(crc >> 8);
    resp[n++] = (uint8_t)crc;
    return n;
}

static void __time_critical_func(execute)(void) {
    const uint8_t cmd = cmd_buf[0] & 0x3Fu;
    const uint32_t arg = ((uint32_t)cmd_buf[1] << 24) | ((uint32_t)cmd_buf[2] << 16) |
                         ((uint32_t)cmd_buf[3] << 8) | cmd_buf[4];
    const bool acmd = app_cmd && cmd != 55;
    uint32_t n = 1;
    uint8_t r1;

    app_cmd = false;

    if (wr_state != WR_IDLE)
        write_abort();

    /* Any command ends a running read (CMD12 is the normal case). Only
     * flush MISO if something is actually queued; flush before releasing
     * the slot so Core 0 cannot refill it while DMA still reads it. */
    if (tx_pending())
        tx_flush();
    read_stop();

    if (crc_enabled && sdg_crc7(cmd_buf, 5) != cmd_buf[5]) {
        r1 = r1_base() | R1_CRC;
        goto respond;
    }

    if (acmd) {
        switch (cmd) {
            case 41: /* SD_SEND_OP_COND; HCS required, we are SDHC/SDXC */
                if (arg & 0x40000000u)
                    idle = false;
                r1 = r1_base();
                break;
            case 23: /* SET_WR_BLK_ERASE_COUNT: pre-erase hint, ignored */
                r1 = r1_base();
                break;
            case 13: /* SD_STATUS: R2 then a 64-byte status block */
                if (idle) {
                    r1 = R1_IDLE | R1_ILLEGAL;
                    break;
                }
                {
                    static const uint8_t status[64] = {0};
                    r1 = 0;
                    resp[0] = r1;
                    resp[1] = 0x00; /* R2 second byte */
                    n = append_data_block(2, status, sizeof(status));
                }
                trace(0x80 | cmd, arg, r1);
                tx_start(resp, n);
                return;
            default:
                r1 = r1_base() | R1_ILLEGAL;
                break;
        }
        trace(0x80 | cmd, arg, r1);
        resp[0] = r1;
        tx_start(resp, 1);
        return;
    }

    switch (cmd) {
        case 0: /* GO_IDLE_STATE */
            idle = true;
            crc_enabled = false;
            r1 = R1_IDLE;
            goto respond;
        case 8: /* SEND_IF_COND: R7 */
            r1 = r1_base();
            if (((arg >> 8) & 0xFu) != 0x1u) {
                r1 |= R1_PARAMETER;
                goto respond;
            }
            resp[0] = r1;
            resp[1] = 0x00;
            resp[2] = 0x00;
            resp[3] = 0x01;
            resp[4] = (uint8_t)arg;
            n = 5;
            goto respond_buf;
        case 55: /* APP_CMD */
            app_cmd = true;
            r1 = r1_base();
            goto respond;
        case 58: /* READ_OCR: R3, CCS set once ready */
            r1 = r1_base();
            resp[0] = r1;
            resp[1] = idle ? 0x00 : 0xC0;
            resp[2] = 0xFF;
            resp[3] = 0x80;
            resp[4] = 0x00;
            n = 5;
            goto respond_buf;
        case 59: /* CRC_ON_OFF */
            crc_enabled = (arg & 1u) != 0;
            r1 = r1_base();
            goto respond;
        case SDGECKO_EXIT_CMD: /* manufacturer-reserved: back to memory card mode */
            if (arg != SDGECKO_EXIT_ARG) {
                r1 = r1_base() | R1_ILLEGAL;
                goto respond;
            }
            r1 = r1_base();
            sdg_exit_request = true; /* Core 0 switches; R1 goes out meanwhile */
            goto respond;
        default:
            break;
    }

    if (idle) {
        r1 = R1_IDLE | R1_ILLEGAL;
        goto respond;
    }

    switch (cmd) {
        case 9: /* SEND_CSD */
            r1 = 0;
            resp[0] = r1;
            n = append_data_block(1, sdg_card.csd, 16);
            goto respond_buf;
        case 10: /* SEND_CID */
            r1 = 0;
            resp[0] = r1;
            n = append_data_block(1, sdg_card.cid, 16);
            goto respond_buf;
        case 12: /* STOP_TRANSMISSION: stuff byte (look-ahead fill), R1 */
            r1 = 0;
            goto respond;
        case 13: /* SEND_STATUS: R2, "error" after a failed write */
            r1 = 0;
            resp[0] = r1;
            resp[1] = wr_failed ? 0x04 : 0x00;
            wr_failed = false;
            n = 2;
            goto respond_buf;
        case 16: /* SET_BLOCKLEN */
            r1 = arg == SDG_BLOCK_SIZE ? 0 : R1_PARAMETER;
            goto respond;
        case 17: /* READ_SINGLE_BLOCK */
        case 18: /* READ_MULTIPLE_BLOCK */
            if (arg >= sdg_card.sectors) {
                r1 = R1_ADDRESS;
                goto respond;
            }
            r1 = 0;
            read_start(arg, cmd == 17 ? 1u : sdg_card.sectors - arg);
            goto respond;
        case 24: /* WRITE_BLOCK */
        case 25: /* WRITE_MULTIPLE_BLOCK */
            if (arg >= sdg_card.sectors) {
                r1 = R1_ADDRESS;
                goto respond;
            }
            wr_lba = arg;
            wr_multi = cmd == 25;
            wr_reject = false;
            wr_state = WR_TOKEN;
            trace(cmd, arg, 0);
            wrx_start_with_r1(wr_multi, DRESP_ACCEPTED);
            return;
        default:
            r1 = R1_ILLEGAL;
            goto respond;
    }

respond:
    resp[0] = r1;
    n = 1;
respond_buf:
    trace(cmd, arg, r1);
    tx_start(resp, n);
}

/*
 * EXI ID probe: the host looks for a card, so nothing it started before
 * counts any more. The ID has to read 0xFFFFFFFF; what is left of a read
 * would be taken for another device.
 */
static void __time_critical_func(id_probe)(void) {
    if (tx_pending())
        tx_flush();
    read_stop();
    id_probed = true;
}

static inline void __time_critical_func(rx_byte)(uint8_t b) {
    if (wr_state == WR_TOKEN && cmd_len == 0) {
        if (b == (wr_multi ? SDG_TOKEN_MULTI : SDG_TOKEN_START)) {
            write_data_start();
            return;
        }
        if (wr_multi && b == SDG_TOKEN_STOP) {
            write_end(); /* every block is already on the card */
            return;
        }
    }
    if (cmd_len == 0) {
        if (b == 0x00 && wr_state == WR_IDLE)
            id_probe();
        if ((b & 0xC0u) != 0x40u)
            return; /* 0xFF filler */
        cmd_buf[0] = b;
        cmd_len = 1;
        return;
    }
    cmd_buf[cmd_len++] = b;
    if (cmd_len == sizeof(cmd_buf)) {
        cmd_len = 0;
        execute();
    }
}

/* One iteration of the Core 1 loop: MOSI bytes first, then streaming */
static inline void __time_critical_func(core1_step)(void) {
    if (wr_state == WR_DATA) {
        write_data_service(); /* the RX FIFO belongs to rx_dma meanwhile */
        return;
    }
    const bool deselected = gpio_get(PIN_GC_SEL); /* before the FIFO check */
    if (!pio_sm_is_rx_fifo_empty(SDG_PIO_IN, reader_sm)) {
        rx_byte((uint8_t)pio_sm_get(SDG_PIO_IN, reader_sm));
        return;
    }
    if (deselected)
        cmd_len = 0; /* the rest of a cut-off command never comes */
    if (wr_state == WR_COMMIT)
        write_commit_service();
    read_service();
}

/* ------------------------------------------------------------------- init */

void sdgecko_report_removed(void) {
    gpio_init(PIN_SENSE);
    gpio_set_dir(PIN_SENSE, GPIO_OUT);
    gpio_put(PIN_SENSE, 0);
}

static void init_hw(void) {
    gpio_set_dir(PIN_GC_SEL, GPIO_IN);
    gpio_set_dir(PIN_GC_CLK, GPIO_IN);
    gpio_set_dir(PIN_GC_DI, GPIO_IN);
    gpio_disable_pulls(PIN_GC_SEL);
    gpio_disable_pulls(PIN_GC_CLK);
    gpio_disable_pulls(PIN_GC_DI);
    gpio_disable_pulls(PIN_GC_DO);

    /* EXI interrupt line: never asserted by an SD Gecko */
    gpio_init(PIN_GC_INT);
    gpio_set_dir(PIN_GC_INT, GPIO_OUT);
    gpio_put(PIN_GC_INT, 1);

    /* Card presence (EXT): asserted once we are ready */
    sdgecko_report_removed();

    reader_offset = (uint)pio_add_program(SDG_PIO_IN, &sdg_reader_program);
    reader_sm = (uint)pio_claim_unused_sm(SDG_PIO_IN, true);
    cswatch_offset = (uint)pio_add_program(SDG_PIO_IN, &sdg_cswatch_program);
    cswatch_sm = (uint)pio_claim_unused_sm(SDG_PIO_IN, true);
    writer_offset = (uint)pio_add_program(SDG_PIO_OUT, &sdg_writer_program);
    writer_sm = (uint)pio_claim_unused_sm(SDG_PIO_OUT, true);

    sdg_reader_program_init(SDG_PIO_IN, reader_sm, reader_offset);
    sdg_cswatch_program_init(SDG_PIO_IN, cswatch_sm, cswatch_offset);
    sdg_writer_program_init(SDG_PIO_OUT, writer_sm, writer_offset);
    pc_wrx_r1 = writer_offset + sdg_writer_offset_wrx_r1;
    pc_wrx = writer_offset + sdg_writer_offset_wrx;
    pc_wrx_bit0 = writer_offset + sdg_writer_offset_wrx_bit0;
    pc_stop = writer_offset + sdg_writer_offset_stop;
    pc_byte_start = writer_offset + sdg_writer_offset_byte_start;
    pc_boundary = writer_offset + sdg_writer_offset_boundary;

    gpio_set_slew_rate(PIN_GC_DO, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_GC_DO, GPIO_DRIVE_STRENGTH_12MA);

    tx_dma = (uint)dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(tx_dma);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, pio_get_dreq(SDG_PIO_OUT, writer_sm, true));
    /* Byte lane 3 = bits 31..24, the first bits shifted out */
    dma_channel_configure(tx_dma, &c, ((uint8_t *)&SDG_PIO_OUT->txf[writer_sm]) + 3,
                          NULL, 0, false);

    /* Write payloads: reader RX FIFO, byte lane 0 holds the byte */
    rx_dma = (uint)dma_claim_unused_channel(true);
    c = dma_channel_get_default_config(rx_dma);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, pio_get_dreq(SDG_PIO_IN, reader_sm, false));
    dma_channel_configure(rx_dma, &c, NULL, (const uint8_t *)&SDG_PIO_IN->rxf[reader_sm],
                          0, false);

    /* CS rising edge on this core only */
    irq_set_exclusive_handler(IO_IRQ_BANK0, cs_irq_handler);
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, true);
    irq_set_enabled(IO_IRQ_BANK0, true);

    pio_enable_sm_mask_in_sync(SDG_PIO_IN, (1u << reader_sm) | (1u << cswatch_sm));
    pio_sm_set_enabled(SDG_PIO_OUT, writer_sm, true);
}

static void core1_init(void) {
    idle = true;
    app_cmd = false;
    crc_enabled = false;
    cmd_len = 0;
    id_probed = false;
    reading = holding = false;
    read_gen = 0;
    wr_state = WR_IDLE;
    wr_multi = wr_reject = wr_failed = false;

    init_hw();
    gpio_put(PIN_SENSE, 1);
}

/* Stop at a block boundary: no data block being received, and a received
 * one is on the SD card (Core 0 keeps committing while it waits). */
static inline bool __time_critical_func(core1_can_stop)(void) {
    return wr_state == WR_IDLE || wr_state == WR_TOKEN ||
           (wr_state == WR_COMMIT && sdg_wbuf.state != SDG_WBUF_PENDING);
}

/* Undo what only Core 1 can (its IRQ), report the card as removed and park */
static void core1_shutdown(void) {
    gpio_put(PIN_SENSE, 0);
    gpio_set_irq_enabled(PIN_GC_SEL, GPIO_IRQ_EDGE_RISE, false);
    irq_set_enabled(IO_IRQ_BANK0, false);
    irq_remove_handler(IO_IRQ_BANK0, cs_irq_handler);

    dma_channel_abort(tx_dma);
    dma_channel_abort(rx_dma);
    pio_set_sm_mask_enabled(SDG_PIO_IN, (1u << reader_sm) | (1u << cswatch_sm), false);
    pio_sm_set_enabled(SDG_PIO_OUT, writer_sm, false);
    pio_sm_set_consecutive_pindirs(SDG_PIO_OUT, writer_sm, PIN_GC_DO, 1, false);

    atomic_thread_fence(memory_order_release);
    sdg_core1_stopped = true;
}

void __time_critical_func(sdgecko_core1_main)(void) {
    multicore_lockout_victim_init();
    core1_init();
    while (!(sdg_core1_stop && core1_can_stop()))
        core1_step();
    core1_shutdown();
    while (true)
        tight_loop_contents();
}

void sdgecko_hw_release(void) {
    /* Normally done by core1_shutdown; repeated for a Core 1 that was reset
     * without getting there. */
    gpio_put(PIN_SENSE, 0);
    pio_set_sm_mask_enabled(SDG_PIO_IN, (1u << reader_sm) | (1u << cswatch_sm), false);
    pio_sm_set_enabled(SDG_PIO_OUT, writer_sm, false);
    pio_sm_set_consecutive_pindirs(SDG_PIO_OUT, writer_sm, PIN_GC_DO, 1, false);

    pio_remove_program(SDG_PIO_IN, &sdg_reader_program, reader_offset);
    pio_remove_program(SDG_PIO_IN, &sdg_cswatch_program, cswatch_offset);
    pio_remove_program(SDG_PIO_OUT, &sdg_writer_program, writer_offset);
    pio_sm_unclaim(SDG_PIO_IN, reader_sm);
    pio_sm_unclaim(SDG_PIO_IN, cswatch_sm);
    pio_sm_unclaim(SDG_PIO_OUT, writer_sm);
    dma_channel_abort(tx_dma);
    dma_channel_abort(rx_dma);
    dma_channel_unclaim(tx_dma);
    dma_channel_unclaim(rx_dma);
}
