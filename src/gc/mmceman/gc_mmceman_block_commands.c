#include "gc_mmceman_block_commands.h"

#include "pico/critical_section.h"
#include "sd.h"

#include <stddef.h>

#define SD_BLOCK_SIZE 512
#define SD_BLOCK_TIMEOUT_MS 750

typedef struct {
    uint8_t buffer[SD_BLOCK_SIZE];
    uint32_t block_num;
    enum { SD_OP_IDLE, SD_OP_REQUESTED, SD_OP_IN_PROGRESS, SD_OP_READY, SD_OP_FAILED } state;
} sd_read_op_t;

static sd_read_op_t sd_read_ops[2];
static sd_read_op_t *sd_read_front = &sd_read_ops[0];
static sd_read_op_t *sd_read_back = &sd_read_ops[1];
static uint16_t read_sectors_remaining;

static uint8_t sd_write_buffer[SD_BLOCK_SIZE];
static struct {
    uint32_t block_num;
    uint16_t remaining;
    bool requested;
    volatile int result;
} sd_write_op;

static critical_section_t sd_ops_crit;

volatile bool gc_mmceman_block_exclusive;

/* Core 0 only */
static gc_mmceman_block_status_t block_status;

static void __time_critical_func(schedule_read)(sd_read_op_t *op, uint32_t block_num) {
    op->block_num = block_num;
    op->state = SD_OP_REQUESTED;
}

static void __time_critical_func(cancel_read)(void) {
    read_sectors_remaining = 0;
    sd_read_front->state = SD_OP_IDLE;
    sd_read_back->state = SD_OP_IDLE;
}

bool __time_critical_func(gc_mmceman_block_request_read_sector)(uint32_t sector, uint16_t count) {
    if (count == 0 || count - 1u > UINT32_MAX - sector)
        return false;

    critical_section_enter_blocking(&sd_ops_crit);
    /* A new request replaces any the host gave up on (reset, missed INT,
     * timeout): the protocol has no error reply, a refusal only withholds
     * the INT and the host waits for it. */
    cancel_read();
    sd_write_op.remaining = 0;
    read_sectors_remaining = count;
    schedule_read(sd_read_front, sector);
    if (count > 1)
        schedule_read(sd_read_back, sector + 1);
    critical_section_exit(&sd_ops_crit);
    return true;
}

/* A terminal result with no buffer means the transfer was aborted. */
bool __time_critical_func(gc_mmceman_block_read_result)(uint8_t **buffer) {
    critical_section_enter_blocking(&sd_ops_crit);
    bool done = sd_read_front->state == SD_OP_READY || sd_read_front->state == SD_OP_FAILED
        || read_sectors_remaining == 0;
    *buffer = sd_read_front->state == SD_OP_READY ? sd_read_front->buffer : NULL;
    if (sd_read_front->state == SD_OP_FAILED)
        cancel_read();
    critical_section_exit(&sd_ops_crit);
    return done;
}

/* Keep the current block active until the entire payload is clocked out. */
bool __time_critical_func(gc_mmceman_block_next_read)(void) {
    critical_section_enter_blocking(&sd_ops_crit);
    sd_read_front->state = SD_OP_IDLE;
    bool more = --read_sectors_remaining != 0;
    if (more) {
        sd_read_op_t *consumed = sd_read_front;
        sd_read_front = sd_read_back;
        sd_read_back = consumed;
        if (read_sectors_remaining > 1)
            schedule_read(sd_read_back, sd_read_front->block_num + 1);
    }
    critical_section_exit(&sd_ops_crit);
    return more;
}

bool __time_critical_func(gc_mmceman_block_request_write_sector)(uint32_t sector, uint16_t count) {
    if (count == 0 || count - 1u > UINT32_MAX - sector)
        return false;

    critical_section_enter_blocking(&sd_ops_crit);
    bool accepted = gc_mmceman_block_is_exclusive();
    if (accepted) {
        /* Replaces a request the host gave up on, as a new read does. */
        cancel_read();
        sd_write_op.block_num = sector;
        sd_write_op.remaining = count;
        sd_write_op.result = 0;
    }
    critical_section_exit(&sd_ops_crit);
    return accepted;
}

