# Code Bundle 1 - Build, Headers, Core 0 & Hardware Drivers

## `CMakeLists.txt`

```cmake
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

# USB CDC serial enabled for hands-free auto-upload and diagnostics
pico_enable_stdio_usb(tank_clock 1)
pico_enable_stdio_uart(tank_clock 0)

# Generate .uf2, .bin, .hex, .dis alongside .elf
pico_add_extra_outputs(tank_clock)
```

## `boards/promicro_rp2040_4mb.h`

```c
/*
 * Board header for Pro Micro-style RP2040 clone (4 MB Winbond 25Q32JVIQ)
 * Desktop Tank Clock v2 perfboard
 */

#ifndef _BOARDS_PROMICRO_RP2040_4MB_H
#define _BOARDS_PROMICRO_RP2040_4MB_H

pico_board_cmake_set(PICO_PLATFORM, rp2040)
pico_board_cmake_set(PICO_FLASH_SIZE_BYTES, 4194304)

#define PROMICRO_RP2040_4MB

// --- Flash (Winbond 25Q32JVIQ 4 MB / 32 Mbit) ---
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1

#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (4 * 1024 * 1024)
#endif

// --- I2C0 (DS3231 / AT24C32) ---
#ifndef PICO_DEFAULT_I2C
#define PICO_DEFAULT_I2C 0
#endif
#ifndef PICO_DEFAULT_I2C_SDA_PIN
#define PICO_DEFAULT_I2C_SDA_PIN 16
#endif
#ifndef PICO_DEFAULT_I2C_SCL_PIN
#define PICO_DEFAULT_I2C_SCL_PIN 13
#endif

// --- SPI0 (MAX7219 5-module chain) ---
#ifndef PICO_DEFAULT_SPI
#define PICO_DEFAULT_SPI 0
#endif
#ifndef PICO_DEFAULT_SPI_SCK_PIN
#define PICO_DEFAULT_SPI_SCK_PIN 2
#endif
#ifndef PICO_DEFAULT_SPI_TX_PIN
#define PICO_DEFAULT_SPI_TX_PIN 3
#endif
#ifndef PICO_DEFAULT_SPI_CSN_PIN
#define PICO_DEFAULT_SPI_CSN_PIN 5
#endif

#ifndef PICO_RP2040_B0_SUPPORTED
#define PICO_RP2040_B0_SUPPORTED 1
#endif

#endif // _BOARDS_PROMICRO_RP2040_4MB_H
```

## `include/config.h`

```c
#ifndef TANK_CLOCK_CONFIG_H
#define TANK_CLOCK_CONFIG_H

#include <stdint.h>
#include <stdbool.h>

// ============================================================================
// Firmware Mode & Section 5 Configurable Defaults
// ============================================================================
#define FW_BUILD_BRINGUP        0   // 1 = Phase 1 bring-up/diag mode, 0 = Phase 2 clock mode
#define CFG_DEFAULT_24H_FORMAT  0   // 0 = 12-hour AM/PM, 1 = 24-hour
#define CFG_USB_STDIO_ENABLED   1   // 1 = stdio_usb enabled
#define CFG_SQW_INTERNAL_PULLUP 1   // 1 = enable RP2040 pull-up on GP23 as fallback

// ============================================================================
// Pinout Map (Perfboard v2 — 12 Active GPIOs)
// ============================================================================
// SPI0 -> MAX7219 5x 8x8 chain (40x8)
#define PIN_MAX7219_SCK         2
#define PIN_MAX7219_MOSI        3
#define PIN_MAX7219_CS          5
#define MAX7219_SPI_PORT        spi0
#define MAX7219_SPI_BAUD_HZ     (10000 * 1000)  // 10 MHz SPI clock (MAX7219 datasheet max)
#define MAX7219_NUM_MODULES     5
#define MAX7219_BRINGUP_INTENS  0x01            // Low brightness (0x00..0x0F) safe for USB-C
#define MAX7219_ROTATION        0               // 0=0, 1=90, 2=180, 3=270 deg CW
#define MAX7219_MIRROR_X        1               // 1 = horizontal mirror (confirmed on v2 HW)
#define MAX7219_FLIP_Y          1               // 1 = vertical flip (confirmed on v2 HW)
#define MAX7219_REVERSE_CHAIN   0               // 0 = module 0 leftmost .. module 4 rightmost

// I2C0 -> DS3231 (0x68) & AT24C32 (0x57)
#define PIN_I2C0_SDA            16
#define PIN_I2C0_SCL            13
#define RTC_I2C_PORT            i2c0
#define RTC_I2C_BAUD_HZ         (100 * 1000)    // 100 kHz standard mode
#define RTC_I2C_TIMEOUT_US      10000           // 10 ms bounded per-transfer timeout
#define DS3231_I2C_ADDR         0x68
#define AT24C32_I2C_ADDR        0x57

// Digital Control & Sense
#define PIN_IP5306_KEY          7               // Active-HIGH -> Q1 pulls IP5306 KEY LOW
#define PIN_BUZZER              8               // Active-HIGH -> Q2 low-side active buzzer
#define PIN_DIAG_STRAP          20              // Internal pull-up; LOW = ENG/Diag mode
#define PIN_USB_SENSE           22              // Inverted: 0 = USB_PRESENT, 1 = USB_ABSENT
#define PIN_RTC_SQW_INT         23              // Active-LOW open-drain DS3231 SQW/INT

// Keypad ADC (Samsung 6-key resistor ladder)
#define PIN_KEY1_ADC            26              // ADC0: MENU / DOWN / UP
#define PIN_KEY2_ADC            28              // ADC2: POWER / AUTO / ENTER (v2)
#define KEY1_ADC_CH             0
#define KEY2_ADC_CH             2

// ============================================================================
// Keypad ADC Thresholds (12-bit 0..4095, 3.3 V reference)
// ============================================================================
#define ADC_THRESH_BTN1_MAX     265     // < 266     -> MENU (KEY1) / POWER (KEY2)
#define ADC_THRESH_BTN2_MAX     869     // 266-869   -> DOWN (KEY1) / AUTO  (KEY2)
#define ADC_THRESH_BTN3_MAX     2000    // 870-2000  -> UP   (KEY1) / ENTER (KEY2)
#define ADC_THRESH_IDLE_MIN     3000    // >= 3000   -> IDLE (2001-2999 = deadband)
#define ADC_AVG_SAMPLES         8       // Multi-sample average per channel

// ============================================================================
// Power / Buzzer Safety Timings
// ============================================================================
#define BUZZER_CHIRP_MS         50
#define IP5306_KEY_PULSE_MS     100     // Manual single-shot wake pulse for bring-up test

#endif // TANK_CLOCK_CONFIG_H
```

