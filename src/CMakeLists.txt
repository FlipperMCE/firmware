# Headers and build settings of src/, also for the libraries in ext/ (sd_fat)
add_library(flippermce_headers INTERFACE)
target_include_directories(flippermce_headers INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flippermce_headers INTERFACE pico_platform_headers)
target_compile_options(flippermce_headers INTERFACE -fno-jump-tables)
target_compile_definitions(flippermce_headers INTERFACE
    USE_SPI_ARRAY_TRANSFER=3
    FEAT_PS2_CARDSIZE=1
    FEAT_PS2_MMCE=1)
if (FLIPPERMCE)
    target_compile_definitions(flippermce_headers INTERFACE FLIPPER=1)
endif()
if (DEBUG_USB_UART)
    target_compile_definitions(flippermce_headers INTERFACE DEBUG_USB_UART MMCE_DEBUG)
endif()


# Code shared with sd2psXtd (ext/mce_common), built against the headers here
add_library(mce_port INTERFACE)
target_link_libraries(mce_port INTERFACE flippermce_headers)
target_compile_definitions(mce_port INTERFACE WITH_GUI=1)
set(MCE_LV_MEM_SIZE_KB 48 CACHE STRING "LVGL heap in KiB" FORCE)
set(MCE_OLED_DMA ${FLIPPERMCE_OLED_DMA} CACHE BOOL "" FORCE)
add_subdirectory(${PROJECT_SOURCE_DIR}/ext/mce_common ${CMAKE_BINARY_DIR}/mce_common)

# Shared by all units: settings, card configuration, debug output, helpers
add_library(flippermce_common INTERFACE)
target_sources(flippermce_common INTERFACE
    util.c
    debug.c
    settings.c
    bigmem.c
    card_config.c)

target_link_libraries(flippermce_common INTERFACE
        flippermce_headers
        flippermce_gui
        gc_card
        game_db
        mce_wear_leveling
        sd_fat
        inih
        pico_stdlib
        pico_multicore
        hardware_flash)

add_subdirectory(version)
add_subdirectory(game_db)
add_subdirectory(usb)
add_subdirectory(gc)
add_subdirectory(gui)
