cmake_minimum_required(VERSION 3.13)

# Custom 4 MB Pro Micro RP2040 board definition
list(APPEND PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_LIST_DIR}/boards")
set(PICO_BOARD promicro_rp2040_4mb)

include(pico_sdk_import.cmake)

project(tank_clock C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_executable(tank_clock
    src/main.c
    src/max7219.c
    src/ds3231.c
    src/keypad_adc.c
    src/power_mgr.c
    src/bringup_diag.c
)

target_include_directories(tank_clock PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)

target_compile_options(tank_clock PRIVATE
    -Wall
    -Wextra
    -Werror=implicit-function-declaration
)

target_link_libraries(tank_clock
    pico_stdlib
    hardware_spi
    hardware_i2c
    hardware_adc
    hardware_watchdog
)

# Phase 1: USB CDC serial enabled for bring-up diagnostics, UART disabled
pico_enable_stdio_usb(tank_clock 1)
pico_enable_stdio_uart(tank_clock 0)

# Generate .uf2, .bin, .hex, .dis alongside .elf
pico_add_extra_outputs(tank_clock)