## `include/app_config.h`

```c
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

// ============================================================================
// Central Behavioral & Timing Constants (Single Source of Truth)
// ============================================================================

// --- System & Safety ---
#define APP_WATCHDOG_TIMEOUT_MS     4000u
#define APP_IP5306_KEEPALIVE_MS     20000u
#define APP_EMI_REFRESH_MS          10000u

// --- Power / Battery Mode ---
#define APP_BAT_FIXED_BRIGHTNESS    0x01u   // Locked brightness on battery (0x00..0x0F)
#define APP_BAT_SLEEP_DELAY_MS      4000u   // Auto display-off after USB removal
#define APP_BAT_KEY_WAKE_MS         5000u   // Display peek duration on key press in battery mode

// --- Auto Brightness (USB Mode) ---
#define APP_NIGHT_START_HOUR        23u     // 23:00 -> dim
#define APP_NIGHT_END_HOUR          6u      // 06:30 -> day
#define APP_NIGHT_END_MIN           30u
#define APP_AUTO_BRT_NIGHT          0x01u
#define APP_AUTO_BRT_DAY            0x06u

// --- Alarms & Chimes ---
#define APP_ALARM_AUTO_STOP_MIN     3u
#define APP_ALARM_AUTO_STOP_MS      (APP_ALARM_AUTO_STOP_MIN * 60000u)
#define APP_ALARM_SNOOZE_MIN        5u
#define APP_ALARM_STOP_HOLD_MS      3000u   // Hold POWER for 3 s to stop ringing alarm
#define APP_ALARM_STAGE1_END_MS     20000u  // Gentle blip
#define APP_ALARM_STAGE2_END_MS     45000u  // Moderate double-beep
#define APP_ALARM_STAGE3_END_MS     90000u  // Firm triple-beep -> urgent continuous
#define APP_CHIME_START_HOUR        7u      // Daytime hourly chime window
#define APP_CHIME_END_HOUR          22u
#define APP_KEY_CHIRP_MS            15u
#define APP_CHIME_CHIRP_MS          40u

// --- UI & Animations ---
#define APP_MENU_AUTO_HOME_MS       20000u
#define APP_SAVED_HUD_MS            1500u
#define APP_ALARM_OFF_HUD_MS        2200u
#define APP_SNOOZE_ANIM_MS          2600u
#define APP_BRT_HUD_MS              900u
#define APP_BRT_SAVE_DELAY_MS       800u
#define APP_SCROLL_LEAD_MS          600u    // Exact multiple of 20 ms UI tick (zero judder)
#define APP_SCROLL_PX_MS            60u     // 3 x 20 ms ticks per pixel (smooth, even cadence)
#define APP_SCROLL_TAIL_MS          800u
#define APP_KEY_REPEAT_DELAY_MS     450u
#define APP_KEY_REPEAT_RATE_MS      110u
#define APP_AUTO_REPEAT_RATE_MS     150u

#endif // APP_CONFIG_H
```

## `include/strings.h`

```c
#ifndef APP_STRINGS_H
#define APP_STRINGS_H

// ============================================================================
// Central UI String Table (Single Source of Truth)
// ============================================================================

// Top-level menu
#define STR_MENU_ALARMS      "ALARMS"
#define STR_MENU_TIMER       "TIMER"
#define STR_MENU_STOPWATCH   "STOPWATCH"
#define STR_MENU_GAMES       "GAMES"
#define STR_MENU_SHOWS       "SHOWS"
#define STR_MENU_INFO        "INFO"
#define STR_MENU_SETTINGS    "SETTINGS"

// Alarms submenu
#define STR_SUB_ALARM1       "ALARM 1"
#define STR_SUB_ALARM2       "ALARM 2"
#define STR_SUB_CHIME        "HOURLY CHIME"

// Games submenu
#define STR_GAME_SNAKE       "SNAKE"
#define STR_GAME_JUMP        "JUMP"
#define STR_GAME_PONG        "PONG"

// Shows submenu
#define STR_SHOW_RAIN        "RAIN"
#define STR_SHOW_WAVE        "WAVE"
#define STR_SHOW_LIFE        "GAME OF LIFE"
#define STR_SHOW_STARS       "STARS"
#define STR_SHOW_SAKURA      "SAKURA"
#define STR_SHOW_KAMEH       "KAMEHAMEHA"
#define STR_SHOW_NEKO        "NEKO"
#define STR_SHOW_SWASTIK     "SWASTIK"
#define STR_SHOW_OM          "OM"
#define STR_SHOW_JAGANNATH   "JAGANNATH"
#define STR_SHOW_TRISHUL     "TRISHUL"
#define STR_SHOW_DIYA        "DIYA"

// Settings submenu
#define STR_SET_TIME         "SET TIME"
#define STR_SET_DATE         "SET DATE"
#define STR_SET_FORMAT       "FORMAT"
#define STR_SET_BRIGHTNESS   "BRIGHTNESS"
#define STR_SET_SOUND        "SOUND"
#define STR_SET_HWTEST       "HARDWARE TEST"

// Status / Feedback banners
#define STR_SAVED            "SAVED"
#define STR_TIMER_DONE       "DONE!!"
#define STR_ALARM_ON         "ALARM ON"
#define STR_ALARM_OFF        "ALARM OFF"
#define STR_MODE_DAILY       "DAILY"
#define STR_MODE_WEEKDAYS    "WEEKDAYS"
#define STR_MODE_WEEKENDS    "WEEKENDS"
#define STR_MODE_ONCE        "ONCE"
#define STR_CHIME_ON         "CHIME ON"
#define STR_CHIME_OFF        "CHIME OFF"
#define STR_SOUND_ON         "SOUND ON"
#define STR_SOUND_OFF        "SOUND OFF"
#define STR_FMT_12H          "12 HOUR"
#define STR_FMT_24H          "24 HOUR"
#define STR_AUTO_BRIGHT      "AUTO BRIGHT"
#define STR_USB_POWER        "USB IN"
#define STR_BATTERY          "ON BATTERY"

#endif // APP_STRINGS_H
```

