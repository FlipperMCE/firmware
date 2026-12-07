/*
 * USB Gecko Mode: the GameCube side of a USB Gecko.
 *
 * The ugk_exi state machine (usbgecko_exi.pio) clocks every 16-bit transfer
 * on its own, with an answer Core 1 prepared beforehand: whether a byte waits
 * for the GameCube (and which), and whether there is room for one from it.
 * After each transfer Core 1 applies what the transfer did (a byte taken or
 * sent) and queues the answer for the next one. Two single-producer rings
 * carry the bytes between Core 1 and Core 0, which moves them to and from USB.
 */
#include "usbgecko.h"
#include <stdatomic.h>

#include <string.h>

#include "bigmem.h"
#include "debug.h"

#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pico/multicore.h"
#include "pico/platform.h"
#include "pico/time.h"

#include "usbgecko_exi.pio.h"

#define UGK_PIO pio0

/* Answer word, see usbgecko_exi.pio */
#define ANSWER_VALID      (1u << 28) /* bit 11: receive gets a byte */
#define ANSWER_RECV_READY (1u << 27) /* bit 10 for D */
#define ANSWER_ROOM       (1u << 26) /* bit 10 for the other commands */
#define ANSWER_BYTE_SHIFT 16u        /* bits 7..0 */
#define ANSWER_MARKER     1u         /* bits 1..0 = 01; the fill has 11 */
/* RX words: a complete transfer that got its answer, and C / D (they end
 * after bit 10 and push only the marker and their command) */
#define RX_REAL           (1u << 16)
#define RX_C_DONE         (ANSWER_MARKER << 4 | CMD_SEND_READY)
#define RX_D_DONE         (ANSWER_MARKER << 4 | CMD_RECV_READY)
/* With no byte shown: bits 6..4 of libogc2's "alive" answer 0x0470 */
#define IDLE_BYTE 0x70u

#define CMD_ALIVE 0x9u
#define CMD_RECV 0xAu
#define CMD_SEND 0xBu
#define CMD_SEND_READY 0xCu
#define CMD_RECV_READY 0xDu

/* A chip select that rose mid-transfer: reset the state machine after this */
#define STUCK_US 2u

#define RING_SIZE 4096u /* power of two */

typedef struct {
    volatile uint32_t head; /* producer */
    volatile uint32_t tail; /* consumer */
} ring_t;

static ring_t to_gc;   /* Core 0 -> Core 1 */
static ring_t from_gc; /* Core 1 -> Core 0 */
/* The bytes live in the memory the memory card leaves unused in this mode */
#define to_gc_data   bigmem.usbgecko.to_gc
#define from_gc_data bigmem.usbgecko.from_gc
_Static_assert(sizeof(to_gc_data) == RING_SIZE && sizeof(from_gc_data) == RING_SIZE, "ring size");
static volatile uint32_t bytes_to_gc, bytes_from_gc;
static volatile bool exit_request;
static bool running;

static uint sm, offset;

/* ------------------------------------------------------------------ Core 1 */

/*
 * All commands but D share bit 11 and bits 9..0 of the answer, and libogc2
 * wants exactly 0x0470 for "alive". A waiting byte is therefore shown only
 * after a receive, a recv-ready check or a passed alive check (usb_flush()
 * follows one); after anything else the answer is idle. An alive check that
 * got a byte fails once, and the retry gets the idle answer. D always sees
 * whether a byte waits.
 */
static uint32_t __time_critical_func(next_answer)(bool show_byte) {
    uint32_t answer = ANSWER_MARKER;
    if (to_gc.head != to_gc.tail)
        answer |= ANSWER_RECV_READY;
    if (show_byte && to_gc.head != to_gc.tail) {
        atomic_thread_fence(memory_order_acquire);
        answer |= ANSWER_VALID | (uint32_t)to_gc_data[to_gc.tail % RING_SIZE] << ANSWER_BYTE_SHIFT;
    } else {
        answer |= IDLE_BYTE << ANSWER_BYTE_SHIFT;
    }
    if (from_gc.head - from_gc.tail < RING_SIZE)
        answer |= ANSWER_ROOM;
    return answer;
}

/* One complete transfer: what it did with the answer it got */
static void __time_critical_func(transfer_done)(uint32_t rx, uint32_t answer) {
    const uint16_t word = (uint16_t)rx;
    if (word == USBGECKO_EXIT_CMD)
        exit_request = true;
    if ((rx >> 16) != (RX_REAL >> 16))
        return; /* it got the fill: nothing happened */

    switch (word >> 12) {
        case CMD_RECV:
            if (answer & ANSWER_VALID) {
                atomic_thread_fence(memory_order_release);
                to_gc.tail = to_gc.tail + 1;
                bytes_to_gc = bytes_to_gc + 1;
            }
            break;
        case CMD_SEND:
            if (answer & ANSWER_ROOM) {
                from_gc_data[from_gc.head % RING_SIZE] = (uint8_t)(word >> 4);
                atomic_thread_fence(memory_order_release);
                from_gc.head = from_gc.head + 1;
                bytes_from_gc = bytes_from_gc + 1;
            }
            break;
    }
}

