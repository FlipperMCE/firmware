# GameCube memory card emulation (Core 1, PIO0), MMCE and the card manager
add_library(gc_card INTERFACE)
target_sources(gc_card INTERFACE
    card_emu/gc_memory_card.c
    card_emu/gc_mc_bus.c
    card_emu/gc_mc_mmce.c
    card_emu/gc_mc_data_interface.c
    card_emu/gc_unlock.c
    mmceman/gc_mmceman.c
    mmceman/gc_mmceman_block_commands.c
    gc_cardman.c
    gc_dirty.c)

target_include_directories(gc_card INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gc_card INTERFACE
    flippermce_common
    flippermce_gui
    game_db
    psram
    sd_fat
    pico_stdlib
    pico_multicore
    hardware_sync
    hardware_pio
    hardware_dma)

configure_file(card_emu/gc_mc_spi.pio ${CMAKE_CURRENT_BINARY_DIR}/gc_mc_spi.pio)
pico_generate_pio_header(gc_card ${CMAKE_CURRENT_BINARY_DIR}/gc_mc_spi.pio)

add_subdirectory(sdgecko)
add_subdirectory(usbgecko)