## `include/shared_state.h`

```c
#ifndef SHARED_STATE_H
#define SHARED_STATE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t fmt_24h;        // 0 = 12H AM/PM (default), 1 = 24H
    uint8_t brightness;     // 0 = AUTO (night dim), 1..15 = fixed
    uint8_t al1_en;         // 0 or 1
    uint8_t al1_hour;       // 0..23
    uint8_t al1_min;        // 0..59
    uint8_t al1_mode;       // 0=DAILY, 1=WEEKDAYS, 2=WEEKENDS, 3=ONCE
    uint8_t al2_en;         // 0 or 1
    uint8_t al2_hour;       // 0..23
    uint8_t al2_min;        // 0..59
    uint8_t al2_mode;       // 0=DAILY, 1=WEEKDAYS, 2=WEEKENDS, 3=ONCE
    uint8_t sound_en;       // 1 = key clicks enabled
    uint8_t chime_en;       // 1 = daytime hourly chime enabled
    uint16_t snake_hi;      // Snake high score
} clock_settings_t;

typedef enum {
    CORE_CMD_NONE = 0,
    CORE_CMD_SET_TIME,
    CORE_CMD_SET_DATE,
    CORE_CMD_SAVE_SETTINGS,
    CORE_CMD_STOP_ALARM,
    CORE_CMD_SNOOZE_ALARM,
    CORE_CMD_KEY_CHIRP
} core_cmd_type_t;

typedef struct {
    // Core 0 -> Core 1
    uint8_t sec;
    uint8_t min;
    uint8_t hour;           // 0..23
    uint8_t day;            // 1..7
    uint8_t date;           // 1..31
    uint8_t month;          // 1..12
    uint8_t year;           // 0..99
    float   temp_c;
    bool    rtc_ok;
    bool    rtc_osf;
    bool    usb_present;
    uint8_t alarm_ringing;  // 0 = none, 1 = AL1, 2 = AL2
    bool    boot_eng_mode;  // GP20 LOW at boot
    clock_settings_t settings;

    // Core 1 -> Core 0
    volatile uint32_t core1_heartbeat;
    volatile bool     core1_pause_wd; // True during blocking HW self-test
    core_cmd_type_t   cmd;
    uint8_t           cmd_p1;
    uint8_t           cmd_p2;
    uint8_t           cmd_p3;
    clock_settings_t  cmd_settings;
} shared_state_t;

#endif // SHARED_STATE_H
```

## `src/main.c`

