/*
 * SDGecko Mode, Core 0 side: mode flag, card parameters, read prefetch.
 *
 * Core 0 owns the physical SD card exclusively while this mode runs; no
 * filesystem access may happen in parallel.
 */
#include "sdgecko.h"
#include "sdgecko_internal.h"

#include <string.h>

#include "debug.h"
#include "sd.h"

#include "hardware/gpio.h"
#include "hardware/structs/watchdog.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "pico/multicore.h"
#include "pico/platform.h"
#include "pico/time.h"

#define SDG_MODE_MAGIC_RW   0x5344474Bu /* "SDGK" */
#define SDG_MODE_MAGIC_RO   0x53444752u /* "SDGR" */
#define SDG_MODE_SCRATCH    0           /* scratch 0..3 are unused by the SDK */

/* How long the card reads as removed on a mode switch. The console only
 * re-initialises a device after it has seen it disappear. */
#define SDG_REMOVAL_MS      1000u

sdg_ring_t sdg_ring;
sdg_wbuf_t sdg_wbuf;
sdg_card_t sdg_card;
sdg_trace_ring_t sdg_trace;
sdg_stats_t sdg_stats;
volatile bool sdg_exit_request;

/* ---------------------------------------------------------------- mode flag */

static bool active;

/* Card presence line (high = inserted): report the card as removed */
static void signal_removal(void) {
    gpio_init(PIN_SENSE);
    gpio_put(PIN_SENSE, 0);
    gpio_set_dir(PIN_SENSE, GPIO_OUT);
}

void sdgecko_reboot_into_mode(sdgecko_mode_t mode) {
    uint32_t flag = 0;
    if (mode == SDGECKO_MODE_READ_WRITE)
        flag = SDG_MODE_MAGIC_RW;
    else if (mode == SDGECKO_MODE_READ_ONLY)
        flag = SDG_MODE_MAGIC_RO;

    /* Look removed long enough for the console to notice, so it sees a
     * newly inserted device after the reboot (SD Gecko <-> memory card). */
    signal_removal();
    sleep_ms(SDG_REMOVAL_MS);

    watchdog_hw->scratch[SDG_MODE_SCRATCH] = flag;
    watchdog_reboot(0, 0, 0);
    while (1) {
        tight_loop_contents();
    }
}

bool sdgecko_active(void) {
    return active;
}

bool sdgecko_exit_requested(void) {
    return sdg_exit_request;
}

sdgecko_mode_t sdgecko_mode_requested(void) {
    const uint32_t flag = watchdog_hw->scratch[SDG_MODE_SCRATCH];
    watchdog_hw->scratch[SDG_MODE_SCRATCH] = 0;
    if (flag == SDG_MODE_MAGIC_RW)
        return SDGECKO_MODE_READ_WRITE;
    if (flag == SDG_MODE_MAGIC_RO)
        return SDGECKO_MODE_READ_ONLY;
    return SDGECKO_MODE_OFF;
}

/* --------------------------------------------------------------------- CRC */

static uint8_t crc7_table[256];
static uint16_t crc16_table[256];

void sdg_crc_init(void) {
    for (unsigned i = 0; i < 256; ++i) {
        /* CRC7, polynomial x^7 + x^3 + 1, kept left-aligned in 8 bits */
        uint8_t c = (uint8_t)i;
        for (unsigned b = 0; b < 8; ++b)
            c = (uint8_t)((c & 0x80u) ? ((unsigned)c << 1) ^ (0x09u << 1) : ((unsigned)c << 1));
        crc7_table[i] = c;

        /* CRC16-CCITT (XModem), polynomial 0x1021, seed 0 */
        uint16_t d = (uint16_t)(i << 8);
        for (unsigned b = 0; b < 8; ++b)
            d = (uint16_t)((d & 0x8000u) ? ((unsigned)d << 1) ^ 0x1021u : ((unsigned)d << 1));
        crc16_table[i] = d;
    }
}

/* Returns the CRC7 in bits 7..1 with the end bit set, i.e. the wire byte. */
uint8_t __time_critical_func(sdg_crc7)(const uint8_t *data, uint32_t len) {
    uint8_t c = 0;
    while (len--)
        c = crc7_table[c ^ *data++];
    return (uint8_t)(c | 1u);
}