uint8_t *__time_critical_func(gc_mmceman_block_write_buffer)(void) {
    return sd_write_op.remaining ? sd_write_buffer : NULL;
}

bool __time_critical_func(gc_mmceman_block_write_data)(void) {
    critical_section_enter_blocking(&sd_ops_crit);
    bool accepted = gc_mmceman_block_is_exclusive() && sd_write_op.remaining != 0;
    if (accepted)
        sd_write_op.requested = true;
    critical_section_exit(&sd_ops_crit);
    if (!accepted)
        return false;

    /* Core 1 cannot receive another command until Core 0 finishes this I/O. */
    while (sd_write_op.result == 0)
        tight_loop_contents();

    critical_section_enter_blocking(&sd_ops_crit);
    bool written = sd_write_op.result > 0;
    sd_write_op.result = 0;
    critical_section_exit(&sd_ops_crit);
    return written;
}

void __time_critical_func(gc_mmceman_block_cancel)(void) {
    critical_section_enter_blocking(&sd_ops_crit);
    cancel_read();
    /* Only Core 1 calls this between commands, with no write in flight. */
    sd_write_op.remaining = 0;
    critical_section_exit(&sd_ops_crit);
}

static bool gc_mmceman_block_read_task(void) {
    bool served = false;
    for (int i = 0; i < 2; i++) {
        sd_read_op_t *op = &sd_read_ops[i];
        critical_section_enter_blocking(&sd_ops_crit);
        if (op->state != SD_OP_REQUESTED) {
            critical_section_exit(&sd_ops_crit);
            continue;
        }
        uint32_t block_num = op->block_num;
        op->state = SD_OP_IN_PROGRESS;
        critical_section_exit(&sd_ops_crit);

        bool read = sd_read_sector_timeout(block_num, op->buffer, SD_BLOCK_TIMEOUT_MS);
        served = true;

        if (read)
            block_status.blocks_read++;
        else
            block_status.errors++;

        critical_section_enter_blocking(&sd_ops_crit);
        /* Cancellation or a replacement request invalidates this result. */
        if (op->state == SD_OP_IN_PROGRESS)
            op->state = read ? SD_OP_READY : SD_OP_FAILED;
        critical_section_exit(&sd_ops_crit);
    }
    return served;
}

static bool gc_mmceman_block_write_task(void) {
    critical_section_enter_blocking(&sd_ops_crit);
    bool requested = sd_write_op.requested;
    uint32_t block_num = sd_write_op.block_num;
    critical_section_exit(&sd_ops_crit);
    if (!requested)
        return false;

    bool written = sd_write_sector_timeout(block_num, sd_write_buffer, SD_BLOCK_TIMEOUT_MS);
    if (written)
        block_status.blocks_written++;
    else
        block_status.errors++;
    critical_section_enter_blocking(&sd_ops_crit);
    if (written) {
        sd_write_op.block_num++;
        sd_write_op.remaining--;
    } else {
        sd_write_op.remaining = 0;
    }
    sd_write_op.requested = false;
    sd_write_op.result = written ? 1 : -1;
    critical_section_exit(&sd_ops_crit);
    return true;
}

bool gc_mmceman_block_task(void) {
    const bool read = gc_mmceman_block_read_task();
    return gc_mmceman_block_write_task() || read;
}

void gc_mmceman_block_get_status(gc_mmceman_block_status_t *status) {
    *status = block_status;
}

void gc_mmceman_block_reset_status(void) {
    block_status = (gc_mmceman_block_status_t){ 0 };
}

void gc_mmceman_block_init(void) {
    critical_section_init(&sd_ops_crit);
}

bool __time_critical_func(gc_mmceman_block_idle)(void) {
    critical_section_enter_blocking(&sd_ops_crit);
    bool idle = read_sectors_remaining == 0 && sd_write_op.remaining == 0;
    critical_section_exit(&sd_ops_crit);
    return idle;
}
