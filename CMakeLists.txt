cmake_minimum_required(VERSION 3.19)
# Pico SDK

set(PICO_SDK_PATH ${CMAKE_CURRENT_SOURCE_DIR}/ext/pico-sdk)
include(pico_sdk_import.cmake)

project(FLIPPERMCE LANGUAGES C CXX ASM)

pico_sdk_init()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

add_compile_options(-Wall -Wextra -Wconversion)

option(FLIPPERMCE_OLED_DMA   "Use DMA transfers for OLED frames" ON)
option(DEBUG_USB_UART "Activate UART over USB for debugging" OFF)
option(FLIPPERMCE_USBGECKO_FTDI "USB Gecko Mode as an FTDI device, with USB IDs from the microSD" OFF)
if (FLIPPERMCE_USBGECKO_FTDI)
    add_compile_definitions(USBGECKO_FTDI=1)
endif()

# variants
include(misc/variants.cmake)

# set proper target name
set(TARGET_NAME)
if (DEBUG_USB_UART)
    string(TOLOWER "${VARIANT}-debug" TARGET_NAME PARENT_SCOPE)
else()
    string(TOLOWER "${VARIANT}" TARGET_NAME PARENT_SCOPE)
endif()

message(STATUS "Building ${TARGET_NAME}")


# Add all subdirectories for sub-targets
add_subdirectory(src/version)

add_subdirectory(src/gc)

add_subdirectory(src/psram)
add_subdirectory(ext/)
add_subdirectory(database)
add_subdirectory(src/gui)

# FlipperMCE Main Lib
add_executable(${TARGET_NAME}
    src/main.c
    src/serial_input.c
    src/gc.c
    src/gecko_mode.c
    src/device_mode.c

    src/game_db/game_db.c
    src/wear_leveling/wear_leveling.c
    src/wear_leveling/wear_leveling_rp2040_flash.c

    ext/fnv/hash_64a.c
)

target_link_libraries(${TARGET_NAME}
PRIVATE
    pico_stdlib
    pico_multicore
    hardware_pio
    hardware_i2c
    hardware_flash
    gamedb
    flippermce_version
    flippermce_common
    flippermce_gui
    gc_card
    sd_fat
    psram
)


target_compile_definitions(
    ${TARGET_NAME} PUBLIC
    PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64
)

target_include_directories(${TARGET_NAME} PUBLIC
    ext/fnv
)

if(NOT FLIPPERMCE)
    add_dependencies(${TARGET_NAME} gamedb)
endif()
set_target_properties(${TARGET_NAME} PROPERTIES PICO_TARGET_LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/memmap_custom.ld)

# Common Lib

add_library(flippermce_common STATIC
                ${CMAKE_CURRENT_SOURCE_DIR}/src/util.c
                ${CMAKE_CURRENT_SOURCE_DIR}/src/debug.c
                ${CMAKE_CURRENT_SOURCE_DIR}/src/settings.c
                ${CMAKE_CURRENT_SOURCE_DIR}/src/bigmem.c
                ${CMAKE_CURRENT_SOURCE_DIR}/src/card_config.c)

target_include_directories(flippermce_common
                PUBLIC
                    ${CMAKE_CURRENT_SOURCE_DIR}/src
                PRIVATE )

# Common code and card workers use the display and input interfaces.
target_link_libraries(flippermce_common PUBLIC flippermce_gui)

target_link_libraries(flippermce_common
                    PRIVATE
                        sd_fat
                        pico_platform_headers
                        hardware_flash
                        hardware_gpio
                        hardware_watchdog
                        pico_multicore
                        inih)

target_compile_options(flippermce_common
                        PUBLIC
                            -Wall -Wextra
                            -fno-jump-tables)

target_compile_definitions(flippermce_common PUBLIC
                            USE_SPI_ARRAY_TRANSFER=3
                            -DFEAT_PS2_CARDSIZE=1
                            -DFEAT_PS2_MMCE=1)

# USB: serial port, picotool reset interface and USB storage
target_include_directories(flippermce_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/usb)
target_sources(${TARGET_NAME} PRIVATE
    src/usb/usb_session.c
    src/usb/usb_descriptors.c
    src/usb/usb_reset.c
    src/usb/usb_mass.c
    src/usb/usb_gecko.c
    src/usb/usb_storage.c)
if (FLIPPERMCE_USBGECKO_FTDI)
    target_sources(${TARGET_NAME} PRIVATE src/usb/usb_ftdi.c)
    target_link_libraries(${TARGET_NAME} PRIVATE inih)
endif()
target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/usb)
target_link_libraries(${TARGET_NAME} PRIVATE tinyusb_device tinyusb_board pico_unique_id
                      pico_usb_reset_interface_headers)
# See __wrap_dcd_edpt_clear_stall in src/usb/usb_dcd_clear_stall.c.
target_sources(${TARGET_NAME} PRIVATE src/usb/usb_dcd_clear_stall.c)
target_link_options(${TARGET_NAME} PRIVATE -Wl,--wrap=dcd_edpt_clear_stall)

if (FLIPPERMCE)
    target_compile_definitions(flippermce_common PUBLIC "FLIPPER=1")
endif()

set_target_properties(flippermce_common PROPERTIES PICO_TARGET_LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/memmap_custom.ld)

pico_add_extra_outputs(${TARGET_NAME})
set_property(TARGET ${TARGET_NAME} APPEND_STRING PROPERTY LINK_FLAGS "-Wl,--print-memory-usage")



if(DEBUG_USB_UART)
    set(DEBUG_STARTUP_DELAY 0 CACHE STRING "Startup Delay for Debug Output")
    if (NOT "${DEBUG_STARTUP_DELAY}" MATCHES "^[0-9]+$")
        message(FATAL_ERROR "Misconfigured Debug Startup Delay: ${DEBUG_STARTUP_DELAY}")
    endif()
    target_compile_definitions(flippermce_common PUBLIC -DDEBUG_USB_UART -DMMCE_DEBUG)
    target_compile_definitions(${TARGET_NAME} PRIVATE PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=${DEBUG_STARTUP_DELAY}*1000)
endif()