```c
#include "config.h"
#include "app_config.h"
#include "ds3231.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "power_mgr.h"
#include "settings_store.h"
#include "shared_state.h"
#include "ui_engine.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include <stdio.h>

#define WATCHDOG_TIMEOUT_MS   APP_WATCHDOG_TIMEOUT_MS
#define IP5306_KEEPALIVE_MS   APP_IP5306_KEEPALIVE_MS
#define ALARM_MAX_DUR_MS      APP_ALARM_AUTO_STOP_MS
#define SNOOZE_MIN            APP_ALARM_SNOOZE_MIN

static shared_state_t g_shared;
static spin_lock_t   *g_lock;

static void core1_entry(void) {
    ui_engine_run(&g_shared, g_lock);
}

static bool alarm_day_matches(uint8_t mode, uint8_t dow) {
    // DS3231 DOW: 1=Sun, 2=Mon .. 6=Fri, 7=Sat
    if (mode == 1) return (dow >= 2 && dow <= 6); // WEEKDAYS
    if (mode == 2) return (dow == 1 || dow == 7); // WEEKENDS
    return true;                                  // DAILY or ONCE
}

static void add_minutes(uint8_t h, uint8_t m, uint8_t add, uint8_t *oh, uint8_t *om) {
    uint16_t tot = (uint16_t)h * 60u + (uint16_t)m + add;
    tot %= (24u * 60u);
    *oh = (uint8_t)(tot / 60u);
    *om = (uint8_t)(tot % 60u);
}

int main(void) {
    // 1. Safe output states first (GP7/GP8 LOW)
    power_mgr_init();
    stdio_init_all();

    rtc_i2c_init();

    // 2. Boot POST & initial state
    g_shared.usb_present   = power_mgr_usb_present();
    g_shared.boot_eng_mode = power_mgr_diag_strap_active();
    (void)settings_load_eeprom(&g_shared.settings);

    ds3231_state_t rtc = {0};
    if (!ds3231_read_state(&rtc)) {
        rtc_i2c_recover();
        (void)ds3231_read_state(&rtc);
    }
    g_shared.sec    = rtc.sec;
    g_shared.min    = rtc.min;
    g_shared.hour   = rtc.hour;
    g_shared.day    = rtc.day;
    g_shared.date   = rtc.date;
    g_shared.month  = rtc.month;
    g_shared.year   = rtc.year;
    g_shared.temp_c = rtc.temp_c;
    g_shared.rtc_osf = rtc.osf;
    g_shared.rtc_ok  = (rtc.month >= 1 && rtc.month <= 12);

    printf("[POST] WD=%u | RTC=%u OSF=%u | USB=%u | ENG=%u\n",
           watchdog_caused_reboot() ? 1u : 0u,
           g_shared.rtc_ok ? 1u : 0u,
           g_shared.rtc_osf ? 1u : 0u,
           g_shared.usb_present ? 1u : 0u,
           g_shared.boot_eng_mode ? 1u : 0u);

    // 3. Launch Core 1 (UI + SPI0 + ADC keypad)
    int lock_num = spin_lock_claim_unused(true);
    g_lock = spin_lock_init((uint)lock_num);
    multicore_launch_core1(core1_entry);

    // 4. Enable hardware watchdog (fed only when Core 1 heartbeat advances)
    watchdog_enable(WATCHDOG_TIMEOUT_MS, true);

    uint32_t last_c1_hb = 0;
    uint32_t next_rtc_ms = 0;
    uint32_t next_keepalive_ms = 0;
    uint32_t gp7_off_ms = 0;
    uint32_t buz_off_ms = 0;

    bool stable_usb = g_shared.usb_present;
    bool cand_usb = stable_usb;
    uint8_t usb_cnt = 0;
    uint8_t i2c_err_cnt = 0;

    uint8_t last_trig_min = 0xFF;
    uint8_t last_chime_hr = 0xFF;
    bool snooze_active = false;
    uint8_t snooze_h = 0, snooze_m = 0;
    uint32_t alarm_start_ms = 0;

    while (true) {
        uint32_t now_ms = to_ms_since_boot(get_absolute_time());

        // Non-blocking pulse off timers (GP7 & GP8)
        if (gp7_off_ms != 0 && (int32_t)(now_ms - gp7_off_ms) >= 0) {
            gpio_put(PIN_IP5306_KEY, 0);
            gp7_off_ms = 0;
        }
        if (buz_off_ms != 0 && (int32_t)(now_ms - buz_off_ms) >= 0) {
            gpio_put(PIN_BUZZER, 0);
            buz_off_ms = 0;
        }

        // Debounce GP22 USB 5V sense (~30 ms)
        bool cur_usb = power_mgr_usb_present();
        if (cur_usb != stable_usb) {
            if (cur_usb == cand_usb && ++usb_cnt >= 3) {
                stable_usb = cur_usb;
                usb_cnt = 0;
                uint32_t irq = spin_lock_blocking(g_lock);
                g_shared.usb_present = stable_usb;
                spin_unlock(g_lock, irq);

                if (!stable_usb) {
                    // Transitioned to battery: fire 100 ms IP5306 wake/keep-alive pulse
                    gpio_put(PIN_IP5306_KEY, 1);
                    gp7_off_ms = now_ms + IP5306_KEY_PULSE_MS;
                    next_keepalive_ms = now_ms + IP5306_KEEPALIVE_MS;
                } else {
                    next_keepalive_ms = 0;
                }
            } else if (cur_usb != cand_usb) {
                cand_usb = cur_usb;
                usb_cnt = 1;
            }
        } else {
            usb_cnt = 0;
        }

        // Periodic IP5306 keep-alive ONLY when USB is absent
        if (!stable_usb && next_keepalive_ms != 0 &&
            (int32_t)(now_ms - next_keepalive_ms) >= 0) {
            gpio_put(PIN_IP5306_KEY, 1);
            gp7_off_ms = now_ms + IP5306_KEY_PULSE_MS;
            next_keepalive_ms = now_ms + IP5306_KEEPALIVE_MS;
        }

        // Poll DS3231 every 200 ms on I2C0
        if ((int32_t)(now_ms - next_rtc_ms) >= 0) {
            next_rtc_ms = now_ms + 200u;
            if (ds3231_read_state(&rtc)) {
                i2c_err_cnt = 0;
                uint32_t irq = spin_lock_blocking(g_lock);
                g_shared.sec     = rtc.sec;
                g_shared.min     = rtc.min;
                g_shared.hour    = rtc.hour;
                g_shared.day     = rtc.day;
                g_shared.date    = rtc.date;
                g_shared.month   = rtc.month;
                g_shared.year    = rtc.year;
                g_shared.temp_c  = rtc.temp_c;
                g_shared.rtc_osf = rtc.osf;
                g_shared.rtc_ok  = true;

                // Check Alarms & Snooze on minute boundary
                bool save_once_disable = false;
                clock_settings_t once_cfg;
                if (rtc.min != last_trig_min && rtc.sec < 2) {
                    last_trig_min = rtc.min;
                    if (g_shared.settings.al1_en &&
                        rtc.hour == g_shared.settings.al1_hour &&
                        rtc.min == g_shared.settings.al1_min &&
                        alarm_day_matches(g_shared.settings.al1_mode, rtc.day)) {
                        g_shared.alarm_ringing = 1;
                        alarm_start_ms = now_ms;
                        snooze_active = false;
                        if (g_shared.settings.al1_mode == 3) {
                            g_shared.settings.al1_en = 0;
                            once_cfg = g_shared.settings;
                            save_once_disable = true;
                        }
                    } else if (g_shared.settings.al2_en &&
                               rtc.hour == g_shared.settings.al2_hour &&
                               rtc.min == g_shared.settings.al2_min &&
                               alarm_day_matches(g_shared.settings.al2_mode, rtc.day)) {
                        g_shared.alarm_ringing = 2;
                        alarm_start_ms = now_ms;
                        snooze_active = false;
                        if (g_shared.settings.al2_mode == 3) {
                            g_shared.settings.al2_en = 0;
                            once_cfg = g_shared.settings;
                            save_once_disable = true;
                        }
                    } else if (snooze_active &&
                               rtc.hour == snooze_h && rtc.min == snooze_m) {
                        g_shared.alarm_ringing = 1;
                        alarm_start_ms = now_ms;
                        snooze_active = false;
                    }
                }

                // Daytime hourly chime (07:00..22:00, USB present, chime enabled)
                if (g_shared.settings.chime_en && stable_usb &&
                    rtc.min == 0 && rtc.sec < 2 && rtc.hour != last_chime_hr &&
                    rtc.hour >= APP_CHIME_START_HOUR && rtc.hour <= APP_CHIME_END_HOUR &&
                    g_shared.alarm_ringing == 0) {
                    last_chime_hr = rtc.hour;
                    gpio_put(PIN_BUZZER, 1);
                    buz_off_ms = now_ms + APP_CHIME_CHIRP_MS;
                }
                spin_unlock(g_lock, irq);
                if (save_once_disable) {
                    (void)settings_save_eeprom(&once_cfg);
                }
            } else {
                if (++i2c_err_cnt >= 3) {
                    rtc_i2c_recover();
                    i2c_err_cnt = 0;
                }
            }
        }

        // Process Core 1 commands & check heartbeat
        uint32_t irq = spin_lock_blocking(g_lock);
        core_cmd_type_t cmd = g_shared.cmd;
        uint8_t p1 = g_shared.cmd_p1;
        uint8_t p2 = g_shared.cmd_p2;
        uint8_t p3 = g_shared.cmd_p3;
        clock_settings_t cmd_cfg = g_shared.cmd_settings;
        g_shared.cmd = CORE_CMD_NONE;
        uint32_t c1_hb = g_shared.core1_heartbeat;
        bool pause_wd = g_shared.core1_pause_wd;
        uint8_t al_ring = g_shared.alarm_ringing;
        spin_unlock(g_lock, irq);

        switch (cmd) {
            case CORE_CMD_SET_TIME:
                (void)ds3231_set_time(p1, p2, 0);
                break;
            case CORE_CMD_SET_DATE:
                (void)ds3231_set_date(p1, p2, p3, 1);
                break;
            case CORE_CMD_SAVE_SETTINGS:
                irq = spin_lock_blocking(g_lock);
                g_shared.settings = cmd_cfg;
                spin_unlock(g_lock, irq);
                (void)settings_save_eeprom(&cmd_cfg);
                break;
            case CORE_CMD_STOP_ALARM:
                irq = spin_lock_blocking(g_lock);
                g_shared.alarm_ringing = 0;
                spin_unlock(g_lock, irq);
                snooze_active = false;
                gpio_put(PIN_BUZZER, 0);
                buz_off_ms = 0;
                break;
            case CORE_CMD_SNOOZE_ALARM:
                irq = spin_lock_blocking(g_lock);
                g_shared.alarm_ringing = 0;
                add_minutes(g_shared.hour, g_shared.min, SNOOZE_MIN, &snooze_h, &snooze_m);
                spin_unlock(g_lock, irq);
                snooze_active = true;
                gpio_put(PIN_BUZZER, 0);
                buz_off_ms = 0;
                break;
            case CORE_CMD_KEY_CHIRP:
                if (al_ring == 0 && buz_off_ms == 0) {
                    gpio_put(PIN_BUZZER, 1);
                    buz_off_ms = now_ms + APP_KEY_CHIRP_MS;
                }
                break;
            default:
                break;
        }

        // Progressive 4-stage alarm ramp (gentle -> moderate -> firm -> urgent, 3-min max)
        if (al_ring != 0) {
            uint32_t elapsed = (uint32_t)(now_ms - alarm_start_ms);
            if (elapsed >= ALARM_MAX_DUR_MS) {
                irq = spin_lock_blocking(g_lock);
                g_shared.alarm_ringing = 0;
                spin_unlock(g_lock, irq);
                gpio_put(PIN_BUZZER, 0);
            } else {
                bool buzz_on = false;
                if (elapsed < APP_ALARM_STAGE1_END_MS) {
                    // Stage 1: gentle short blip every 2.0 s
                    buzz_on = (elapsed % 2000u) < 40u;
                } else if (elapsed < APP_ALARM_STAGE2_END_MS) {
                    // Stage 2: moderate double-beep every 1.2 s
                    uint32_t p = elapsed % 1200u;
                    buzz_on = (p < 75u) || (p >= 165u && p < 240u);
                } else if (elapsed < APP_ALARM_STAGE3_END_MS) {
                    // Stage 3: firm triple-beep every 0.9 s
                    uint32_t p = elapsed % 900u;
                    buzz_on = (p < 100u) || (p >= 180u && p < 280u) || (p >= 360u && p < 460u);
                } else {
                    // Stage 4: urgent rapid pulsing
                    buzz_on = (elapsed % 200u) < 120u;
                }
                gpio_put(PIN_BUZZER, buzz_on ? 1 : 0);
            }
        }

        // Feed hardware watchdog only if Core 1 is alive (or paused in HW selftest)
        if (pause_wd || c1_hb != last_c1_hb) {
            last_c1_hb = c1_hb;
            watchdog_update();
        }

        sleep_ms(20);
    }
}
```

