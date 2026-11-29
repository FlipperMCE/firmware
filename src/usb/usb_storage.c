#include "usb_storage.h"

#include "sd.h"
#include "tusb.h"

#include <string.h>

#define MSC_SECTOR_SIZE 512u
#define MSC_SD_TIMEOUT_MS 750u

static uint32_t sector_count;
static bool owner_ready;
static bool eject_pending;
static bool ejected;

bool usb_storage_begin(uint32_t sectors) {
    usb_storage_end();
    if (sectors == 0) return false;

    sector_count = sectors;
    owner_ready = true;
    return true;
}

bool usb_storage_ejected(void) {
    return ejected;
}

void usb_storage_end(void) {
    owner_ready = false;
    sector_count = 0;
    eject_pending = false;
    ejected = false;
}

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor[8], uint8_t product[16], uint8_t rev[4]) {
    (void)lun;
    memcpy(vendor, "FLIPPER ", 8);
    memcpy(product, "SD card         ", 16);
    memcpy(rev, "1.0 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
    if (lun == 0 && owner_ready && !eject_pending && !ejected)
        return true;
    tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3a, 0);
    return false;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *count, uint16_t *size) {
    *count = lun == 0 && owner_ready && !ejected ? sector_count : 0;
    *size = MSC_SECTOR_SIZE;
}

static int32_t transfer(uint8_t lun, uint32_t lba, uint32_t offset,
                        void *buffer, uint32_t size, bool write) {
    if (!tud_msc_test_unit_ready_cb(lun)) return -1;

    /* Reject malformed offsets and overflow before forming the byte position. */
    if (offset >= MSC_SECTOR_SIZE || lba >= sector_count) {
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x21, 0);
        return -1;
    }
    uint64_t pos = (uint64_t)lba * MSC_SECTOR_SIZE + offset;
    uint64_t capacity = (uint64_t)sector_count * MSC_SECTOR_SIZE;
    if (pos > capacity || size > capacity - pos) {
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x21, 0);
        return -1;
    }

    uint8_t sector[MSC_SECTOR_SIZE];
    uint8_t *bytes = (uint8_t *)buffer;
    uint32_t remaining = size;
    while (remaining != 0) {
        uint32_t block = (uint32_t)(pos / MSC_SECTOR_SIZE);
        uint32_t off = (uint32_t)(pos % MSC_SECTOR_SIZE);
        uint32_t n = MSC_SECTOR_SIZE - off;
        if (n > remaining) n = remaining;

        if (!write || off != 0 || n != MSC_SECTOR_SIZE) {
            if (!sd_read_sector_timeout(block, sector, MSC_SD_TIMEOUT_MS)) {
                tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, write ? 0x0c : 0x11, 0);
                return -1;
            }
        }
        if (write) {
            memcpy(sector + off, bytes, n);
            if (!sd_write_sector_timeout(block, sector, MSC_SD_TIMEOUT_MS)) {
                tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0c, 0);
                return -1;
            }
        } else {
            memcpy(bytes, sector + off, n);
        }
        remaining -= n;
        bytes += n;
        pos += n;
    }
    return (int32_t)size;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                          void *buffer, uint32_t size) {
    return transfer(lun, lba, offset, buffer, size, false);
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                           uint8_t *buffer, uint32_t size) {
    return transfer(lun, lba, offset, buffer, size, true);
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power, bool start, bool load_eject) {
    if (lun != 0 || !owner_ready || ejected) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3a, 0);
        return false;
    }
    /* Only START STOP UNIT with START=0, LOEJ=1 is an eject request. */
    if (power != 0 || start || !load_eject) return true;

    eject_pending = false;
    if (!sd_sync_device()) {
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0c, 0);
        return false;
    }
    eject_pending = true;
    return true;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const command[16], void *buffer, uint16_t size) {
    (void)buffer;
    (void)size;
    if (!tud_msc_test_unit_ready_cb(lun)) {
        return -1;
    }
    if (command[0] == 0x35) { /* SYNCHRONIZE CACHE (10) */
        if (sd_sync_device()) return 0;
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0c, 0);
    } else {
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0);
    }
    return -1;
}

/* TinyUSB 0.15 calls this after the command's CSW status reached the host. */
void tud_msc_scsi_complete_cb(uint8_t lun, uint8_t const command[16]) {
    if (lun == 0 && owner_ready && eject_pending &&
        command[0] == 0x1b && (command[4] & 0xf3) == 0x02) {
        ejected = true;
        eject_pending = false;
    }
}

void tud_mount_cb(void) {
    /* Re-enumeration after a lost status packet permits the host to retry. */
    eject_pending = false;
}
