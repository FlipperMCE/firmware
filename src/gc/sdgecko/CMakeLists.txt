# SDGecko Mode: an SD Gecko in the card slot, on the raw microSD (Core 1, PIO0)
add_library(gc_sdgecko INTERFACE)
target_sources(gc_sdgecko INTERFACE sdgecko.c sdgecko_card.c)

target_include_directories(gc_sdgecko INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gc_sdgecko INTERFACE
    flippermce_common
    sd_fat
    pico_stdlib
    pico_multicore
    hardware_sync
    hardware_pio
    hardware_dma)

configure_file(sdgecko_spi.pio ${CMAKE_CURRENT_BINARY_DIR}/sdgecko_spi.pio)
pico_generate_pio_header(gc_sdgecko ${CMAKE_CURRENT_BINARY_DIR}/sdgecko_spi.pio)