## `src/ds3231.h`

```c
#ifndef DS3231_H
#define DS3231_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t sec;
    uint8_t min;
    uint8_t hour;
    uint8_t day;
    uint8_t date;
    uint8_t month;
    uint8_t year;   // 00..99 (2000..2099)
    bool osf;       // Oscillator Stop Flag (DS3231 0x0F bit 7)
    float temp_c;   // On-chip temperature in Celsius
} ds3231_state_t;

typedef struct {
    bool ds3231_found;  // 0x68 ACKed
    bool eeprom_found;  // 0x57 ACKed
    uint8_t total_found;
} i2c_scan_result_t;

void rtc_i2c_init(void);
void rtc_i2c_recover(void);
i2c_scan_result_t rtc_i2c_scan(bool verbose);
bool ds3231_read_state(ds3231_state_t *out);
bool ds3231_set_time(uint8_t hour24, uint8_t min, uint8_t sec);
bool ds3231_set_date(uint8_t year00_99, uint8_t month, uint8_t date, uint8_t dow);

#endif // DS3231_H
```

## `src/ds3231.c`

```c
#include "ds3231.h"
#include "config.h"
#include <stdio.h>
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/time.h"

static uint8_t bcd_to_bin(uint8_t val) {
    return (uint8_t)((val & 0x0Fu) + ((val >> 4) * 10u));
}

static uint8_t bin_to_bcd(uint8_t val) {
    return (uint8_t)(((val / 10u) << 4) | (val % 10u));
}

void rtc_i2c_recover(void) {
    // 9-clock SCL pulse recovery if an I2C slave is holding SDA LOW
    gpio_init(PIN_I2C0_SDA);
    gpio_set_dir(PIN_I2C0_SDA, GPIO_IN);
    gpio_pull_up(PIN_I2C0_SDA);

    gpio_init(PIN_I2C0_SCL);
    gpio_put(PIN_I2C0_SCL, 1);
    gpio_set_dir(PIN_I2C0_SCL, GPIO_OUT);

    for (int i = 0; i < 9; i++) {
        gpio_put(PIN_I2C0_SCL, 0);
        sleep_us(5);
        gpio_put(PIN_I2C0_SCL, 1);
        sleep_us(5);
    }
    rtc_i2c_init();
}

void rtc_i2c_init(void) {
    i2c_init(RTC_I2C_PORT, RTC_I2C_BAUD_HZ);
    gpio_set_function(PIN_I2C0_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C0_SCL, GPIO_FUNC_I2C);
    // Internal pull-ups enabled as safe fallback; external 4.7k pull-ups dominate
    gpio_pull_up(PIN_I2C0_SDA);
    gpio_pull_up(PIN_I2C0_SCL);
}

i2c_scan_result_t rtc_i2c_scan(bool verbose) {
    i2c_scan_result_t res = {0};

    if (verbose) {
        printf("[I2C0] Scanning 0x08..0x77 (SDA=GP%d, SCL=GP%d)...\n",
               PIN_I2C0_SDA, PIN_I2C0_SCL);
    }

    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        uint8_t rx = 0;
        int ret = i2c_read_timeout_us(RTC_I2C_PORT, addr, &rx, 1, false,
                                      RTC_I2C_TIMEOUT_US);
        if (ret >= 0) {
            res.total_found++;
            if (addr == DS3231_I2C_ADDR) {
                res.ds3231_found = true;
            } else if (addr == AT24C32_I2C_ADDR) {
                res.eeprom_found = true;
            }
            if (verbose) {
                printf("  -> ACK at 0x%02X%s\n", addr,
                       (addr == DS3231_I2C_ADDR)  ? " (DS3231)" :
                       (addr == AT24C32_I2C_ADDR) ? " (AT24C32)" : "");
            }
        }
    }

    if (verbose && res.total_found == 0) {
        printf("  -> No I2C devices found! Check 3.3V, SDA/SCL, and pull-ups.\n");
    }
    return res;
}

bool ds3231_read_state(ds3231_state_t *out) {
    if (!out) {
        return false;
    }

    uint8_t reg = 0x00;
    uint8_t time_buf[7] = {0};

    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    if (i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, time_buf, 7, false,
                            RTC_I2C_TIMEOUT_US) != 7) {
        return false;
    }

    out->sec   = bcd_to_bin(time_buf[0] & 0x7Fu);
    out->min   = bcd_to_bin(time_buf[1] & 0x7Fu);
    // Handle 12h vs 24h bit in DS3231 register 0x02
    if (time_buf[2] & 0x40u) {
        uint8_t hr12 = bcd_to_bin(time_buf[2] & 0x1Fu);
        bool pm = (time_buf[2] & 0x20u) != 0;
        if (hr12 == 12) {
            out->hour = pm ? 12 : 0;
        } else {
            out->hour = pm ? (uint8_t)(hr12 + 12) : hr12;
        }
    } else {
        out->hour = bcd_to_bin(time_buf[2] & 0x3Fu);
    }
    out->day   = bcd_to_bin(time_buf[3] & 0x07u);
    out->date  = bcd_to_bin(time_buf[4] & 0x3Fu);
    out->month = bcd_to_bin(time_buf[5] & 0x1Fu);
    out->year  = bcd_to_bin(time_buf[6]);

    // Read status register (0x0F) and temperature (0x11..0x12)
    uint8_t stat_reg = 0x0F;
    uint8_t stat_val = 0;
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1 ||
        i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_val, 1, false,
                            RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    out->osf = (stat_val & 0x80u) != 0;

    uint8_t temp_reg = 0x11;
    uint8_t temp_buf[2] = {0};
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &temp_reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1 ||
        i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, temp_buf, 2, false,
                            RTC_I2C_TIMEOUT_US) != 2) {
        return false;
    }
    int8_t msb = (int8_t)temp_buf[0];
    uint8_t frac = (temp_buf[1] >> 6) & 0x03u;
    out->temp_c = (float)msb + ((float)frac * 0.25f);

    return true;
}

bool ds3231_set_time(uint8_t hour24, uint8_t min, uint8_t sec) {
    uint8_t pkt[4] = {0x00, bin_to_bcd(sec), bin_to_bcd(min), bin_to_bcd(hour24)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, pkt, 4, false,
                             RTC_I2C_TIMEOUT_US) != 4) {
        return false;
    }
    // Clear OSF bit (0x0F bit 7)
    uint8_t stat_reg = 0x0F;
    uint8_t stat_val = 0;
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_reg, 1, true,
                             RTC_I2C_TIMEOUT_US) == 1 &&
        i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_val, 1, false,
                            RTC_I2C_TIMEOUT_US) == 1) {
        uint8_t clr[2] = {0x0F, (uint8_t)(stat_val & ~0x80u)};
        (void)i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, clr, 2, false,
                                   RTC_I2C_TIMEOUT_US);
    }
    return true;
}

bool ds3231_set_date(uint8_t year00_99, uint8_t month, uint8_t date, uint8_t dow) {
    uint8_t pkt[5] = {
        0x03,
        bin_to_bcd(dow),
        bin_to_bcd(date),
        bin_to_bcd(month),
        bin_to_bcd(year00_99)
    };
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, pkt, 5, false,
                                RTC_I2C_TIMEOUT_US) == 5;
}
```

