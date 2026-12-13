#include "config.h"

#include "SdFat.h"
#include "SPI.h"

#include "hardware/gpio.h"
#include "hardware/timer.h"
#include "pico.h"

extern "C" {
#include "debug.h"
#include "sd.h"
}

#include <stdio.h>

#ifndef NUM_FILES
    #define NUM_FILES 16
#endif

static SdFat sd;
static File files[NUM_FILES + 1];
static bool initialized = false;
static bool mounted = false;

extern "C" void sd_init(bool reinit) {
    if (reinit) {
        mounted = sd.volumeBegin();
        return;
    }
    if (!initialized) {
        SD_PERIPH.setRX(SD_MISO);
        SD_PERIPH.setTX(SD_MOSI);
        SD_PERIPH.setSCK(SD_SCK);
        SD_PERIPH.setCS(SD_CS);
        gpio_set_drive_strength(SD_SCK, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_drive_strength(SD_MOSI, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_drive_strength(SD_CS, GPIO_DRIVE_STRENGTH_12MA);


        int ret = sd.begin(SdSpiConfig(SD_CS, DEDICATED_SPI, SD_BAUD, &SD_PERIPH));

        if (ret != 1) {
            char text[128];
            cid_t cid;
            memset(&cid, 0, sizeof(cid));
            sd.card()->readCID(&cid);
            snprintf(text, sizeof(text),
                "MID: 0x%02X    OEM-ID: %.2s\nPID: %.5s    R: %d.%d\nSN: 0x%08X  Date: %02d/%04d",
                cid.mid,
                cid.oid,
                cid.pnm,
                cid.prv_n, cid.prv_m,
                cid.psn,
                cid.mdt_month, 2000 + ((cid.mdt_year_high << 4) | cid.mdt_year_low));

            if (sd.sdErrorCode()) {
                fatal("failed to mount the card\nSdError: 0x%02X,0x%02X\ncheck the card\n%s", sd.sdErrorCode(), sd.sdErrorData(), text);
            } else if (!sd.fatType()) {
                fatal("failed to mount the card\ncheck the card is formatted correctly");
            } else {
                fatal("failed to mount the card\nUNKNOWN\n%s", text);
            }
        }
        initialized = true;
        mounted = true;
    }
}

extern "C" void sd_unmount() {
    if (initialized) {
        sd_sync_cache();
        sd.end();
        mounted = false;
    }
}

extern "C" bool sd_unmount_checked(void) {
    if (!initialized) {
        return true;
    }

    // Callers must close every file first. Do not invalidate the volume if a
    // handle remains open or a cache/device sync fails.
    for (size_t fd = 0; fd < NUM_FILES; ++fd) {
        if (files[fd].isOpen()) {
            return false;
        }
    }

    if (!sd_sync_cache()) {
        return false;
    }

    sd.end();
    mounted = false;
    return true;
}

extern "C" bool sd_remount(void) {
    mounted = initialized && sd.card() && sd.volumeBegin();
    return mounted;
}

extern "C" bool sd_is_mounted(void) {
    return mounted;
}

extern "C" bool sd_sync_device(void) {
    return initialized && sd.card() && sd.card()->syncDevice();
}

extern "C" uint32_t sd_sector_count(void) {
    return initialized && sd.card() ? sd.card()->sectorCount() : 0;
}

void sdCsInit(SdCsPin_t pin) {
    gpio_init(pin);
    gpio_set_dir(pin, 1);
}

void sdCsWrite(SdCsPin_t pin, bool level) {
    gpio_put(pin, level);
}

extern "C" int sd_open(const char *path, int oflag) {
    size_t fd;
    if (!initialized) {
        sd_init(false);
    }

    if (!sd_exists(path) && (oflag & O_CREAT) == 0) {
        return -1;
    }

    for (fd = 0; fd < NUM_FILES; ++fd)
        if (!files[fd].isOpen())
            break;

    /* no fd available */
    if (fd >= NUM_FILES)
        return -1;

    files[fd].open(path, oflag);

    /* error during opening file */
    if (!files[fd].isOpen())
        return -1;

    return fd;
}

#define CHECK_FD(fd) if (fd >= NUM_FILES || !files[fd].isOpen()) return -1;
#define CHECK_FD_VOID(fd) if (fd >= NUM_FILES || !files[fd].isOpen()) return;

extern "C" int sd_close(int fd) {
    CHECK_FD(fd);

    return files[fd].close() != true;
}

extern "C" void sd_flush(int fd) {
    CHECK_FD_VOID(fd);

    files[fd].flush();
}

extern "C" int sd_read(int fd, void *buf, size_t count) {
    CHECK_FD(fd);

    return files[fd].read(buf, count);
}

extern "C" int sd_write(int fd, void *buf, size_t count) {
    CHECK_FD(fd);

    return files[fd].write(buf, count);
}

extern "C" int sd_seek(int fd, int32_t offset, int whence) {
    CHECK_FD(fd);

    if (whence == 0) {
        return files[fd].seekSet(offset) != true;
    } else if (whence == 1) {
        return files[fd].seekCur(offset) != true;
    } else if (whence == 2) {
        return files[fd].seekEnd(offset) != true;
    }

    return 1;
}

extern "C" uint32_t sd_tell(int fd) {
    CHECK_FD(fd);

    return (uint32_t)files[fd].curPosition();
}

extern "C" int sd_mkdir(const char *path) {
    if (sd_exists(path)) {
        /* return 0 if the directory already exists */
        return 0;
    } else {
        /* return 1 on error */
        return sd.mkdir(path) != true;
    }
}

extern "C" int sd_exists(const char *path) {
    return sd.exists(path);
}

extern "C" int sd_filesize(int fd) {
    CHECK_FD(fd);
    return files[fd].fileSize();
}

extern "C" uint64_t sd_filesize64(int fd) {
    if (fd < 0 || fd >= NUM_FILES || !files[fd].isOpen())
        return 0;
    return files[fd].fileSize();
}

extern "C" int sd_rmdir(const char* path) {
    /* return 1 on error */
    return sd.rmdir(path) != true;
}

extern "C" int sd_remove(const char* path) {
    /* return 1 on error */
    return sd.remove(path) != true;
}

extern "C" int sd_iterate_dir(int dir, int it) {
    if (it == -1) {
        for (it = 0; it < NUM_FILES && files[it].isOpen(); ++it) {}
    }
    if (it < 0 || it >= NUM_FILES)
        return -1;
    if (!files[it].openNext(&files[dir], O_RDONLY)) {
        it = -1;
    }
    return it;
}

extern "C" size_t sd_get_name(int fd, char* name, size_t size) {
    return files[fd].getName(name, size);
}

extern "C" bool sd_is_dir(int fd) {
    return files[fd].isDirectory();
}


extern "C" bool sd_read_sector(uint32_t sector, uint8_t* dst) {
    while (sd.card()->isBusy()) {
        // Wait until the card is ready
        tight_loop_contents();
    }
    return sd.card()->readSector(sector, dst);
}


extern "C" bool sd_write_sector(uint32_t sector, const uint8_t* src) {
    while (sd.card()->isBusy()) {
        // Wait until the card is ready
        tight_loop_contents();
    }
    return sd.card()->writeSector(sector, src);
}

extern "C" bool sd_sync_cache(void) {
    // This function must only be called from Core 0
    if (get_core_num() != 0) {
        return false;
    }

    if (!initialized) {
        return true;  // Nothing to sync
    }
    if (!sd.card()) {
        return false;
    }

    // Sync all open files first
    bool synced = true;
    for (size_t fd = 0; fd < NUM_FILES; ++fd) {
        if (files[fd].isOpen() && !files[fd].sync())
            synced = false;
    }

    // Force card sync to ensure all writes are committed
    return sd.card()->syncDevice() && synced;
}

static bool sd_wait_ready_timeout(uint32_t timeout_ms) {
    if (!initialized || !sd.card()) {
        return false;
    }

    const uint64_t start = time_us_64();
    const uint64_t timeout_us = (uint64_t)timeout_ms * 1000;
    while (sd.card()->isBusy()) {
        if (time_us_64() - start >= timeout_us) {
            return false;
        }
        tight_loop_contents();
    }
    return true;
}

extern "C" bool sd_read_sector_timeout(uint32_t sector, uint8_t* dst, uint32_t timeout_ms) {
    return dst && sd_wait_ready_timeout(timeout_ms) && sd.card()->readSector(sector, dst);
}

extern "C" bool sd_write_sector_timeout(uint32_t sector, const uint8_t* src, uint32_t timeout_ms) {
    return src && sd_wait_ready_timeout(timeout_ms) && sd.card()->writeSector(sector, src);
}


extern "C" sd_cid_t sd_get_CID(void) {
    cid_t cid;
    sd_cid_t out_cid;

    if (sd.card()->readCID(&cid)) {
        out_cid.psn = cid.psn;
        out_cid.mid = cid.mid;
        memcpy(out_cid.oid, cid.oid, 2);
        memcpy(out_cid.pnm, cid.pnm, 5);
        out_cid.prv = (cid.prv_n << 4) | cid.prv_m;
        out_cid.mdt_month = cid.mdt_month;
        out_cid.mdt_year_high = cid.mdt_year_high;
        out_cid.mdt_year_low = cid.mdt_year_low;
        out_cid.always1 = cid.always1;
    } else {
        memset(&out_cid, 0, sizeof(sd_cid_t));
    }
    return out_cid;
}

extern "C" bool sd_get_raw_cid(uint8_t out[16]) {
    static_assert(sizeof(cid_t) == 16, "cid_t must be the raw CID register");
    cid_t cid;
    if (!sd.card()->readCID(&cid)) {
        return false;
    }
    memcpy(out, &cid, sizeof(cid));
    return true;
}