static void __time_critical_func(sm_restart)(void) {
    pio_sm_set_enabled(UGK_PIO, sm, false);
    pio_sm_clear_fifos(UGK_PIO, sm);
    pio_sm_restart(UGK_PIO, sm);
    pio_sm_exec(UGK_PIO, sm, pio_encode_mov(pio_isr, pio_null));
    pio_sm_exec(UGK_PIO, sm, pio_encode_set(pio_x, 3));
    pio_sm_exec(UGK_PIO, sm, pio_encode_set(pio_y, 0x1C));
    pio_sm_exec(UGK_PIO, sm, pio_encode_set(pio_pindirs, 0));
    pio_sm_exec(UGK_PIO, sm, pio_encode_jmp(offset)); /* waits for the select */
}

void __time_critical_func(usbgecko_core1_main)(void) {
    multicore_lockout_victim_init();

    uint32_t answer = next_answer(false);
    pio_sm_put(UGK_PIO, sm, answer);
    pio_sm_set_enabled(UGK_PIO, sm, true);
    gpio_put(PIN_SENSE, 1);

    uint32_t stuck_since = 0;
    bool stuck = false;
    while (true) {
        if (!pio_sm_is_rx_fifo_empty(UGK_PIO, sm)) {
            const uint32_t rx = pio_sm_get(UGK_PIO, sm);
            stuck = false;
            if (rx == RX_C_DONE || rx == RX_D_DONE) {
                /* A ready check: nothing moved; after D show the waiting byte */
                answer = next_answer(rx == RX_D_DONE);
                pio_sm_put(UGK_PIO, sm, answer);
                continue;
            }
            transfer_done(rx, answer);
            if ((rx >> 16) == (RX_REAL >> 16)) {
                const uint32_t cmd = (rx >> 12) & 0xFu;
                answer = next_answer(cmd == CMD_RECV || (cmd == CMD_ALIVE && !(answer & ANSWER_VALID)));
                pio_sm_put(UGK_PIO, sm, answer);
            }
            continue;
        }

        /* Deselected in the middle of a transfer (fewer than 16 bits, not C
         * or D): reset the state machine once the chip select stays up */
        const uint pc = pio_sm_get_pc(UGK_PIO, sm) - offset;
        const bool mid = pc > ugk_exi_offset_idle && pc < ugk_exi_offset_tail;
        if (!gpio_get(PIN_GC_SEL) || !mid) {
            stuck = false;
        } else if (!stuck) {
            stuck = true;
            stuck_since = time_us_32();
        } else if (time_us_32() - stuck_since > STUCK_US) {
            sm_restart();
            answer = next_answer(false);
            pio_sm_put(UGK_PIO, sm, answer);
            pio_sm_set_enabled(UGK_PIO, sm, true);
            stuck = false;
        }
    }
}

/* ------------------------------------------------------------------ Core 0 */

void usbgecko_report_removed(void) {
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

    /* EXI interrupt line: never asserted by a USB Gecko */
    gpio_init(PIN_GC_INT);
    gpio_set_dir(PIN_GC_INT, GPIO_OUT);
    gpio_put(PIN_GC_INT, 1);

    usbgecko_report_removed(); /* Core 1 reports it once it answers */

    offset = (uint)pio_add_program(UGK_PIO, &ugk_exi_program);
    sm = (uint)pio_claim_unused_sm(UGK_PIO, true);
    ugk_exi_program_init(UGK_PIO, sm, offset);
    gpio_set_slew_rate(PIN_GC_DO, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_GC_DO, GPIO_DRIVE_STRENGTH_12MA);
}

void usbgecko_start(void) {
    if (running)
        return;
    memset(&to_gc, 0, sizeof(to_gc));
    memset(&from_gc, 0, sizeof(from_gc));
    bytes_to_gc = bytes_from_gc = 0;
    exit_request = false;

    init_hw();
    running = true;
    multicore_launch_core1(usbgecko_core1_main);
    DPRINTF("USB Gecko Mode: started\n");
}

void usbgecko_stop(void) {
    if (!running)
        return;
    multicore_reset_core1();
    gpio_put(PIN_SENSE, 0);
    pio_sm_set_enabled(UGK_PIO, sm, false);
    pio_sm_set_consecutive_pindirs(UGK_PIO, sm, PIN_GC_DO, 1, false);
    pio_remove_program(UGK_PIO, &ugk_exi_program, offset);
    pio_sm_unclaim(UGK_PIO, sm);
    running = false;
    DPRINTF("USB Gecko Mode: stopped (%lu bytes from the GameCube, %lu to it)\n",
            (unsigned long)bytes_from_gc, (unsigned long)bytes_to_gc);
}

bool usbgecko_exit_requested(void) {
    return exit_request;
}

size_t usbgecko_read(uint8_t *data, size_t max) {
    size_t n = 0;
    while (n < max && from_gc.tail != from_gc.head) {
        atomic_thread_fence(memory_order_acquire);
        data[n++] = from_gc_data[from_gc.tail % RING_SIZE];
        atomic_thread_fence(memory_order_release);
        from_gc.tail = from_gc.tail + 1;
    }
    return n;
}

size_t usbgecko_write(const uint8_t *data, size_t len) {
    size_t n = 0;
    while (n < len && to_gc.head - to_gc.tail < RING_SIZE) {
        to_gc_data[to_gc.head % RING_SIZE] = data[n++];
        atomic_thread_fence(memory_order_release);
        to_gc.head = to_gc.head + 1;
    }
    return n;
}

size_t usbgecko_write_room(void) {
    return RING_SIZE - (to_gc.head - to_gc.tail);
}

void usbgecko_get_status(usbgecko_status_t *status) {
    status->bytes_from_gc = bytes_from_gc;
    status->bytes_to_gc = bytes_to_gc;
}