## `src/settings_store.h`

```c
#ifndef SETTINGS_STORE_H
#define SETTINGS_STORE_H

#include "shared_state.h"
#include <stdbool.h>

void settings_load_defaults(clock_settings_t *out);
bool settings_load_eeprom(clock_settings_t *out);
bool settings_save_eeprom(const clock_settings_t *in);

#endif // SETTINGS_STORE_H
```

## `src/settings_store.c`

```c
#include "settings_store.h"
#include "config.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"
#include <string.h>

#define SETTINGS_EEPROM_ADDR 0x0000u
#define SETTINGS_MAGIC       0x544B4333u // "TKC3"

typedef struct {
    uint32_t magic;
    clock_settings_t cfg;
    uint16_t crc;
} eeprom_record_t;

static uint16_t calc_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0xA001u) : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

void settings_load_defaults(clock_settings_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->fmt_24h    = CFG_DEFAULT_24H_FORMAT; // 0 = 12H default
    out->brightness = 0;                      // 0 = AUTO
    out->al1_en     = 0;
    out->al1_hour   = 7;
    out->al1_min    = 0;
    out->al1_mode   = 0; // DAILY
    out->al2_en     = 0;
    out->al2_hour   = 8;
    out->al2_min    = 0;
    out->al2_mode   = 0; // DAILY
    out->sound_en   = 1;
    out->chime_en   = 1;
    out->snake_hi   = 0;
}

bool settings_load_eeprom(clock_settings_t *out) {
    if (!out) return false;
    uint8_t addr[2] = {(uint8_t)(SETTINGS_EEPROM_ADDR >> 8),
                       (uint8_t)(SETTINGS_EEPROM_ADDR & 0xFFu)};
    eeprom_record_t rec = {0};

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)&rec,
                            sizeof(rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(rec)) {
        settings_load_defaults(out);
        return false;
    }

    uint16_t expected = calc_crc16((const uint8_t *)&rec,
                                   sizeof(rec) - sizeof(rec.crc));
    if (rec.magic != SETTINGS_MAGIC || rec.crc != expected) {
        settings_load_defaults(out);
        return false;
    }

    *out = rec.cfg;
    // Clamp fields to valid ranges
    if (out->fmt_24h > 1) out->fmt_24h = 0;
    if (out->brightness > 15) out->brightness = 0;
    if (out->al1_hour > 23) out->al1_hour = 7;
    if (out->al1_min > 59) out->al1_min = 0;
    if (out->al1_mode > 3) out->al1_mode = 0;
    if (out->al2_hour > 23) out->al2_hour = 8;
    if (out->al2_min > 59) out->al2_min = 0;
    if (out->al2_mode > 3) out->al2_mode = 0;
    return true;
}

bool settings_save_eeprom(const clock_settings_t *in) {
    if (!in) return false;
    eeprom_record_t rec = {0};
    rec.magic = SETTINGS_MAGIC;
    rec.cfg   = *in;
    rec.crc   = calc_crc16((const uint8_t *)&rec,
                           sizeof(rec) - sizeof(rec.crc));

    // AT24C32 has 32-byte pages; record fits in a single page at 0x0000
    uint8_t pkt[2 + sizeof(eeprom_record_t)];
    pkt[0] = (uint8_t)(SETTINGS_EEPROM_ADDR >> 8);
    pkt[1] = (uint8_t)(SETTINGS_EEPROM_ADDR & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);
    return true;
}
```