uint16_t __time_critical_func(sdg_crc16)(const uint8_t *data, uint32_t len) {
    uint16_t c = 0;
    while (len--)
        c = (uint16_t)((c << 8) ^ crc16_table[(uint8_t)(c >> 8) ^ *data++]);
    return c;
}

/* --------------------------------------------------------- card parameters */

static void build_csd(uint32_t sectors, bool writable) {
    /* CSD version 2.0 (SDHC/SDXC). See SD Physical Layer spec 5.3.3. */
    const uint32_t c_size = sectors / 1024u - 1u;
    /* Command classes 0,2,4,5,7,8. Class 10 (switch, CMD6) is deliberately
     * not advertised: libogc2 only tries high speed when it is set. */
    const uint16_t ccc = 0x1B5;
    uint8_t *csd = sdg_card.csd;

    memset(csd, 0, 16);
    csd[0] = 0x40;                                 /* CSD_STRUCTURE = 1 */
    csd[1] = 0x0E;                                 /* TAAC */
    csd[2] = 0x00;                                 /* NSAC */
    csd[3] = 0x32;                                 /* TRAN_SPEED 25 MHz */
    csd[4] = (uint8_t)(ccc >> 4);
    csd[5] = (uint8_t)(((ccc & 0xFu) << 4) | 0x9u); /* READ_BL_LEN = 9 */
    csd[6] = 0x00;
    csd[7] = (uint8_t)((c_size >> 16) & 0x3Fu);
    csd[8] = (uint8_t)(c_size >> 8);
    csd[9] = (uint8_t)c_size;
    csd[10] = 0x7F;                                /* ERASE_BLK_EN, SECTOR_SIZE */
    csd[11] = 0x80;
    csd[12] = 0x0A;                                /* R2W_FACTOR = 2, WRITE_BL_LEN */
    csd[13] = 0x40;
    csd[14] = writable ? 0x00 : 0x10;              /* TMP_WRITE_PROTECT */
    csd[15] = sdg_crc7(csd, 15);
}

static bool setup_card(void) {
    uint32_t sectors = sd_get_sector_count();
    if (sectors < 2048u) {
        DPRINTF("SDGecko: unusable card size (%lu sectors)\n", (unsigned long)sectors);
        return false;
    }
    sdg_card.sectors = sectors & ~1023u;

    if (!sd_get_raw_cid(sdg_card.cid)) {
        /* Fall back to a synthetic CID */
        static const uint8_t synthetic[16] = {
            0x7F, 'F', 'M', 'S', 'D', 'G', 'C', 'K', 0x10,
            0x00, 0x00, 0x00, 0x01, 0x01, 0xA1, 0x00
        };
        memcpy(sdg_card.cid, synthetic, sizeof(synthetic));
    }
    sdg_card.cid[15] = sdg_crc7(sdg_card.cid, 15);

    build_csd(sdg_card.sectors, sdg_card.writable);
    return true;
}

/* ---------------------------------------------------------------- prefetch */

static uint32_t prod_gen;
static uint32_t prod_lba;
static uint32_t prod_remaining;

static void prefetch_task(void) {
    uint32_t gen = sdg_ring.req_gen;
    if (gen != prod_gen) {
        __dmb();
        uint32_t lba = sdg_ring.req_lba;
        uint32_t count = sdg_ring.req_count;
        __dmb();
        if (sdg_ring.req_gen != gen)
            return; /* request changed while reading it, retry next call */
        prod_gen = gen;
        prod_lba = lba;
        prod_remaining = count;
    }

    if (prod_remaining == 0)
        return;
    if ((uint32_t)(sdg_ring.head - sdg_ring.tail) >= SDG_SLOT_COUNT)
        return; /* ring full */

    sdg_slot_t *slot = &sdg_ring.slots[sdg_ring.head % SDG_SLOT_COUNT];
    if (sd_read_sector(prod_lba, &slot->frame[1])) {
        uint16_t crc = sdg_crc16(&slot->frame[1], SDG_BLOCK_SIZE);
        slot->frame[0] = SDG_TOKEN_START;
        slot->frame[1 + SDG_BLOCK_SIZE] = (uint8_t)(crc >> 8);
        slot->frame[2 + SDG_BLOCK_SIZE] = (uint8_t)crc;
        slot->len = SDG_FRAME_SIZE;
    } else {
        DPRINTF("SDGecko: read error at LBA %lu\n", (unsigned long)prod_lba);
        slot->frame[0] = SDG_TOKEN_ERROR;
        slot->len = 1;
        prod_remaining = 1; /* stop after reporting the error */
    }
    slot->lba = prod_lba;
    slot->gen = prod_gen;
    __dmb();
    sdg_ring.head = sdg_ring.head + 1;

    ++prod_lba;
    --prod_remaining;
}

