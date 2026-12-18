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
    src/font_5x7.c
    src/font_bold7x8.c
    src/ds3231.c
    src/keypad_adc.c
    src/power_mgr.c
    src/settings_store.c
    src/ui_engine.c
    src/mini_games.c
    src/ambient_shows.c
    src/hw_selftest.c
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
    pico_multicore
    hardware_spi
    hardware_i2c
    hardware_adc
    hardware_sync
    hardware_watchdog
)

# Phase 1: USB CDC serial enabled for bring-up diagnostics, UART disabled
pico_enable_stdio_usb(tank_clock 1)
pico_enable_stdio_uart(tank_clock 0)

# Generate .uf2, .bin, .hex, .dis alongside .elf
pico_add_extra_outputs(tank_clock)

# Standalone GPIO 17 blink test for verifying hands-free USB auto-upload
add_executable(blink_test
    src/blink_test.c
)
target_link_libraries(blink_test
    pico_stdlib
)
pico_enable_stdio_usb(blink_test 1)
pico_enable_stdio_uart(blink_test 0)
pico_add_extra_outputs(blink_test)

# Standalone 5-module MAX7219 full font sliding test
add_executable(max_display_test
    src/max_display_test.c
    src/max7219.c
    src/font_5x7.c
    src/power_mgr.c
)
target_include_directories(max_display_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(max_display_test
    pico_stdlib
    hardware_spi
)
pico_enable_stdio_usb(max_display_test 1)
pico_enable_stdio_uart(max_display_test 0)
pico_add_extra_outputs(max_display_test)

# Standalone DS3231 + AT24C32 EEPROM from-scratch test
add_executable(rtc_eeprom_test
    src/rtc_eeprom_test.c
)
target_include_directories(rtc_eeprom_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(rtc_eeprom_test
    pico_stdlib
    hardware_i2c
)
pico_enable_stdio_usb(rtc_eeprom_test 1)
pico_enable_stdio_uart(rtc_eeprom_test 0)
pico_add_extra_outputs(rtc_eeprom_test)

# Standalone Samsung 6-key ADC keypad test (ADC0 GP26 + ADC2 GP28)
add_executable(keypad_adc_test
    src/keypad_adc_test.c
)
target_include_directories(keypad_adc_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(keypad_adc_test
    pico_stdlib
    hardware_adc
    hardware_spi
)
pico_enable_stdio_usb(keypad_adc_test 1)
pico_enable_stdio_uart(keypad_adc_test 0)
pico_add_extra_outputs(keypad_adc_test)

# Standalone active buzzer MOSFET test (GP8)
add_executable(buzzer_test
    src/buzzer_test.c
)
target_include_directories(buzzer_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(buzzer_test
    pico_stdlib
)
pico_enable_stdio_usb(buzzer_test 1)
pico_enable_stdio_uart(buzzer_test 0)
pico_add_extra_outputs(buzzer_test)

# Standalone USB 5V sense (GP22), SQW (GP23), Diag strap (GP20) test
add_executable(power_sense_test
    src/power_sense_test.c
)
target_include_directories(power_sense_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(power_sense_test
    pico_stdlib
)
pico_enable_stdio_usb(power_sense_test 1)
pico_enable_stdio_uart(power_sense_test 0)
pico_add_extra_outputs(power_sense_test)

# Standalone IP5306 KEY MOSFET trigger test (GP7)
add_executable(ip5306_test
    src/ip5306_test.c
)
target_include_directories(ip5306_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(ip5306_test
    pico_stdlib
)
pico_enable_stdio_usb(ip5306_test 1)
pico_enable_stdio_uart(ip5306_test 0)
pico_add_extra_outputs(ip5306_test)

# Factory Hardware Self-Test (reusable for Settings -> Hardware Test in Phase 2)
add_executable(hw_selftest
    src/selftest_main.c
    src/hw_selftest.c
    src/max7219.c
    src/font_5x7.c
    src/ds3231.c
    src/keypad_adc.c
    src/power_mgr.c
)
target_include_directories(hw_selftest PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(hw_selftest
    pico_stdlib
    hardware_spi
    hardware_i2c
    hardware_adc
)
pico_enable_stdio_usb(hw_selftest 1)
pico_enable_stdio_uart(hw_selftest 0)
pico_add_extra_outputs(hw_selftest)

# Silent 7x8 thick-font live clock layout preview
add_executable(clock_preview_test
    src/clock_preview_test.c
    src/font_bold7x8.c
    src/font_5x7.c
    src/max7219.c
    src/ds3231.c
    src/power_mgr.c
)
target_include_directories(clock_preview_test PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)
target_link_libraries(clock_preview_test
    pico_stdlib
    hardware_spi
    hardware_i2c
)
pico_enable_stdio_usb(clock_preview_test 1)
pico_enable_stdio_uart(clock_preview_test 0)
pico_add_extra_outputs(clock_preview_test)
