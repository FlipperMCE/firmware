#include <sd.h>
#include <settings.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "pico/critical_section.h"
#include "pico.h"
#include "hardware/timer.h"
#include "gc_mc_data_interface.h"
#include "bigmem.h"

#include "psram.h"
#include "gc_dirty.h"

#include "gc_mc_internal.h"
#include "gc_cardman.h"

#include "debug.h"

#if LOG_LEVEL_MC_DATA == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_MC_DATA, level, fmt, ##x)
#endif

#define READ_CACHE      3

#define MAX_READ_AHEAD  1

#define MAX_TIME_SLICE  ( 5 * 1000 )

static volatile bool dma_in_progress = false;

static volatile gc_mcdi_page_t      readpages[READ_CACHE];
static volatile bool                 write_occured;
static volatile bool                 busy_cycle;
static critical_section_t            crit;


static void gc_mc_data_interface_invalidate_read(void);


static void __time_critical_func(gc_mc_data_interface_rx_done)() {
    dma_in_progress = false;
    gc_dirty_unlock();
}

void __time_critical_func(gc_mc_data_interface_start_dma)(volatile gc_mcdi_page_t* page_p) {
    gc_dirty_lockout_renew();
    /* the spinlock will be unlocked by the DMA irq once all data is tx'd */
    gc_dirty_lock();
    psram_wait_for_dma();
    dma_in_progress = true;
    page_p->page_state = PAGE_DATA_AVAILABLE;
    psram_read_dma(page_p->page * GC_PAGE_SIZE, page_p->data, GC_PAGE_SIZE, gc_mc_data_interface_rx_done);
    log(LOG_INFO, "%s start dma %zu\n", __func__, page_p->page);
    busy_cycle = true;
}



void __time_critical_func(gc_mc_data_interface_setup_read_page)(uint32_t page, bool wait) {

    if (page < gc_cardman_get_card_size() / GC_PAGE_SIZE) {

        volatile gc_mcdi_page_t* page_p = &readpages[get_core_num()];

        log(LOG_TRACE, "%s Waiting page %u - State: %u\n", __func__, page, page_p->page_state);

        critical_section_enter_blocking(&crit);
        page_p->page = page;
        page_p->page_state = PAGE_READ_REQ;
        critical_section_exit(&crit);

        gc_mc_data_interface_start_dma(page_p);

        if (wait)
            psram_wait_for_dma();

    } else {
        gc_mc_data_interface_invalidate_read();
        log(LOG_WARN, "%s Addr out of bounds: %u\n", __func__, page);
    }
}

volatile gc_mcdi_page_t* __time_critical_func(gc_mc_data_interface_get_page)(void) {

    return &readpages[get_core_num()];
}

bool __time_critical_func(gc_mc_data_interface_write_mc)(uint32_t addr, void *buf, uint16_t length) {
    size_t size = gc_cardman_get_card_size();
    if (length == 0 || addr >= size || length > size - addr)
        return false;

    log(LOG_TRACE, "%s addr 0x%x (0x%x)\n", __func__, addr, (addr/GC_PAGE_SIZE));
    gc_mc_data_interface_invalidate_read();

    gc_dirty_lockout_renew();
    gc_dirty_lock();
    psram_write_dma(addr, buf, length, NULL);
    psram_wait_for_dma();
    for (uint32_t segment = addr / GC_PAGE_SIZE; segment <= (addr + length - 1) / GC_PAGE_SIZE; ++segment) {
        gc_dirty_mark(segment);
        gc_cardman_mark_segment_available(segment);
    }
    gc_dirty_unlock();
    write_occured = true;
    return true;
}

bool gc_mc_data_interface_flush(void) {
    uint64_t deadline = time_us_64() + 1000000;
    while (!gc_dirty_empty()) {
        if (time_us_64() >= deadline)
            return false;
        gc_mc_data_interface_task();
    }
    return true;
}

bool __time_critical_func(gc_mc_data_interface_erase)(uint32_t addr) {
    size_t size = gc_cardman_get_card_size();
    if (addr % GC_MC_SECTOR_SIZE || addr >= size || GC_MC_SECTOR_SIZE > size - addr)
        return false;

    log(LOG_TRACE, "%s addr 0x%x\n", __func__, addr);
    gc_mc_data_interface_invalidate_read();

    uint8_t erasebuf[GC_PAGE_SIZE];
    memset(erasebuf, 0xFF, sizeof(erasebuf));
    gc_dirty_lockout_renew();
    gc_dirty_lock();
    uint32_t first_segment = addr / GC_PAGE_SIZE;
    for (uint32_t segment = first_segment; segment < first_segment + GC_MC_SECTOR_SIZE / GC_PAGE_SIZE; ++segment) {
        psram_write_dma(segment * GC_PAGE_SIZE, erasebuf, sizeof(erasebuf), NULL);
        psram_wait_for_dma();
        gc_cardman_mark_segment_available(segment);
        gc_dirty_mark(segment);
    }
    gc_dirty_unlock();
    write_occured = true;
    return true;
}

void __time_critical_func(gc_mc_data_interface_wait_for_byte)(uint32_t offset) {
    if (offset <= GC_PAGE_SIZE)
        while (dma_in_progress && (psram_read_dma_remaining() >= (GC_PAGE_SIZE - offset))) {};
}

static void __time_critical_func (gc_mc_data_interface_invalidate_read)(void) {

    critical_section_enter_blocking(&crit);
    readpages[get_core_num()].page = 0;
    readpages[get_core_num()].page_state = PAGE_EMPTY;
    critical_section_exit(&crit);

}

// Core 0
void gc_mc_data_interface_card_changed(void) {
    for(int i = 0; i < READ_CACHE; i++) {
        readpages[i].page_state = PAGE_EMPTY;
        readpages[i].page = 0;
        readpages[i].data = &cache[i * GC_PAGE_SIZE];
    }


    write_occured = false;

    log(LOG_INFO, "%s Done\n", __func__);
}

void gc_mc_data_interface_init(void) {
    critical_section_init(&crit);

    gc_dirty_init();

    gc_mc_data_interface_card_changed();
}

bool gc_mc_data_interface_write_occured(void) {
    return write_occured;
}

void __time_critical_func(gc_mc_data_interface_task)(void) {
    write_occured = false;

    gc_dirty_task();
    busy_cycle = dma_in_progress;
}
