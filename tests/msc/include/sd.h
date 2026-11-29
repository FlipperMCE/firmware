#pragma once
#include <stdbool.h>
#include <stdint.h>

bool sd_read_sector_timeout(uint32_t sector, uint8_t *dst, uint32_t timeout_ms);
bool sd_write_sector_timeout(uint32_t sector, const uint8_t *src, uint32_t timeout_ms);
bool sd_sync_device(void);
bool sd_sync_cache(void);
bool sd_unmount_checked(void);
bool sd_remount(void);
uint32_t sd_sector_count(void);