## `src/power_mgr.h`

```c
#ifndef POWER_MGR_H
#define POWER_MGR_H

#include <stdbool.h>
#include <stdint.h>

void power_mgr_init(void);
bool power_mgr_usb_present(void);
bool power_mgr_diag_strap_active(void);
bool power_mgr_rtc_sqw_level(void);
void power_mgr_buzzer_chirp(uint32_t ms);
void power_mgr_ip5306_pulse(uint32_t ms);

#endif // POWER_MGR_H
```

## `src/power_mgr.c`

```c
#include "power_mgr.h"
#include "config.h"
#include "hardware/gpio.h"
#include "pico/time.h"

void power_mgr_init(void) {
    // Outputs: force LOW immediately to keep MOSFETs Q1/Q2 OFF at boot
    gpio_init(PIN_IP5306_KEY);
    gpio_put(PIN_IP5306_KEY, 0);
    gpio_set_dir(PIN_IP5306_KEY, GPIO_OUT);

    gpio_init(PIN_BUZZER);
    gpio_put(PIN_BUZZER, 0);
    gpio_set_dir(PIN_BUZZER, GPIO_OUT);

    // GP22: Inverted USB 5V sense (external R5 10k pull-up to 3.3V)
    gpio_init(PIN_USB_SENSE);
    gpio_set_dir(PIN_USB_SENSE, GPIO_IN);
    gpio_disable_pulls(PIN_USB_SENSE);

    // GP20: Engineering / Diag strap (internal pull-up; LOW = ENG mode)
    gpio_init(PIN_DIAG_STRAP);
    gpio_set_dir(PIN_DIAG_STRAP, GPIO_IN);
    gpio_pull_up(PIN_DIAG_STRAP);

    // GP23: DS3231 SQW/INT (open-drain active-LOW)
    gpio_init(PIN_RTC_SQW_INT);
    gpio_set_dir(PIN_RTC_SQW_INT, GPIO_IN);
#if CFG_SQW_INTERNAL_PULLUP
    gpio_pull_up(PIN_RTC_SQW_INT);
#else
    gpio_disable_pulls(PIN_RTC_SQW_INT);
#endif
}

bool power_mgr_usb_present(void) {
    // GP22 is inverted by Q4: LOW (0) = USB_PRESENT, HIGH (1) = USB_ABSENT
    return !gpio_get(PIN_USB_SENSE);
}

bool power_mgr_diag_strap_active(void) {
    return !gpio_get(PIN_DIAG_STRAP);
}

bool power_mgr_rtc_sqw_level(void) {
    return gpio_get(PIN_RTC_SQW_INT);
}

void power_mgr_buzzer_chirp(uint32_t ms) {
    if (ms > 500) ms = 500;
    gpio_put(PIN_BUZZER, 1);
    sleep_ms(ms);
    gpio_put(PIN_BUZZER, 0);
}

void power_mgr_ip5306_pulse(uint32_t ms) {
    if (ms > 500) ms = 500;
    gpio_put(PIN_IP5306_KEY, 1);
    sleep_ms(ms);
    gpio_put(PIN_IP5306_KEY, 0);
}
```

