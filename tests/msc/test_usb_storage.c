#include "usb_storage.h"
#include "sd.h"
#include "tusb.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define BLOCKS 4u
#define BLOCK_SIZE 512u

static uint8_t disk[BLOCKS][BLOCK_SIZE];
static unsigned reads, writes, syncs;
static bool read_ok = true, write_ok = true, sync_ok = true;
static uint8_t last_key, last_asc;
static uint32_t last_timeout;

bool sd_read_sector_timeout(uint32_t sector, uint8_t *dst, uint32_t timeout_ms) {
    ++reads; last_timeout = timeout_ms;
    if (!read_ok || sector >= BLOCKS) return false;
    memcpy(dst, disk[sector], BLOCK_SIZE);
    return true;
}

bool sd_write_sector_timeout(uint32_t sector, const uint8_t *src, uint32_t timeout_ms) {
    ++writes; last_timeout = timeout_ms;
    if (!write_ok || sector >= BLOCKS) return false;
    memcpy(disk[sector], src, BLOCK_SIZE);
    return true;
}

bool sd_sync_device(void) { ++syncs; return sync_ok; }

void tud_msc_set_sense(uint8_t lun, uint8_t key, uint8_t asc, uint8_t ascq) {
    (void)lun; (void)ascq; last_key = key; last_asc = asc;
}

bool tud_msc_test_unit_ready_cb(uint8_t lun);
void tud_msc_capacity_cb(uint8_t lun, uint32_t *count, uint16_t *size);
int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buf, uint32_t size);
int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buf, uint32_t size);
bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power, bool start, bool load_eject);
int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t cmd[16], void *buf, uint16_t size);
void tud_msc_scsi_complete_cb(uint8_t lun, const uint8_t cmd[16]);
void tud_mount_cb(void);

static void test_owner_and_capacity(void) {
    uint32_t count = 99; uint16_t size = 0;
    assert(!tud_msc_test_unit_ready_cb(0));
    assert(reads == 0 && writes == 0 && syncs == 0);
    assert(tud_msc_read10_cb(0, 0, 0, disk[0], 1) == -1);
    assert(reads == 0);
    tud_msc_capacity_cb(0, &count, &size);
    assert(count == 0 && size == 512);
    assert(!usb_storage_begin(0));
    assert(usb_storage_begin(BLOCKS));
    assert(tud_msc_test_unit_ready_cb(0));
    assert(!tud_msc_test_unit_ready_cb(1));
    tud_msc_capacity_cb(0, &count, &size);
    assert(count == BLOCKS && size == BLOCK_SIZE);
}

static void test_partial_transfers_and_bounds(void) {
    uint8_t input[520], output[520];
    for (unsigned i = 0; i < sizeof input; ++i) input[i] = (uint8_t)(i ^ 0xa5);
    assert(tud_msc_write10_cb(0, 0, 500, input, sizeof input) == (int32_t)sizeof input);
    assert(last_timeout == 750 && reads == 2 && writes == 2);
    assert(tud_msc_read10_cb(0, 0, 500, output, sizeof output) == (int32_t)sizeof output);
    assert(memcmp(input, output, sizeof input) == 0);
    assert(tud_msc_read10_cb(0, BLOCKS, 0, output, 1) == -1);
    assert(last_key == SCSI_SENSE_ILLEGAL_REQUEST && last_asc == 0x21);
    assert(tud_msc_read10_cb(0, BLOCKS - 1, 512, output, 1) == -1);
    assert(tud_msc_read10_cb(0, BLOCKS - 1, 511, output, 1) == 1);
    assert(tud_msc_read10_cb(0, BLOCKS - 1, 511, output, 2) == -1);
}

static void test_errors_and_sync(void) {
    uint8_t byte = 0;
    unsigned before = reads;
    read_ok = false;
    assert(tud_msc_read10_cb(0, 0, 0, &byte, 1) == -1);
    assert(reads == before + 1 && last_key == SCSI_SENSE_MEDIUM_ERROR && last_asc == 0x11);
    read_ok = true;
    sync_ok = false;
    assert(!tud_msc_start_stop_cb(0, 0, false, true));
    assert(!usb_storage_ejected() && last_key == SCSI_SENSE_MEDIUM_ERROR);
    sync_ok = true;
    uint8_t sync_cmd[16] = {0x35};
    assert(tud_msc_scsi_cb(0, sync_cmd, NULL, 0) == 0);
}

static void test_eject_ack_semantics(void) {
    uint8_t eject[16] = {0x1b}; eject[4] = 0x02;
    uint8_t not_eject[16] = {0x1b}; not_eject[4] = 0x03;
    assert(tud_msc_start_stop_cb(0, 0, false, true));
    assert(!usb_storage_ejected() && !tud_msc_test_unit_ready_cb(0));
    tud_msc_scsi_complete_cb(0, not_eject);
    assert(!usb_storage_ejected());
    tud_mount_cb();
    assert(!usb_storage_ejected() && tud_msc_test_unit_ready_cb(0));
    tud_msc_scsi_complete_cb(0, eject);
    assert(!usb_storage_ejected());
    assert(tud_msc_start_stop_cb(0, 0, false, true));
    tud_msc_scsi_complete_cb(0, eject);
    assert(usb_storage_ejected());
    assert(!tud_msc_test_unit_ready_cb(0));
    unsigned before = reads;
    assert(tud_msc_read10_cb(0, 0, 0, disk[0], 1) == -1 && reads == before);
    usb_storage_end();
    assert(!usb_storage_ejected() && !tud_msc_test_unit_ready_cb(0));
    assert(tud_msc_start_stop_cb(0, 0, false, true) == false);
}

int main(void) {
    test_owner_and_capacity();
    test_partial_transfers_and_bounds();
    test_errors_and_sync();
    test_eject_ack_semantics();
    puts("MSC host tests passed");
    return 0;
}