/* ------------------------------------------------------------------ writes */

static void write_task(void) {
    if (sdg_wbuf.state != SDG_WBUF_PENDING)
        return;
    __dmb();
    const uint32_t lba = sdg_wbuf.lba;
    bool ok = lba < sdg_card.sectors && sd_write_sector(lba, sdg_wbuf.data);
    if (!ok)
        DPRINTF("SDGecko: write error at LBA %lu\n", (unsigned long)lba);
    __dmb();
    sdg_wbuf.state = ok ? SDG_WBUF_DONE_OK : SDG_WBUF_DONE_ERROR;
}

/* ------------------------------------------------------------------- debug */

static const char *cmd_name(uint8_t cmd) {
    switch (cmd) {
        case 0: return "GO_IDLE";
        case 8: return "SEND_IF_COND";
        case 9: return "SEND_CSD";
        case 10: return "SEND_CID";
        case 12: return "STOP";
        case 13: return "SEND_STATUS";
        case 16: return "SET_BLOCKLEN";
        case 17: return "READ_SINGLE";
        case 18: return "READ_MULTI";
        case 24: return "WRITE_SINGLE";
        case 25: return "WRITE_MULTI";
        case 55: return "APP_CMD";
        case 58: return "READ_OCR";
        case 59: return "CRC_ON_OFF";
        case SDGECKO_EXIT_CMD: return "EXIT_TO_MC";
        case 0x80 | 13: return "SD_STATUS";
        case 0x80 | 23: return "SET_WR_BLK_ERASE";
        case 0x80 | 41: return "SD_SEND_OP_COND";
        default: return "?";
    }
}

static void trace_task(void) {
    while (sdg_trace.tail != sdg_trace.head) {
        __dmb();
        const sdg_trace_t *t = &sdg_trace.entries[sdg_trace.tail % SDG_TRACE_COUNT];
        DPRINTF("SDG %sCMD%u %-15s arg=%08lx r1=%02x\n",
                (t->cmd & 0x80) ? "A" : "", t->cmd & 0x3F, cmd_name(t->cmd),
                (unsigned long)t->arg, t->r1);
        __dmb();
        sdg_trace.tail = sdg_trace.tail + 1;
    }
    static uint32_t write_errors_reported;
    if (sdg_stats.write_errors != write_errors_reported) {
        write_errors_reported = sdg_stats.write_errors;
        DPRINTF("SDG writes: %lu blocks ok, %lu errors\n",
                (unsigned long)sdg_stats.blocks_written, (unsigned long)write_errors_reported);
    }
    static uint32_t dropped_reported;
    if (sdg_trace.dropped != dropped_reported) {
        dropped_reported = sdg_trace.dropped;
        DPRINTF("SDG trace: %lu entries dropped\n", (unsigned long)dropped_reported);
    }
}

/* ---------------------------------------------------------------- lifecycle */

void sdgecko_init(bool writable) {
    DPRINTF("SDGecko Mode: starting\n");
    signal_removal(); /* until Core 1 is ready to answer */
    active = true;

    memset(&sdg_ring, 0, sizeof(sdg_ring));
    memset(&sdg_wbuf, 0, sizeof(sdg_wbuf));
    memset(&sdg_trace, 0, sizeof(sdg_trace));
    memset((void *)&sdg_stats, 0, sizeof(sdg_stats));
    sdg_exit_request = false;
    prod_gen = 0;
    prod_remaining = 0;

    sdg_crc_init();
    sd_init(false);

    sdg_card.writable = writable;
    if (!setup_card()) {
        DPRINTF("SDGecko Mode: card setup failed, not exposing a card\n");
        return;
    }

    DPRINTF("SDGecko Mode: %lu sectors (%lu MiB), %s\n",
            (unsigned long)sdg_card.sectors, (unsigned long)(sdg_card.sectors / 2048u),
            writable ? "read/write" : "read-only");

    multicore_launch_core1(sdgecko_core1_main);
}

void sdgecko_task(void) {
    write_task();
    prefetch_task();
    trace_task();
}
