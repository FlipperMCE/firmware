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


add_subdirectory(ext)
add_subdirectory(database)
add_subdirectory(src)

# The firmware: the device modes and the main loop (src/main.c)
add_executable(${TARGET_NAME}
    src/main.c
    src/device_mode.c
    src/gc.c
    src/gecko_mode.c
    src/usb_mass.c
    src/serial_input.c)

target_link_libraries(${TARGET_NAME} PRIVATE
    flippermce_common
    flippermce_version
    flippermce_gui
    flippermce_usb
    gc_card
    gc_sdgecko
    gc_usbgecko
    game_db
    psram
    sd_fat
    pico_stdlib
    pico_multicore)
if (FLIPPERMCE_USBGECKO_FTDI)
    target_link_libraries(${TARGET_NAME} PRIVATE inih)
endif()

target_compile_definitions(${TARGET_NAME} PRIVATE PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64)
set_target_properties(${TARGET_NAME} PROPERTIES PICO_TARGET_LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/memmap_custom.ld)
pico_add_extra_outputs(${TARGET_NAME})
set_property(TARGET ${TARGET_NAME} APPEND_STRING PROPERTY LINK_FLAGS "-Wl,--print-memory-usage")

if (DEBUG_USB_UART)
    set(DEBUG_STARTUP_DELAY 0 CACHE STRING "Startup Delay for Debug Output")
    if (NOT "${DEBUG_STARTUP_DELAY}" MATCHES "^[0-9]+$")
        message(FATAL_ERROR "Misconfigured Debug Startup Delay: ${DEBUG_STARTUP_DELAY}")
    endif()
    target_compile_definitions(${TARGET_NAME} PRIVATE PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=${DEBUG_STARTUP_DELAY}*1000)
endif()