## `src/keypad_adc.h`

```c
#ifndef KEYPAD_ADC_H
#define KEYPAD_ADC_H

#include <stdint.h>

typedef enum {
    KEY1_IDLE = 0,
    KEY1_MENU,   // raw ~26-32
    KEY1_AUTO,   // raw ~572-619
    KEY1_DOWN    // raw ~1298-1387
} key1_id_t;

typedef enum {
    KEY2_IDLE = 0,
    KEY2_POWER,  // raw ~24-29
    KEY2_UP,     // raw ~569-618
    KEY2_INPUT   // raw ~1291-1377
} key2_id_t;

void keypad_adc_init(void);
uint16_t keypad_adc_read_raw(uint8_t adc_ch);
key1_id_t keypad_decode_key1(uint16_t raw, key1_id_t prev);
key2_id_t keypad_decode_key2(uint16_t raw, key2_id_t prev);
const char *keypad_key1_name(key1_id_t k);
const char *keypad_key2_name(key2_id_t k);

#endif // KEYPAD_ADC_H
```

## `src/keypad_adc.c`

```c
#include "keypad_adc.h"
#include "config.h"
#include "hardware/adc.h"

void keypad_adc_init(void) {
    adc_init();
    adc_gpio_init(PIN_KEY1_ADC);
    adc_gpio_init(PIN_KEY2_ADC);
}

uint16_t keypad_adc_read_raw(uint8_t adc_ch) {
    adc_select_input(adc_ch);
    (void)adc_read();

    uint32_t sum = 0;
    for (int i = 0; i < ADC_AVG_SAMPLES; i++) {
        sum += adc_read();
    }
    return (uint16_t)(sum / ADC_AVG_SAMPLES);
}

key1_id_t keypad_decode_key1(uint16_t raw, key1_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY1_MENU;
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY1_AUTO;
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY1_DOWN;
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY1_IDLE;
    return prev;
}

key2_id_t keypad_decode_key2(uint16_t raw, key2_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY2_POWER;
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY2_UP;
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY2_INPUT;
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY2_IDLE;
    return prev;
}

const char *keypad_key1_name(key1_id_t k) {
    switch (k) {
        case KEY1_MENU: return "MENU";
        case KEY1_AUTO: return "AUTO";
        case KEY1_DOWN: return "DOWN";
        default:        return "IDLE";
    }
}

const char *keypad_key2_name(key2_id_t k) {
    switch (k) {
        case KEY2_POWER: return "POWER";
        case KEY2_UP:    return "UP";
        case KEY2_INPUT: return "INPUT";
        default:         return "IDLE";
    }
}
```

