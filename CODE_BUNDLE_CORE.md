# RP2040 Desktop Tank Clock - Code Bundle (Core)

## `CMakeLists.txt`

```cmake
# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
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
    src/anim_engine.c
    src/odo_engine.c
    src/fx_engine.c
    src/moon_phase.c
    src/hw_selftest.c
)

target_include_directories(tank_clock PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
)

target_compile_definitions(tank_clock PRIVATE
    PICO_CORE1_STACK_SIZE=0x1000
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

```h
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

## `include/app_config.h`

```h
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
#define APP_BAT_FIXED_BRIGHTNESS    0x00u   // Locked 1/32 duty on battery (0x00..0x0F)
#define APP_BAT_SLEEP_DELAY_MS      2000u   // Auto display-off after USB removal (matches unplug anim)
#define APP_BAT_KEY_WAKE_MS         5000u   // Display peek duration on key press in battery mode
#define APP_USB_PLUG_ANIM_MS        4000u   // Retro USB plugged-in animation duration
#define APP_USB_UNPLUG_ANIM_MS      2000u   // Retro USB detached animation before display-off

// --- Auto Brightness (4-Zone Circadian USB Mode) ---
#define APP_NIGHT_START_HOUR        23u     // 23:00 -> night
#define APP_NIGHT_END_HOUR          6u      // 06:30 -> dawn
#define APP_NIGHT_END_MIN           30u
#define APP_AUTO_BRT_NIGHT          0x00u   // 23:00..06:29 (1/32 duty)
#define APP_AUTO_BRT_DAWN           0x01u   // 06:30..08:59
#define APP_AUTO_BRT_DAY            0x02u   // 09:00..19:29 (indoor friendly)
#define APP_AUTO_BRT_EVENING        0x01u   // 19:30..22:59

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
#define APP_BRT_HUD_MS              1200u   // Keep B:xx HUD visible until save triggers
#define APP_BRT_SAVE_DELAY_MS       1200u   // Save cleanly right as HUD closes
#define APP_UI_FRAME_US             8333u   // 120.0 Hz fixed-timestep UI loop
#define APP_SLEEP_FRAME_US          100000u // 10.0 Hz polling when display is off (battery savings)
#define APP_KEY_DEBOUNCE_SAMPLES    6u      // 6 x 8.33 ms = 50 ms RC-glitch immunity
#define APP_SCROLL_LEAD_MS          600u
#define APP_SCROLL_PX_MS            33u     // Exact 4 frames at 120 Hz (silky scroll)
#define APP_SCROLL_TAIL_MS          600u
#define APP_KEY_REPEAT_DELAY_MS     450u
#define APP_KEY_REPEAT_RATE_MS      110u
#define APP_AUTO_REPEAT_RATE_MS     150u
#define APP_SHOW_CAP_MIN            0x03u
#define APP_SHOW_CAP_SPAN           0x02u
#define APP_FX_IN_MENUS             0
#define APP_AMPM_ICON               1

// --- Odometer Roll Engine ---
#define ODO_DUR_MS          300   /* clock digit roll */
#define ODO_STAGGER_MS       70   /* carry ripple per digit */
#define ODO_MENU_DUR_MS     220
#define ODO_EDIT_DUR_MS     160
#define ODO_REPEAT_DUR_MS    90   /* used while key auto-repeat is active */
#define ODO_GAP_ROWS          1
#define ODO_OVS_ENABLE        0

#endif // APP_CONFIG_H
```

## `include/config.h`

```h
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

// Keypad ADC (Samsung 6-key resistor ladder — verified v2 mapping)
#define PIN_KEY1_ADC            26              // ADC0: MENU / AUTO / DOWN
#define PIN_KEY2_ADC            28              // ADC2: POWER / UP / INPUT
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

## `include/shared_state.h`

```h
#ifndef SHARED_STATE_H
#define SHARED_STATE_H

#include <stdbool.h>
#include <stdint.h>

#define CORE_CMD_QUEUE_SIZE 8u

typedef struct {
    uint8_t fmt_24h;        // 0 = 12H AM/PM (default), 1 = 24H
    uint8_t brightness;     // 0 = AUTO, 1..16 = fixed (maps to hw 0x00..0x0F)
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
    AL3_MODE_ALT_DAY = 0,   // Every 2 days
    AL3_MODE_WEEKLY,        // Every 7 days
    AL3_MODE_ALT_WEEK,      // Every 14 days
    AL3_MODE_MONTHLY        // Same day-of-month
} al3_mode_t;

typedef struct {
    uint8_t  al3_en;          // 0 or 1
    uint8_t  al3_hour;        // 0..23
    uint8_t  al3_min;         // 0..59
    uint8_t  al3_mode;        // al3_mode_t (0..3)
    uint8_t  al3_gentle;      // 1 = gentle reminder (soft double-pip/30s, any-key dismiss)
    uint16_t al3_anchor_day;  // days_since_2000() of first scheduled ring
    int8_t   temp_offset_q2;  // -20..+20 (-5.0 C .. +5.0 C in 0.25 C steps)
    uint8_t  desk_lock;       // 1 = guard SET TIME/DATE/ALARMS behind 2 s INPUT hold
    uint8_t  clock_face;      // bits0..2 face (0..2), bits3..7 fx_ext (0=legacy,1..15 FX,16 SHUFFLE,17 HOUR)
    uint8_t  smart_mode;      // 1 = Smart Clock (night zero-motion + circadian dim + sunrise), 0 = OFF
    uint8_t  anim_cfg;        // Bits 0..1: anim_speed (0=SMOOTH,1=ZEN,2=CLASSIC,3=TURBO); Bits 2..4: digit_fx (0=ROLL,1=DROP,2=RAIN,3=WIPE,4=ODOMETER)
} ext_settings_t;

#define EXT_GET_ANIM_SPEED(e) ((e).anim_cfg & 0x03u)
#define EXT_GET_DIGIT_FX(e)   (((e).anim_cfg >> 2) & 0x07u)
#define EXT_GET_FONT(e)       (((e).anim_cfg >> 5) & 0x07u)
#define EXT_SET_ANIM_SPEED(e, s) ((e).anim_cfg = (uint8_t)(((e).anim_cfg & ~0x03u) | ((s) & 0x03u)))
#define EXT_SET_DIGIT_FX(e, f)   ((e).anim_cfg = (uint8_t)(((e).anim_cfg & ~0x1Cu) | (((f) & 0x07u) << 2)))
#define EXT_SET_FONT(e, fn)      ((e).anim_cfg = (uint8_t)(((e).anim_cfg & ~0xE0u) | (((fn) & 0x07u) << 5)))
#define EXT_GET_FACE(e)        ((e).clock_face & 0x07u)
#define EXT_SET_FACE(e, f)     ((e).clock_face = (uint8_t)(((e).clock_face & 0xF8u) | ((f) & 0x07u)))
#define EXT_GET_FX_EXT(e)      (((e).clock_face >> 3) & 0x1Fu)
#define EXT_SET_FX_EXT(e, x)   ((e).clock_face = (uint8_t)(((e).clock_face & 0x07u) | (((x) & 0x1Fu) << 3)))
#define EXT_GET_SMART(e)       ((e).smart_mode & 0x01u)
#define EXT_SET_SMART(e, s)    ((e).smart_mode = (uint8_t)(((e).smart_mode & ~0x01u) | ((s) & 0x01u)))
#define EXT_GET_SCROLL_SPEED(e)   (((e).smart_mode >> 1) & 0x03u)
#define EXT_SET_SCROLL_SPEED(e,v) ((e).smart_mode = (uint8_t)(((e).smart_mode & ~0x06u) | (((v) & 0x03u) << 1)))
#define EXT_GET_SCROLL_MODE(e)    (((e).smart_mode >> 3) & 0x01u)
#define EXT_SET_SCROLL_MODE(e,m)  ((e).smart_mode = (uint8_t)(((e).smart_mode & ~0x08u) | (((m) & 0x01u) << 3)))

typedef struct {
    uint16_t breakout_hi;
    uint16_t space_hi;
    uint16_t dino_hi;
    uint16_t jump_hi;
    uint16_t pong_hi;
} game_scores_t;

typedef enum {
    CORE_CMD_NONE = 0,
    CORE_CMD_SET_TIME,
    CORE_CMD_SET_DATE,
    CORE_CMD_SAVE_SETTINGS,
    CORE_CMD_SAVE_EXT,
    CORE_CMD_SAVE_SCORES,
    CORE_CMD_RESET,
    CORE_CMD_STOP_ALARM,
    CORE_CMD_SNOOZE_ALARM,
    CORE_CMD_REBOOT
} core_cmd_type_t;

// Bitmask for CORE_CMD_RESET (p1)
#define RESET_MASK_SETTINGS  (1u << 0)
#define RESET_MASK_ALARMS    (1u << 1)
#define RESET_MASK_SCORES    (1u << 2)
#define RESET_MASK_TELEMETRY (1u << 3)
#define RESET_MASK_EVENTS    (1u << 4)
#define RESET_MASK_FACTORY   (0x1Fu)

typedef enum {
    AUDIO_CUE_NONE = 0,
    AUDIO_CUE_TICK,       // 8 ms detent click
    AUDIO_CUE_CONFIRM,    // Double-tap save confirm
    AUDIO_CUE_BACK,       // 16 ms soft back tap
    AUDIO_CUE_CHIME,      // Twin-pip hourly chime
    AUDIO_CUE_TIMER_DONE, // 1 Hz double-beep
    AUDIO_CUE_KEY_MENU,   // Crisp medium tap
    AUDIO_CUE_KEY_UP,     // Rising double-tick (short -> longer)
    AUDIO_CUE_KEY_DOWN,   // Falling double-tick (longer -> short)
    AUDIO_CUE_KEY_INPUT,  // Solid enter click
    AUDIO_CUE_KEY_AUTO,   // Quick bright pip
    AUDIO_CUE_KEY_POWER,  // Firm long tap
    AUDIO_CUE_LONG_PRESS  // Distinct triple chirp for long-press
} audio_cue_t;

typedef struct {
    core_cmd_type_t  cmd;
    uint8_t          p1;
    uint8_t          p2;
    uint8_t          p3;
    clock_settings_t settings;
    ext_settings_t   ext;
    game_scores_t    scores;
} core_cmd_msg_t;

typedef struct {
    uint8_t  cpu_pct;          // 0..100
    uint8_t  gpu_pct;          // 0..100 (0 if unavailable)
    uint8_t  ram_pct;          // 0..100
    uint32_t ram_used_mb;      // RAM used in MB
    uint32_t ram_total_mb;     // RAM total in MB
    uint8_t  disk_pct;         // 0..100 (aggregated across all drives)
    uint32_t disk_used_gb;     // Aggregated used GB
    uint32_t disk_total_gb;    // Aggregated total GB
    uint32_t down_kbps;        // Download speed KB/s
    uint32_t up_kbps;          // Upload speed KB/s
    uint32_t last_ms;          // Timestamp of last SYS packet (0 = never)
} sys_stats_t;

typedef struct {
    // Core 0 -> Core 1 (copied atomically as ui_snapshot_t each UI frame)
    uint8_t  sec;
    uint8_t  min;
    uint8_t  hour;              // 0..23
    uint8_t  day;               // 1=Sun .. 7=Sat
    uint8_t  date;              // 1..31
    uint8_t  month;             // 1..12
    uint8_t  year;              // 0..99
    int16_t  temp_c_q2;         // Calibrated quarter-degrees C (value * 4)
    int16_t  temp_hi_q2;        // RAM-only 24h high
    int16_t  temp_lo_q2;        // RAM-only 24h low
    int16_t  mcu_temp_q2;       // RP2040 internal die temperature (0.25 C units)
    int8_t   temp_trend;        // -1 cooling, 0 steady, +1 warming
    uint16_t last_outage_min;   // Last mains outage duration (minutes)
    uint16_t cum_bat_min;       // Cumulative battery runtime (minutes)
    bool     rtc_ok;
    bool     rtc_osf;
    bool     usb_present;
    uint8_t  alarm_ringing;     // 0 = none, 1 = AL1, 2 = AL2, 3 = AL3
    uint8_t  snooze_alarm_id;   // 0 = none, 1 = AL1, 2 = AL2
    uint8_t  snooze_rem_min;    // Remaining snooze minutes
    bool     boot_eng_mode;     // GP20 LOW at boot or remote TEST
    uint32_t sqw_edge_ms;       // Timestamp of last GP23 1 Hz falling edge
    bool     sqw_locked;        // True when locked to DS3231 1 Hz SQW
    uint16_t adc_key1_raw;      // Core 0 sampled ADC0 (GP26: MENU/AUTO/DOWN)
    uint16_t adc_key2_raw;      // Core 0 sampled ADC2 (GP28: POWER/UP/INPUT)
    clock_settings_t settings;
    ext_settings_t   ext;
    game_scores_t    scores;
    sys_stats_t      sys;
} ui_snapshot_t;

typedef struct {
    ui_snapshot_t snap;

    // Core 0 <-> Core 1 bus-yield handshake for hw_selftest_run()
    volatile bool     core1_req_bus_yield; // Core 1 requests exclusive I2C0/GP7/GP8
    volatile bool     core0_bus_yielded;   // Core 0 acknowledges bus is idle

    // Core 1 -> Core 0
    volatile uint32_t core1_heartbeat;
    audio_cue_t       pending_cue;
    core_cmd_msg_t    cmd_q[CORE_CMD_QUEUE_SIZE];
    uint8_t           cmd_head;
    uint8_t           cmd_tail;
} shared_state_t;

#endif // SHARED_STATE_H
```

## `include/strings.h`

```h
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
#define STR_MENU_PC_STATS    "PC STATS"
#define STR_MENU_INFO        "INFO"
#define STR_MENU_SETTINGS    "SETTINGS"
#define STR_MENU_SKY         "SKY"
#define STR_NO_HOST          "NO HOST"

// Alarms submenu
#define STR_SUB_ALARM1       "ALARM 1"
#define STR_SUB_ALARM2       "ALARM 2"
#define STR_SUB_ALARM3       "ALARM 3"
#define STR_SUB_CHIME        "HOURLY CHIME"

// Games submenu
#define STR_GAME_SNAKE       "SNAKE"
#define STR_GAME_JUMP        "JUMP"
#define STR_GAME_PONG        "PONG"
#define STR_GAME_BREAKOUT    "BREAKOUT"
#define STR_GAME_SPACE       "SPACE IMPACT"
#define STR_GAME_DINO        "DINO RUN"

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
#define STR_SHOW_BREATHE     "BREATHE"
#define STR_SHOW_BREAKOUT    "BREAKOUT"
#define STR_SHOW_BOUNCE      "BOUNCE"
#define STR_SHOW_HORIZON     "HORIZON"
#define STR_SHOW_SCANNER     "SCANNER"
#define STR_SHOW_EQUALIZER   "EQUALIZER"
#define STR_SHOW_FIREWORKS   "FIREWORKS"
#define STR_SHOW_WARP        "WARP"
#define STR_SHOW_PENDULUM    "PENDULUM"
#define STR_SHOW_HELIX       "HELIX"
#define STR_SHOW_RIPPLES     "RIPPLES"
#define STR_SHOW_FIREFLIES   "FIREFLIES"
#define STR_SHOW_LAVA        "LAVA"
#define STR_SHOW_WATER       "WATER"
#define STR_SHOW_SAND        "SAND"
#define STR_SHOW_CRADLE      "CRADLE"
#define STR_SHOW_ORBIT       "ORBIT"
#define STR_SHOW_STRING      "STRING"
#define STR_SHOW_FIRE        "FIRE"
#define STR_SHOW_MATRIX      "MATRIX"
#define STR_SHOW_ANT         "LANGTON ANT"
#define STR_SHOW_MAZE        "MAZE"
#define STR_SHOW_SORT        "SORTING"
#define STR_SHOW_HEART       "HEART"
#define STR_SHOW_ECG         "ECG"
#define STR_SHOW_AI_SNAKE    "AI SNAKE"
#define STR_SHOW_AI_JUMP     "AI JUMP"
#define STR_SHOW_AI_PONG     "AI PONG"
#define STR_SHOW_AI_SPACE    "AI SPACE"
#define STR_SHOW_AI_DINO     "AI DINO"
#define STR_SHOW_AQUARIUM    "AQUARIUM"
#define STR_SHOW_MOON        "LUNAR CYCLE"

// Settings submenu
#define STR_SET_TIME         "SET TIME"
#define STR_SET_DATE         "SET DATE"
#define STR_SET_FORMAT       "FORMAT"
#define STR_SET_BRIGHTNESS   "BRIGHTNESS"
#define STR_SET_SOUND        "SOUND"
#define STR_SET_DESK_LOCK    "DESK LOCK"
#define STR_SET_TEMP_CAL     "TEMP CAL"
#define STR_SET_SMART_MODE   "SMART CLOCK"
#define STR_SET_ANIM_SPEED   "ANIM SPEED"
#define STR_SET_DIGIT_FX     "DIGIT FX"
#define STR_SET_FONT         "FONT"
#define STR_SET_SCROLL       "SCROLL"
#define STR_SET_RESET        "RESET"
#define STR_SET_REBOOT       "REBOOT"
#define STR_SET_HWTEST       "HARDWARE TEST"
#define STR_SET_BUILD_INFO   "BUILD INFO"
#define STR_NO_RTC           "NO RTC"
#define STR_KEY_ERR          "KEY ERR"
#define STR_REBOOT_ASK       "REBOOT? HOLD INPUT"
#define STR_REBOOTING        "REBOOTING"
#define STR_SCROLL_NORM      "SCR NORMAL"
#define STR_SCROLL_SLOW      "SCR SLOW"
#define STR_SCROLL_FAST      "SCR FAST"
#define STR_SCROLL_PING      "PING-PONG"
#define STR_SCROLL_LOOP      "MARQUEE"

// Status / Feedback banners
#define STR_SAVED            "SAVED"
#define STR_CANCEL           "CANCEL"
#define STR_EDIT_HINT        "UP/DN EDIT - INP NEXT"
#define STR_TIMER_DONE       "DONE!!"
#define STR_ALARM_ON         "ALARM ON"
#define STR_ALARM_OFF        "ALARM OFF"
#define STR_SNOOZE_OFF       "SNOOZE OFF"
#define STR_MODE_DAILY       "DAILY"
#define STR_MODE_WEEKDAYS    "WEEKDAYS"
#define STR_MODE_WEEKENDS    "WEEKENDS"
#define STR_MODE_ONCE        "ONCE"
#define STR_AL3_ALT_DAY      "ALT DAY"
#define STR_AL3_WEEKLY       "WEEKLY"
#define STR_AL3_ALT_WEEK     "ALT WEEK"
#define STR_AL3_MONTHLY      "MONTHLY"
#define STR_AL3_GENTLE       "GENTLE"
#define STR_AL3_LOUD         "LOUD"
#define STR_LOCK_ON          "LOCK ON"
#define STR_LOCK_OFF         "LOCK OFF"
#define STR_SMART_ON         "SMART ON"
#define STR_SMART_OFF        "SMART OFF"
#define STR_SHUFFLE_ON       "SHUFFLE ON"
#define STR_SHUFFLE_OFF      "SHUFFLE OFF"
#define STR_SPD_SMOOTH       "SMOOTH"
#define STR_SPD_ZEN          "ZEN"
#define STR_SPD_CLASSIC      "CLASSIC"
#define STR_SPD_TURBO        "TURBO"
#define STR_FX_ROLL          "ROLL"
#define STR_FX_DROP          "DROP"
#define STR_FX_RAIN          "RAIN"
#define STR_FX_WIPE          "WIPE"
#define STR_FONT_CLASSIC     "CLASSIC"
#define STR_FONT_IBM         "IBM BIOS"
#define STR_FONT_ARCADE      "ARCADE"
#define STR_FONT_SPECTRUM    "SPECTRUM"
#define STR_FONT_CHUNKY_8X6  "CHUNKY 8X6"
#define STR_FONT_LIGHT_8X6   "LIGHT 8X6"
#define STR_FONT_CHUNKY_8X   "CHUNKY 8X"
#define STR_FONT_LIGHT_8X    "LIGHT 8X"
#define STR_RST_SETTINGS     "RESET SETTINGS"
#define STR_RST_ALARMS       "RESET ALARMS"
#define STR_RST_SCORES       "RESET SCORES"
#define STR_RST_TELEM        "RESET TELEMETRY"
#define STR_RST_FACTORY      "FACTORY RESET"
#define STR_RST_DONE         "RESET DONE"
#define STR_FX_ODOMETER      "ODOMETER"
#define STR_LOCKED           "LOCKED"
#define STR_UNLOCKED         "UNLOCKED"
#define STR_HOLD_INPUT       "HOLD INP"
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

## `src/main.c`

```c
// ============================================================================
// main.c — Core 0 entry point: inputs, RTC/EEPROM, power, alarms, audio, CLI
// ============================================================================
// Core 0 owns I2C0 (DS3231 + AT24C32), ADC0/ADC2 keypad sampling, GP7 (IP5306),
// GP8 active buzzer sequencer, GP22 USB sense, GP23 1 Hz SQW/alarm IRQ,
// USB CDC serial CLI, dynamic 48/125 MHz sysclk scaling, and 4 s watchdog.
// Core 1 runs ui_engine_run() exclusively for SPI0 rendering at 120 Hz.
// ============================================================================

#include "config.h"
#include "app_config.h"
#include "ds3231.h"
#include "keypad_adc.h"
#include "power_mgr.h"
#include "settings_store.h"
#include "shared_state.h"
#include "ui_engine.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WATCHDOG_TIMEOUT_MS   APP_WATCHDOG_TIMEOUT_MS
#define IP5306_KEEPALIVE_MS   APP_IP5306_KEEPALIVE_MS
#define ALARM_MAX_DUR_MS      APP_ALARM_AUTO_STOP_MS
#define SNOOZE_MIN            APP_ALARM_SNOOZE_MIN

static shared_state_t g_shared;
static spin_lock_t   *g_lock;

// M3.6: Non-blocking multi-signature GP8 buzzer sequencer (1 ms hardware timer)
typedef struct {
    uint16_t dur_ms;
    uint8_t  on;
} cue_step_t;

static const cue_step_t CUE_TICK[]       = {{8, 1}};
static const cue_step_t CUE_BACK[]       = {{16, 1}};
static const cue_step_t CUE_CONFIRM[]    = {{12, 1}, {35, 0}, {22, 1}};
static const cue_step_t CUE_CHIME[]      = {{22, 1}, {85, 0}, {45, 1}};
static const cue_step_t CUE_TIMER_DONE[] = {{40, 1}, {70, 0}, {40, 1}};
static const cue_step_t CUE_KEY_MENU[]   = {{16, 1}};
static const cue_step_t CUE_KEY_UP[]     = {{8, 1}, {35, 0}, {14, 1}}; // Distinct double-pip
static const cue_step_t CUE_KEY_DOWN[]   = {{14, 1}};                   // Clean single tap
static const cue_step_t CUE_KEY_INPUT[]  = {{22, 1}};
static const cue_step_t CUE_KEY_AUTO[]   = {{9, 1}};
static const cue_step_t CUE_KEY_POWER[]  = {{32, 1}};
static const cue_step_t CUE_LONG_PRESS[] = {{10, 1}, {20, 0}, {10, 1}, {20, 0}, {24, 1}};

static const cue_step_t *volatile g_cue_steps = NULL;
static volatile uint8_t  g_cue_len   = 0;
static volatile uint8_t  g_cue_idx   = 0;
static volatile alarm_id_t g_cue_tid = -1;

// Non-blocking hardware-alarm callback stepping the multi-stage buzzer cue sequencer.
static int64_t cue_timer_cb(alarm_id_t id, void *user_data) {
    (void)id; (void)user_data;
    if (!g_cue_steps || g_cue_idx >= g_cue_len) {
        gpio_put(PIN_BUZZER, 0);
        g_cue_steps = NULL;
        g_cue_tid = -1;
        return 0;
    }
    const cue_step_t *step = &g_cue_steps[g_cue_idx++];
    gpio_put(PIN_BUZZER, step->on ? 1 : 0);
    return (int64_t)step->dur_ms * 1000; // microseconds to next step
}

// Cancel any active buzzer cue sequence and drive GP8 LOW immediately.
static void cue_cancel(void) {
    if (g_cue_tid >= 0) {
        cancel_alarm(g_cue_tid);
        g_cue_tid = -1;
    }
    g_cue_steps = NULL;
    g_cue_len = 0;
    g_cue_idx = 0;
    gpio_put(PIN_BUZZER, 0);
}

// Start playing a distinct tactile/feedback buzzer pattern by audio_cue_t ID.
static void cue_start(audio_cue_t cue) {
    const cue_step_t *steps = NULL;
    uint8_t len = 0;
    switch (cue) {
        case AUDIO_CUE_TICK:       steps = CUE_TICK;       len = 1; break;
        case AUDIO_CUE_BACK:       steps = CUE_BACK;       len = 1; break;
        case AUDIO_CUE_CONFIRM:    steps = CUE_CONFIRM;    len = 3; break;
        case AUDIO_CUE_CHIME:      steps = CUE_CHIME;      len = 3; break;
        case AUDIO_CUE_TIMER_DONE: steps = CUE_TIMER_DONE; len = 3; break;
        case AUDIO_CUE_KEY_MENU:   steps = CUE_KEY_MENU;   len = 1; break;
        case AUDIO_CUE_KEY_UP:     steps = CUE_KEY_UP;     len = 3; break;
        case AUDIO_CUE_KEY_DOWN:   steps = CUE_KEY_DOWN;   len = 1; break;
        case AUDIO_CUE_KEY_INPUT:  steps = CUE_KEY_INPUT;  len = 1; break;
        case AUDIO_CUE_KEY_AUTO:   steps = CUE_KEY_AUTO;   len = 1; break;
        case AUDIO_CUE_KEY_POWER:  steps = CUE_KEY_POWER;  len = 1; break;
        case AUDIO_CUE_LONG_PRESS: steps = CUE_LONG_PRESS; len = 5; break;
        default: return;
    }
    cue_cancel();
    g_cue_steps = steps;
    g_cue_len   = len;
    g_cue_idx   = 1;
    gpio_put(PIN_BUZZER, steps[0].on ? 1 : 0);
    g_cue_tid = add_alarm_in_ms(steps[0].dur_ms, cue_timer_cb, NULL, true);
}

static volatile uint32_t g_gp23_edge_ms = 0;
static volatile uint32_t g_gp23_edges   = 0;

// SRAM-resident GP23 falling-edge ISR for DS3231 1 Hz SQW / battery alarm IRQ.
static void __not_in_flash_func(gp23_irq_cb)(uint gpio, uint32_t events) {
    if (gpio == PIN_RTC_SQW_INT && (events & GPIO_IRQ_EDGE_FALL)) {
        g_gp23_edge_ms = to_ms_since_boot(get_absolute_time());
        g_gp23_edges++;
    }
}

static void sync_ds3231_irq_mode(bool usb_present, const clock_settings_t *cfg,
                                 bool snooze_active, uint8_t snooze_h, uint8_t snooze_m) {
    if (usb_present) {
        (void)ds3231_enable_1hz_sqw();
    } else if (snooze_active) {
        (void)ds3231_arm_battery_alarms(true, snooze_h, snooze_m,
                                        cfg->al2_en != 0, cfg->al2_hour, cfg->al2_min);
    } else {
        (void)ds3231_arm_battery_alarms(cfg->al1_en != 0, cfg->al1_hour, cfg->al1_min,
                                        cfg->al2_en != 0, cfg->al2_hour, cfg->al2_min);
    }
}

static void core1_entry(void) {
    ui_engine_run(&g_shared, g_lock);
}

// Return true if repeat mode (0=DAILY, 1=WEEKDAYS, 2=WEEKENDS, 3=ONCE) matches dow.
static bool alarm_day_matches(uint8_t mode, uint8_t dow) {
    // DS3231 DOW: 1=Sun, 2=Mon .. 6=Fri, 7=Sat
    if (mode == 1) return (dow >= 2 && dow <= 6); // WEEKDAYS
    if (mode == 2) return (dow == 1 || dow == 7); // WEEKENDS
    return true;                                  // DAILY or ONCE
}

static uint8_t calc_dow_ds3231(uint16_t y, uint8_t m, uint8_t d) {
    // Sakamoto algorithm -> DS3231 DOW: 1=Sun, 2=Mon .. 7=Sat
    static const uint8_t t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 1 || m > 12) return 1;
    if (m < 3) y--;
    uint8_t dow0 = (uint8_t)((y + y / 4u - y / 100u + y / 400u + t[m - 1] + d) % 7u);
    return (uint8_t)(dow0 + 1u);
}

static uint8_t day_of_month_from_days(uint16_t days) {
    uint16_t y = 2000u;
    static const uint8_t dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    while (true) {
        bool leap = (y % 4u == 0u && y % 100u != 0u) || (y % 400u == 0u);
        uint16_t yd = leap ? 366u : 365u;
        if (days < yd) {
            for (uint8_t m = 0; m < 12; m++) {
                uint8_t md = (m == 1 && leap) ? 29u : dm[m];
                if (days < md) return (uint8_t)(days + 1u);
                days = (uint16_t)(days - md);
            }
        }
        days = (uint16_t)(days - yd);
        y++;
    }
}

static bool al3_day_matches(const ext_settings_t *ext, uint8_t y00_99, uint8_t m, uint8_t d) {
    if (!ext->al3_en) return false;
    uint16_t today = days_since_2000(y00_99, m, d);
    uint16_t anchor = ext->al3_anchor_day;
    if (today < anchor) return false;
    uint16_t diff = (uint16_t)(today - anchor);
    switch (ext->al3_mode) {
        case AL3_MODE_ALT_DAY:  return (diff % 2u) == 0u;
        case AL3_MODE_WEEKLY:   return (diff % 7u) == 0u;
        case AL3_MODE_ALT_WEEK: return (diff % 14u) == 0u;
        case AL3_MODE_MONTHLY: {
            uint8_t ad = day_of_month_from_days(anchor);
            static const uint8_t dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            uint16_t y_full = (uint16_t)(2000u + y00_99);
            bool leap = (y_full % 4u == 0u && y_full % 100u != 0u) || (y_full % 400u == 0u);
            uint8_t max_d = (m == 2 && leap) ? 29u : dm[(m >= 1 && m <= 12) ? (m - 1) : 0];
            uint8_t target_d = (ad > max_d) ? max_d : ad;
            return (d == target_d);
        }
        default: return false;
    }
}

// Add minutes to (h, m) wrapping modulo 24 hours.
static void add_minutes(uint8_t h, uint8_t m, uint8_t add, uint8_t *oh, uint8_t *om) {
    uint16_t tot = (uint16_t)h * 60u + (uint16_t)m + add;
    tot %= (24u * 60u);
    *oh = (uint8_t)(tot / 60u);
    *om = (uint8_t)(tot % 60u);
}

static uint32_t epoch_from_ymdhms(uint8_t y00, uint8_t mo, uint8_t dy,
                                  uint8_t hh, uint8_t mm, uint8_t ss) {
    uint32_t d = days_since_2000(y00, mo, dy);
    return d * 86400u + (uint32_t)hh * 3600u + (uint32_t)mm * 60u + (uint32_t)ss;
}

// Non-blocking USB CDC Serial CLI: SYNC, STAT, TEST, AL, SYS, EVENT ADD/LIST/DEL.
static void poll_usb_cli(bool stable_usb, ds3231_state_t *rtc,
                         telemetry_store_t *tel) {
    static char line[96];
    static uint8_t pos = 0;

    int ch = getchar_timeout_us(0);
    while (ch != PICO_ERROR_TIMEOUT) {
        if (ch == '\r' || ch == '\n') {
            if (pos > 0) {
                line[pos] = '\0';
                if (strncmp(line, "SYNC ", 5) == 0 && pos >= 24) {
                    int yr = 0, mo = 0, dy = 0, hh = 0, mm = 0, ss = 0;
                    if (sscanf(line + 5, "%d-%d-%d %d:%d:%d",
                               &yr, &mo, &dy, &hh, &mm, &ss) == 6 &&
                        yr >= 2000 && yr <= 2099 && mo >= 1 && mo <= 12 &&
                        dy >= 1 && dy <= 31 && hh >= 0 && hh <= 23 &&
                        mm >= 0 && mm <= 59 && ss >= 0 && ss <= 59) {
                        ds3231_state_t live_rtc = *rtc;
                        bool live_ok = ds3231_read_state(&live_rtc);
                        uint32_t new_ep = epoch_from_ymdhms((uint8_t)(yr - 2000), (uint8_t)mo,
                                                            (uint8_t)dy, (uint8_t)hh, (uint8_t)mm, (uint8_t)ss);
                        uint32_t rtc_ep = epoch_from_ymdhms(live_rtc.year, live_rtc.month, live_rtc.date,
                                                            live_rtc.hour, live_rtc.min, live_rtc.sec);
                        bool trimmed = false;
                        if (live_ok && !live_rtc.osf &&
                            tel->last_sync_epoch_s > 0 && new_ep > tel->last_sync_epoch_s) {
                            uint32_t elapsed_s = new_ep - tel->last_sync_epoch_s;
                            if (elapsed_s >= 7u * 86400u) {
                                int64_t diff_s = (int64_t)rtc_ep - (int64_t)new_ep;
                                int64_t delta_lsb = (diff_s * 10000000LL) / (int64_t)elapsed_s;
                                if (delta_lsb > 5) delta_lsb = 5;
                                if (delta_lsb < -5) delta_lsb = -5;
                                int8_t cur_ag = 0;
                                if (delta_lsb != 0 && ds3231_read_aging(&cur_ag)) {
                                    int16_t next_ag = (int16_t)cur_ag + (int16_t)delta_lsb;
                                    if (next_ag > 127) next_ag = 127;
                                    if (next_ag < -128) next_ag = -128;
                                    trimmed = ds3231_write_aging((int8_t)next_ag);
                                }
                            }
                        }
                        uint8_t y00 = (uint8_t)(yr - 2000);
                        uint8_t dow = calc_dow_ds3231((uint16_t)yr, (uint8_t)mo, (uint8_t)dy);
                        bool ok1 = ds3231_set_date(y00, (uint8_t)mo, (uint8_t)dy, dow);
                        bool ok2 = ds3231_set_time((uint8_t)hh, (uint8_t)mm, (uint8_t)ss);
                        if (ok1 && ok2) {
                            rtc->year = y00; rtc->month = (uint8_t)mo; rtc->date = (uint8_t)dy;
                            rtc->day = dow; rtc->hour = (uint8_t)hh; rtc->min = (uint8_t)mm;
                            rtc->sec = (uint8_t)ss; rtc->osf = false;
                            uint32_t irq = spin_lock_blocking(g_lock);
                            g_shared.snap.sec     = (uint8_t)ss;
                            g_shared.snap.min     = (uint8_t)mm;
                            g_shared.snap.hour    = (uint8_t)hh;
                            g_shared.snap.day     = dow;
                            g_shared.snap.date    = (uint8_t)dy;
                            g_shared.snap.month   = (uint8_t)mo;
                            g_shared.snap.year    = y00;
                            g_shared.snap.rtc_osf = false;
                            g_shared.snap.rtc_ok  = true;
                            spin_unlock(g_lock, irq);
                            tel->last_sync_epoch_s = new_ep;
                            (void)telemetry_save(tel);
                            printf("%s\n", trimmed ? "OK SYNC DRIFT TRIMMED" : "OK SYNC");
                        } else {
                            printf("ERR I2C\n");
                        }
                    } else {
                        printf("ERR FMT\n");
                    }
                } else if (strcmp(line, "STAT") == 0) {
                    uint32_t irq = spin_lock_blocking(g_lock);
                    int16_t q2 = g_shared.snap.temp_c_q2;
                    uint8_t smart = (uint8_t)EXT_GET_SMART(g_shared.snap.ext);
                    bool sqw_lck = g_shared.snap.sqw_locked;
                    clock_settings_t cfg_snap = g_shared.snap.settings;
                    spin_unlock(g_lock, irq);

                    bool neg = (q2 < 0);
                    int16_t aq = neg ? (int16_t)(-q2) : q2;
                    uint8_t hw_brt;
                    if (!stable_usb) {
                        hw_brt = APP_BAT_FIXED_BRIGHTNESS;
                    } else if (cfg_snap.brightness > 0) {
                        hw_brt = (uint8_t)(cfg_snap.brightness - 1u);
                    } else if (!smart) {
                        hw_brt = APP_AUTO_BRT_DAY;
                    } else {
                        uint16_t hm = (uint16_t)rtc->hour * 60u + rtc->min;
                        if (hm >= 23u * 60u || hm < 6u * 60u + 30u) hw_brt = APP_AUTO_BRT_NIGHT;
                        else if (hm < 9u * 60u)                      hw_brt = APP_AUTO_BRT_DAWN;
                        else if (hm < 19u * 60u + 30u)               hw_brt = APP_AUTO_BRT_DAY;
                        else                                         hw_brt = APP_AUTO_BRT_EVENING;
                    }
                    printf("TIME=20%02u-%02u-%02u %02u:%02u:%02u TEMP=%s%d.%dC USB=%u SQW=%u OSF=%u BRT=%u(HW=%u) AL1=%u(%02u:%02u) AL2=%u(%02u:%02u) WD=%u\n",
                           rtc->year, rtc->month, rtc->date, rtc->hour, rtc->min, rtc->sec,
                           neg ? "-" : "", aq / 4, ((aq % 4) * 25 + 5) / 10,
                           stable_usb ? 1u : 0u, sqw_lck ? 1u : 0u,
                           rtc->osf ? 1u : 0u,
                           cfg_snap.brightness, hw_brt,
                           cfg_snap.al1_en, cfg_snap.al1_hour, cfg_snap.al1_min,
                           cfg_snap.al2_en, cfg_snap.al2_hour, cfg_snap.al2_min,
                           watchdog_caused_reboot() ? 1u : 0u);
                } else if (strncmp(line, "AL ", 3) == 0) {
                    int id = 0, hh = 0, mm = 0, en = 1;
                    int n = sscanf(line + 3, "%d %d:%d %d", &id, &hh, &mm, &en);
                    if ((n == 3 || n == 4) && (id == 1 || id == 2) &&
                        hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59 && (en == 0 || en == 1)) {
                        uint32_t irq = spin_lock_blocking(g_lock);
                        if (id == 1) {
                            g_shared.snap.settings.al1_en = (uint8_t)en;
                            g_shared.snap.settings.al1_hour = (uint8_t)hh;
                            g_shared.snap.settings.al1_min = (uint8_t)mm;
                            g_shared.snap.settings.al1_mode = 0; // DAILY
                        } else {
                            g_shared.snap.settings.al2_en = (uint8_t)en;
                            g_shared.snap.settings.al2_hour = (uint8_t)hh;
                            g_shared.snap.settings.al2_min = (uint8_t)mm;
                            g_shared.snap.settings.al2_mode = 0; // DAILY
                        }
                        clock_settings_t copy = g_shared.snap.settings;
                        spin_unlock(g_lock, irq);
                        bool ok = settings_save_eeprom(&copy);
                        if (!stable_usb) sync_ds3231_irq_mode(false, &copy, false, 0, 0);
                        printf("%s AL%d=%d(%02d:%02d)\n", ok ? "OK" : "ERR I2C", id, en, hh, mm);
                    } else {
                        printf("ERR FMT (AL 1|2 HH:MM [0|1])\n");
                    }
                } else if (strncmp(line, "SYS ", 4) == 0) {
                    unsigned cpu = 0, rp = 0, rum = 0, rtm = 0, dp = 0, dug = 0, dtg = 0, dn = 0, up = 0, gpu = 0;
                    int n = sscanf(line + 4, "%u %u %u %u %u %u %u %u %u %u",
                                   &cpu, &rp, &rum, &rtm, &dp, &dug, &dtg, &dn, &up, &gpu);
                    if (n == 9 || n == 10) {
                        uint32_t irq = spin_lock_blocking(g_lock);
                        g_shared.snap.sys.cpu_pct       = (cpu > 100u) ? 100u : (uint8_t)cpu;
                        g_shared.snap.sys.gpu_pct       = (n == 10) ? ((gpu > 100u) ? 100u : (uint8_t)gpu) : 0u;
                        g_shared.snap.sys.ram_pct       = (rp  > 100u) ? 100u : (uint8_t)rp;
                        g_shared.snap.sys.ram_used_mb   = (uint32_t)rum;
                        g_shared.snap.sys.ram_total_mb  = (uint32_t)rtm;
                        g_shared.snap.sys.disk_pct      = (dp  > 100u) ? 100u : (uint8_t)dp;
                        g_shared.snap.sys.disk_used_gb  = (uint32_t)dug;
                        g_shared.snap.sys.disk_total_gb = (uint32_t)dtg;
                        g_shared.snap.sys.down_kbps     = (uint32_t)dn;
                        g_shared.snap.sys.up_kbps       = (uint32_t)up;
                        g_shared.snap.sys.last_ms       = to_ms_since_boot(get_absolute_time());
                        spin_unlock(g_lock, irq);
                        printf("OK SYS\n");
                    } else {
                        printf("ERR SYS FMT\n");
                    }
                } else if (strcmp(line, "TEST") == 0) {
                    uint32_t irq = spin_lock_blocking(g_lock);
                    g_shared.snap.boot_eng_mode = true;
                    spin_unlock(g_lock, irq);
                    printf("OK TEST\n");
                } else if (strcmp(line, "EVENT LIST") == 0) {
                    for (uint8_t i = 0; i < MAX_SPECIAL_EVENTS; i++) {
                        special_event_t ev = {0};
                        if (event_load(i, &ev)) {
                            printf("[%u] %02u-%02u SHOW=%u %s\n", i, ev.month, ev.day, ev.show_id, ev.label);
                        }
                    }
                    printf("OK LIST\n");
                } else if (strncmp(line, "EVENT DEL ", 10) == 0) {
                    int idx = atoi(line + 10);
                    if (idx >= 0 && idx < (int)MAX_SPECIAL_EVENTS) {
                        printf("%s\n", event_delete((uint8_t)idx) ? "OK DEL" : "ERR I2C");
                    } else {
                        printf("ERR IDX\n");
                    }
                } else if (strncmp(line, "EVENT ADD ", 10) == 0) {
                    int mo = 0, dy = 0, sh = 0;
                    char lbl[16] = {0};
                    if (sscanf(line + 10, "%d-%d %d %15[^\r\n]", &mo, &dy, &sh, lbl) == 4 &&
                        mo >= 1 && mo <= 12 && dy >= 1 && dy <= 31 && sh >= 0 && sh < 43) {
                        uint8_t slot = MAX_SPECIAL_EVENTS;
                        for (uint8_t i = 0; i < MAX_SPECIAL_EVENTS; i++) {
                            special_event_t tmp = {0};
                            if (!event_load(i, &tmp)) { slot = i; break; }
                        }
                        if (slot < MAX_SPECIAL_EVENTS) {
                            special_event_t ev = {0};
                            ev.month = (uint8_t)mo;
                            ev.day = (uint8_t)dy;
                            ev.show_id = (uint8_t)sh;
                            memcpy(ev.label, lbl, 15);
                            ev.label[15] = '\0';
                            printf("%s\n", event_save(slot, &ev) ? "OK ADD" : "ERR I2C");
                        } else {
                            printf("ERR FULL\n");
                        }
                    } else {
                        printf("ERR FMT\n");
                    }
                } else {
                    printf("ERR CMD (SYNC/STAT/TEST/AL/SYS/EVENT)\n");
                }
                pos = 0;
            }
        } else if (pos < sizeof(line) - 1u) {
            line[pos++] = (char)ch;
        }
        ch = getchar_timeout_us(0);
    }
}

// Core 0 entry point: hardware init, Core 1 launch, and main supervisory loop.
int main(void) {
    // 1. Safe output states first (GP7/GP8 LOW)
    power_mgr_init();
    keypad_adc_init();
    stdio_init_all();

    rtc_i2c_init();
    // Pin clk_peri to 48 MHz PLL_USB so SPI0 stays at steady 8.0 MHz across 48<->125 MHz sysclk switches
    clock_configure_undivided(clk_peri, 0,
                              CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB,
                              USB_CLK_HZ);

    // 2. Boot POST & initial state
    g_shared.snap.usb_present   = power_mgr_usb_present();
    g_shared.snap.boot_eng_mode = power_mgr_diag_strap_active();
    g_shared.snap.adc_key1_raw  = 4095u;
    g_shared.snap.adc_key2_raw  = 4095u;
    (void)settings_load_eeprom(&g_shared.snap.settings);
    (void)settings_load_ext(&g_shared.snap.ext);
    (void)settings_load_scores(&g_shared.snap.scores);
    telemetry_store_t tel = {0};
    (void)telemetry_load(&tel);
    g_shared.snap.last_outage_min = tel.last_outage_min;
    g_shared.snap.cum_bat_min     = tel.cum_bat_min;

    ds3231_state_t rtc = {0};
    if (!ds3231_read_state(&rtc)) {
        rtc_i2c_recover();
        (void)ds3231_read_state(&rtc);
    }
    g_shared.snap.sec       = rtc.sec;
    g_shared.snap.min       = rtc.min;
    g_shared.snap.hour      = rtc.hour;
    g_shared.snap.day       = rtc.day;
    g_shared.snap.date      = rtc.date;
    g_shared.snap.month     = rtc.month;
    g_shared.snap.year      = rtc.year;
    int16_t init_cal_q2 = (int16_t)(rtc.temp_c_q2 + (int16_t)g_shared.snap.ext.temp_offset_q2);
    g_shared.snap.temp_c_q2   = init_cal_q2;
    g_shared.snap.temp_hi_q2  = init_cal_q2;
    g_shared.snap.temp_lo_q2  = init_cal_q2;
    g_shared.snap.mcu_temp_q2 = keypad_adc_read_mcu_temp_q2();
    g_shared.snap.temp_trend  = 0;
    g_shared.snap.rtc_osf   = rtc.osf;
    g_shared.snap.rtc_ok    = (rtc.month >= 1 && rtc.month <= 12);

    printf("[POST] WD=%u | RTC=%u OSF=%u | USB=%u | ENG=%u\n",
           watchdog_caused_reboot() ? 1u : 0u,
           g_shared.snap.rtc_ok ? 1u : 0u,
           g_shared.snap.rtc_osf ? 1u : 0u,
           g_shared.snap.usb_present ? 1u : 0u,
           g_shared.snap.boot_eng_mode ? 1u : 0u);

    // 3. Register GP23 falling-edge IRQ (1 Hz SQW on USB / hardware alarm INT on battery)
    sync_ds3231_irq_mode(g_shared.snap.usb_present, &g_shared.snap.settings, false, 0, 0);
    gpio_set_irq_enabled_with_callback(PIN_RTC_SQW_INT, GPIO_IRQ_EDGE_FALL, true, &gp23_irq_cb);

    // 4. Launch Core 1 (UI + SPI0)
    int lock_num = spin_lock_claim_unused(true);
    g_lock = spin_lock_init((uint)lock_num);
    multicore_launch_core1(core1_entry);

    // 4. Enable hardware watchdog (fed only when Core 1 heartbeat advances or bus yielded)
    watchdog_enable(WATCHDOG_TIMEOUT_MS, true);

    uint32_t last_c1_hb = 0;
    uint32_t last_edges = g_gp23_edges;
    uint32_t next_rtc_ms = 0;
    uint32_t next_keepalive_ms = 0;
    uint32_t gp7_off_ms = 0;
    bool gp7_active = false;
    bool keepalive_armed = false;

    bool stable_usb = g_shared.snap.usb_present;
    bool cand_usb = stable_usb;
    uint8_t usb_cnt = 0;
    uint8_t i2c_err_cnt = 0;

    uint8_t last_trig_min = rtc.min;
    uint8_t last_chime_hr = 0xFF;
    bool snooze_active = false;
    uint8_t snooze_h = 0, snooze_m = 0;
    uint8_t snooze_alarm_id = 0;
    uint32_t alarm_start_ms = 0;
    uint32_t next_gentle_ms = 0;
    bool on_outage = false;
    uint32_t outage_start_ms = 0;
    uint16_t outage_committed_min = 0;
    uint32_t next_tel_commit_ms = 0;
    uint32_t usb_resume_ms = to_ms_since_boot(get_absolute_time());
    uint8_t  last_temp_day = rtc.date;

    // M1.1: Arm IP5306 keep-alive, 48 MHz clock, and outage telemetry if booting on battery
    uint32_t boot_ms = to_ms_since_boot(get_absolute_time());
    if (!stable_usb) {
        (void)set_sys_clock_khz(48000, false);
        (void)i2c_set_baudrate(RTC_I2C_PORT, RTC_I2C_BAUD_HZ);
        on_outage = true;
        outage_start_ms = boot_ms;
        outage_committed_min = 0;
        next_tel_commit_ms = boot_ms + (30u * 60000u);
        gpio_put(PIN_IP5306_KEY, 1);
        gp7_off_ms = boot_ms + IP5306_KEY_PULSE_MS;
        gp7_active = true;
        next_keepalive_ms = boot_ms + IP5306_KEEPALIVE_MS;
        keepalive_armed = true;
    }

    while (true) {
        uint32_t now_ms = to_ms_since_boot(get_absolute_time());

        // M1.2: Core 0 bus-yield handshake during Core 1's hw_selftest_run()
        uint32_t irq = spin_lock_blocking(g_lock);
        bool req_yield = g_shared.core1_req_bus_yield;
        spin_unlock(g_lock, irq);

        if (req_yield) {
            gpio_put(PIN_IP5306_KEY, 0);
            cue_cancel();
            gp7_active = false;
            irq = spin_lock_blocking(g_lock);
            g_shared.core0_bus_yielded = true;
            spin_unlock(g_lock, irq);
            watchdog_update();
            sleep_ms(stable_usb ? 10 : 20);
            continue;
        } else {
            irq = spin_lock_blocking(g_lock);
            g_shared.core0_bus_yielded = false;
            spin_unlock(g_lock, irq);
        }

        // Non-blocking pulse off timer (GP7)
        if (gp7_active && (int32_t)(now_ms - gp7_off_ms) >= 0) {
            gpio_put(PIN_IP5306_KEY, 0);
            gp7_active = false;
        }

        // Core 0 owns ADC0/ADC2 keypad sampling (publish raw values to Core 1)
        uint16_t k1_raw = keypad_adc_read_raw(KEY1_ADC_CH);
        uint16_t k2_raw = keypad_adc_read_raw(KEY2_ADC_CH);
        irq = spin_lock_blocking(g_lock);
        g_shared.snap.adc_key1_raw = k1_raw;
        g_shared.snap.adc_key2_raw = k2_raw;
        spin_unlock(g_lock, irq);

        // Debounce GP22 USB 5V sense (~30 ms)
        bool cur_usb = power_mgr_usb_present();
        if (cur_usb != stable_usb) {
            if (cur_usb == cand_usb && ++usb_cnt >= 3) {
                stable_usb = cur_usb;
                usb_cnt = 0;
                irq = spin_lock_blocking(g_lock);
                g_shared.snap.usb_present = stable_usb;
                clock_settings_t cfg_copy = g_shared.snap.settings;
                spin_unlock(g_lock, irq);

                if (!stable_usb) {
                    (void)set_sys_clock_khz(48000, false); // Lower sysclk on battery backup
                    (void)i2c_set_baudrate(RTC_I2C_PORT, RTC_I2C_BAUD_HZ);
                    on_outage = true;
                    outage_start_ms = now_ms;
                    outage_committed_min = 0;
                    next_tel_commit_ms = now_ms + (30u * 60000u);
                    gpio_put(PIN_IP5306_KEY, 1);
                    gp7_off_ms = now_ms + IP5306_KEY_PULSE_MS;
                    gp7_active = true;
                    next_keepalive_ms = now_ms + IP5306_KEEPALIVE_MS;
                    keepalive_armed = true;
                } else {
                    (void)set_sys_clock_khz(125000, false); // Restore full 125 MHz on USB
                    (void)i2c_set_baudrate(RTC_I2C_PORT, RTC_I2C_BAUD_HZ);
                    if (on_outage) {
                        uint16_t mins = (uint16_t)((now_ms - outage_start_ms) / 60000u);
                        uint16_t delta = (mins > outage_committed_min) ? (uint16_t)(mins - outage_committed_min) : 0u;
                        if (mins > 0 || tel.last_outage_min == 0) {
                            tel.last_outage_min = mins;
                        }
                        tel.cum_bat_min = (uint16_t)(tel.cum_bat_min + delta);
                        (void)telemetry_save(&tel);
                        irq = spin_lock_blocking(g_lock);
                        g_shared.snap.last_outage_min = tel.last_outage_min;
                        g_shared.snap.cum_bat_min     = tel.cum_bat_min;
                        spin_unlock(g_lock, irq);
                        on_outage = false;
                    }
                    usb_resume_ms = now_ms;
                    keepalive_armed = false;
                    next_rtc_ms = now_ms;
                }
                sync_ds3231_irq_mode(stable_usb, &cfg_copy,
                                     snooze_active, snooze_h, snooze_m);
            } else if (cur_usb != cand_usb) {
                cand_usb = cur_usb;
                usb_cnt = 1;
            }
        } else {
            usb_cnt = 0;
        }

        // Periodic IP5306 keep-alive ONLY when USB is absent
        if (!stable_usb && keepalive_armed &&
            (int32_t)(now_ms - next_keepalive_ms) >= 0) {
            gpio_put(PIN_IP5306_KEY, 1);
            gp7_off_ms = now_ms + IP5306_KEY_PULSE_MS;
            gp7_active = true;
            next_keepalive_ms = now_ms + IP5306_KEEPALIVE_MS;
        }

        // Wear-safe telemetry commit every 30 min during extended blackouts
        if (!stable_usb && on_outage && (int32_t)(now_ms - next_tel_commit_ms) >= 0) {
            next_tel_commit_ms = now_ms + (30u * 60000u);
            uint16_t mins = (uint16_t)((now_ms - outage_start_ms) / 60000u);
            uint16_t delta = (mins > outage_committed_min) ? (uint16_t)(mins - outage_committed_min) : 0u;
            tel.last_outage_min = mins;
            tel.cum_bat_min = (uint16_t)(tel.cum_bat_min + delta);
            outage_committed_min = mins;
            (void)telemetry_save(&tel);
            irq = spin_lock_blocking(g_lock);
            g_shared.snap.last_outage_min = tel.last_outage_min;
            g_shared.snap.cum_bat_min     = tel.cum_bat_min;
            spin_unlock(g_lock, irq);
        }

        // Reset cumulative battery runtime after 6 continuous hours on USB
        if (stable_usb && tel.cum_bat_min > 0 &&
            (uint32_t)(now_ms - usb_resume_ms) >= (6u * 3600000u)) {
            tel.cum_bat_min = 0;
            (void)telemetry_save(&tel);
            irq = spin_lock_blocking(g_lock);
            g_shared.snap.cum_bat_min = 0;
            spin_unlock(g_lock, irq);
        }

        // Dual-mode DS3231 read policy (M2.3):
        // - USB: read immediately on GP23 1 Hz SQW edge (1.5 s fallback to 200 ms poll)
        // - Battery: IRQ-driven alarm wake + 5 s sync (no 200 ms I2C polling)
        uint32_t cur_edges = g_gp23_edges;
        uint32_t edge_ms = g_gp23_edge_ms;
        int32_t edge_age = (int32_t)(now_ms - edge_ms);
        if (edge_age < 0) edge_age = 0;
        bool edge_fired = (cur_edges != last_edges);
        bool sqw_alive = stable_usb && ((uint32_t)edge_age <= 1500u);
        bool should_read_rtc = edge_fired || (int32_t)(now_ms - next_rtc_ms) >= 0;

        if (should_read_rtc) {
            if (edge_fired) {
                last_edges = cur_edges;
                if (!stable_usb) {
                    uint8_t fired_mask = 0;
                    (void)ds3231_clear_alarm_flags(&fired_mask);
                }
            }
            next_rtc_ms = now_ms + (stable_usb ? (sqw_alive ? 1500u : 200u) : 5000u);
            if (ds3231_read_state(&rtc)) {
                int16_t mcu_q2 = keypad_adc_read_mcu_temp_q2();
                i2c_err_cnt = 0;
                bool save_once_disable = false;
                clock_settings_t once_cfg;

                irq = spin_lock_blocking(g_lock);
                bool rtc_recovered = !g_shared.snap.rtc_ok;
                clock_settings_t reinit_cfg = g_shared.snap.settings;
                g_shared.snap.mcu_temp_q2 = mcu_q2;
                g_shared.snap.sec         = rtc.sec;
                g_shared.snap.min         = rtc.min;
                g_shared.snap.hour        = rtc.hour;
                g_shared.snap.day         = rtc.day;
                g_shared.snap.date        = rtc.date;
                g_shared.snap.month       = rtc.month;
                g_shared.snap.year        = rtc.year;
                int16_t cal_q2 = (int16_t)(rtc.temp_c_q2 + (int16_t)g_shared.snap.ext.temp_offset_q2);
                g_shared.snap.temp_c_q2   = cal_q2;
                if (rtc.date != last_temp_day) {
                    last_temp_day = rtc.date;
                    g_shared.snap.temp_hi_q2 = cal_q2;
                    g_shared.snap.temp_lo_q2 = cal_q2;
                } else {
                    if (cal_q2 > g_shared.snap.temp_hi_q2) g_shared.snap.temp_hi_q2 = cal_q2;
                    if (cal_q2 < g_shared.snap.temp_lo_q2) g_shared.snap.temp_lo_q2 = cal_q2;
                }
                g_shared.snap.rtc_osf     = rtc.osf;
                g_shared.snap.rtc_ok      = true;
                g_shared.snap.sqw_edge_ms = edge_ms;
                g_shared.snap.sqw_locked  = sqw_alive;

                // Update snooze remaining minutes
                if (snooze_active) {
                    int32_t cur_m = (int32_t)rtc.hour * 60 + rtc.min;
                    int32_t snz_m = (int32_t)snooze_h * 60 + snooze_m;
                    int32_t diff  = (snz_m - cur_m + 1440) % 1440;
                    g_shared.snap.snooze_rem_min = (uint8_t)((diff > 60) ? 0 : diff);
                } else {
                    g_shared.snap.snooze_rem_min = 0;
                }

                // Check Alarms & Snooze on minute boundary
                if (rtc.min != last_trig_min) {
                    last_trig_min = rtc.min;
                    bool al1_hit = g_shared.snap.settings.al1_en &&
                                   rtc.hour == g_shared.snap.settings.al1_hour &&
                                   rtc.min == g_shared.snap.settings.al1_min &&
                                   alarm_day_matches(g_shared.snap.settings.al1_mode, rtc.day);
                    bool al2_hit = g_shared.snap.settings.al2_en &&
                                   rtc.hour == g_shared.snap.settings.al2_hour &&
                                   rtc.min == g_shared.snap.settings.al2_min &&
                                   alarm_day_matches(g_shared.snap.settings.al2_mode, rtc.day);

                    if (al1_hit && g_shared.snap.settings.al1_mode == 3) {
                        g_shared.snap.settings.al1_en = 0;
                        once_cfg = g_shared.snap.settings;
                        save_once_disable = true;
                    }
                    if (al2_hit && g_shared.snap.settings.al2_mode == 3) {
                        g_shared.snap.settings.al2_en = 0;
                        once_cfg = g_shared.snap.settings;
                        save_once_disable = true;
                    }

                    if (al1_hit || al2_hit) {
                        g_shared.snap.alarm_ringing = al1_hit ? 1u : 2u;
                        alarm_start_ms = now_ms;
                        snooze_active = false;
                        snooze_alarm_id = 0;
                        g_shared.snap.snooze_alarm_id = 0;
                        g_shared.snap.snooze_rem_min = 0;
                    } else if (snooze_active &&
                               rtc.hour == snooze_h && rtc.min == snooze_m) {
                        g_shared.snap.alarm_ringing = snooze_alarm_id ? snooze_alarm_id : 1u;
                        alarm_start_ms = now_ms;
                        snooze_active = false;
                        snooze_alarm_id = 0;
                        g_shared.snap.snooze_alarm_id = 0;
                        g_shared.snap.snooze_rem_min = 0;
                    } else if (g_shared.snap.alarm_ringing == 0 &&
                               g_shared.snap.ext.al3_en &&
                               rtc.hour == g_shared.snap.ext.al3_hour &&
                               rtc.min == g_shared.snap.ext.al3_min &&
                               al3_day_matches(&g_shared.snap.ext, rtc.year, rtc.month, rtc.date)) {
                        g_shared.snap.alarm_ringing = 3;
                        alarm_start_ms = now_ms;
                        next_gentle_ms = now_ms;
                    }
                }

                // Daytime hourly chime (twin-pip)
                if (g_shared.snap.settings.chime_en && stable_usb &&
                    rtc.min == 0 && rtc.sec < 2 && rtc.hour != last_chime_hr &&
                    rtc.hour >= APP_CHIME_START_HOUR && rtc.hour <= APP_CHIME_END_HOUR &&
                    g_shared.snap.alarm_ringing == 0) {
                    last_chime_hr = rtc.hour;
                    g_shared.pending_cue = AUDIO_CUE_CHIME;
                }
                spin_unlock(g_lock, irq);

                if (save_once_disable) {
                    (void)settings_save_eeprom(&once_cfg);
                    if (!stable_usb) {
                        sync_ds3231_irq_mode(false, &once_cfg, snooze_active, snooze_h, snooze_m);
                    }
                } else if (rtc_recovered) {
                    sync_ds3231_irq_mode(stable_usb, &reinit_cfg, snooze_active, snooze_h, snooze_m);
                }
            } else {
                if (++i2c_err_cnt >= 3) {
                    irq = spin_lock_blocking(g_lock);
                    g_shared.snap.rtc_ok = false;
                    spin_unlock(g_lock, irq);
                    rtc_i2c_recover();
                    i2c_err_cnt = 0;
                }
            }
        }

        // M1.4: Drain all queued commands from Core 1 ring buffer
        while (true) {
            core_cmd_msg_t msg = {0};
            bool has_cmd = false;
            irq = spin_lock_blocking(g_lock);
            if (g_shared.cmd_head != g_shared.cmd_tail) {
                msg = g_shared.cmd_q[g_shared.cmd_tail];
                g_shared.cmd_tail = (uint8_t)((g_shared.cmd_tail + 1u) % CORE_CMD_QUEUE_SIZE);
                has_cmd = true;
            }
            spin_unlock(g_lock, irq);
            if (!has_cmd) break;

            switch (msg.cmd) {
                case CORE_CMD_SET_TIME:
                    (void)ds3231_set_time(msg.p1, msg.p2, 0);
                    tel.last_sync_epoch_s = 0;
                    (void)telemetry_save(&tel);
                    next_rtc_ms = now_ms;
                    break;
                case CORE_CMD_SET_DATE: {
                    uint8_t dow = calc_dow_ds3231((uint16_t)(2000u + msg.p1), msg.p2, msg.p3);
                    (void)ds3231_set_date(msg.p1, msg.p2, msg.p3, dow);
                    tel.last_sync_epoch_s = 0;
                    (void)telemetry_save(&tel);
                    next_rtc_ms = now_ms;
                    break;
                }
                case CORE_CMD_SAVE_SETTINGS:
                    irq = spin_lock_blocking(g_lock);
                    g_shared.snap.settings = msg.settings;
                    spin_unlock(g_lock, irq);
                    (void)settings_save_eeprom(&msg.settings);
                    if (!stable_usb) {
                        sync_ds3231_irq_mode(false, &msg.settings, snooze_active, snooze_h, snooze_m);
                    }
                    break;
                case CORE_CMD_SAVE_EXT:
                    irq = spin_lock_blocking(g_lock);
                    g_shared.snap.ext = msg.ext;
                    spin_unlock(g_lock, irq);
                    (void)settings_save_ext(&msg.ext);
                    break;
                case CORE_CMD_SAVE_SCORES:
                    irq = spin_lock_blocking(g_lock);
                    g_shared.snap.scores = msg.scores;
                    spin_unlock(g_lock, irq);
                    (void)settings_save_scores(&msg.scores);
                    break;
                case CORE_CMD_RESET: {
                    uint8_t mask = msg.p1;
                    clock_settings_t def_cfg;
                    ext_settings_t   def_ext;
                    settings_load_defaults(&def_cfg);
                    settings_load_ext_defaults(&def_ext);

                    irq = spin_lock_blocking(g_lock);
                    clock_settings_t cur_cfg = g_shared.snap.settings;
                    ext_settings_t   cur_ext = g_shared.snap.ext;
                    game_scores_t    cur_sc  = g_shared.snap.scores;
                    spin_unlock(g_lock, irq);

                    bool save_cfg = false, save_ext = false, save_sc = false;
                    if (mask & RESET_MASK_SETTINGS) {
                        cur_cfg.fmt_24h    = def_cfg.fmt_24h;
                        cur_cfg.brightness = def_cfg.brightness;
                        cur_cfg.sound_en   = def_cfg.sound_en;
                        cur_cfg.chime_en   = def_cfg.chime_en;
                        cur_ext.temp_offset_q2 = def_ext.temp_offset_q2;
                        cur_ext.desk_lock      = def_ext.desk_lock;
                        cur_ext.clock_face     = def_ext.clock_face;
                        cur_ext.smart_mode     = def_ext.smart_mode;
                        cur_ext.anim_cfg       = def_ext.anim_cfg;
                        save_cfg = true;
                        save_ext = true;
                    }
                    if (mask & RESET_MASK_ALARMS) {
                        cur_cfg.al1_en   = 0; cur_cfg.al1_hour = 7; cur_cfg.al1_min = 0; cur_cfg.al1_mode = 0;
                        cur_cfg.al2_en   = 0; cur_cfg.al2_hour = 8; cur_cfg.al2_min = 0; cur_cfg.al2_mode = 0;
                        cur_ext.al3_en   = 0; cur_ext.al3_hour = 8; cur_ext.al3_min = 0;
                        cur_ext.al3_mode = AL3_MODE_WEEKLY; cur_ext.al3_gentle = 1; cur_ext.al3_anchor_day = 0;
                        save_cfg = true;
                        save_ext = true;
                    }
                    if (mask & RESET_MASK_SCORES) {
                        cur_cfg.snake_hi = 0;
                        memset(&cur_sc, 0, sizeof(cur_sc));
                        save_cfg = true;
                        save_sc  = true;
                    }
                    if (mask & RESET_MASK_TELEMETRY) {
                        tel.last_outage_min = 0;
                        tel.cum_bat_min     = 0;
                        (void)telemetry_save(&tel);
                        irq = spin_lock_blocking(g_lock);
                        g_shared.snap.last_outage_min = 0;
                        g_shared.snap.cum_bat_min     = 0;
                        spin_unlock(g_lock, irq);
                    }
                    if (mask & RESET_MASK_EVENTS) {
                        for (uint8_t i = 0; i < MAX_SPECIAL_EVENTS; i++) {
                            (void)event_delete(i);
                        }
                    }
                    if (save_cfg) {
                        irq = spin_lock_blocking(g_lock);
                        g_shared.snap.settings = cur_cfg;
                        spin_unlock(g_lock, irq);
                        (void)settings_save_eeprom(&cur_cfg);
                        if (!stable_usb) sync_ds3231_irq_mode(false, &cur_cfg, false, 0, 0);
                    }
                    if (save_ext) {
                        irq = spin_lock_blocking(g_lock);
                        g_shared.snap.ext = cur_ext;
                        spin_unlock(g_lock, irq);
                        (void)settings_save_ext(&cur_ext);
                    }
                    if (save_sc) {
                        irq = spin_lock_blocking(g_lock);
                        g_shared.snap.scores = cur_sc;
                        spin_unlock(g_lock, irq);
                        (void)settings_save_scores(&cur_sc);
                    }
                    break;
                }
                case CORE_CMD_STOP_ALARM: {
                    irq = spin_lock_blocking(g_lock);
                    g_shared.snap.alarm_ringing = 0;
                    g_shared.snap.snooze_alarm_id = 0;
                    g_shared.snap.snooze_rem_min = 0;
                    clock_settings_t cfg_copy = g_shared.snap.settings;
                    spin_unlock(g_lock, irq);
                    snooze_active = false;
                    snooze_alarm_id = 0;
                    cue_cancel();
                    if (!stable_usb) {
                        sync_ds3231_irq_mode(false, &cfg_copy, false, 0, 0);
                    }
                    break;
                }
                case CORE_CMD_SNOOZE_ALARM: {
                    irq = spin_lock_blocking(g_lock);
                    snooze_alarm_id = g_shared.snap.alarm_ringing ? g_shared.snap.alarm_ringing : 1u;
                    g_shared.snap.alarm_ringing = 0;
                    g_shared.snap.snooze_alarm_id = snooze_alarm_id;
                    g_shared.snap.snooze_rem_min = SNOOZE_MIN;
                    add_minutes(g_shared.snap.hour, g_shared.snap.min, SNOOZE_MIN, &snooze_h, &snooze_m);
                    clock_settings_t cfg_copy = g_shared.snap.settings;
                    spin_unlock(g_lock, irq);
                    snooze_active = true;
                    cue_cancel();
                    if (!stable_usb) {
                        sync_ds3231_irq_mode(false, &cfg_copy, true, snooze_h, snooze_m);
                    }
                    break;
                }
                case CORE_CMD_REBOOT:
                    stdio_flush();
                    sleep_ms(40);
                    watchdog_reboot(0, 0, 0);
                    while (true) { tight_loop_contents(); }
                    break;
                default:
                    break;
            }
        }

        // Consume dedicated audio cue slot (M1.4)
        irq = spin_lock_blocking(g_lock);
        audio_cue_t cue = g_shared.pending_cue;
        g_shared.pending_cue = AUDIO_CUE_NONE;
        uint32_t c1_hb = g_shared.core1_heartbeat;
        uint8_t al_ring = g_shared.snap.alarm_ringing;
        uint8_t al3_gentle = g_shared.snap.ext.al3_gentle;
        clock_settings_t cfg_copy = g_shared.snap.settings;
        spin_unlock(g_lock, irq);

        if (cue != AUDIO_CUE_NONE && al_ring == 0) {
            cue_start(cue);
        }

        // Progressive 4-stage alarm ramp (gentle -> moderate -> firm -> urgent, 3-min max)
        // Or gentle Alarm 3 reminder (soft double-pip every 30 s, 5-min max)
        if (al_ring != 0) {
            uint32_t elapsed = (uint32_t)(now_ms - alarm_start_ms);
            if (al_ring == 3 && al3_gentle) {
                if (elapsed >= 300000u) {
                    irq = spin_lock_blocking(g_lock);
                    g_shared.snap.alarm_ringing = 0;
                    spin_unlock(g_lock, irq);
                    cue_cancel();
                    if (!stable_usb) {
                        sync_ds3231_irq_mode(false, &cfg_copy, false, 0, 0);
                    }
                } else if ((int32_t)(now_ms - next_gentle_ms) >= 0) {
                    next_gentle_ms = now_ms + 30000u;
                    cue_start(AUDIO_CUE_CONFIRM);
                }
            } else {
                if (g_cue_tid >= 0) cue_cancel();
                if (elapsed >= ALARM_MAX_DUR_MS) {
                    irq = spin_lock_blocking(g_lock);
                    g_shared.snap.alarm_ringing = 0;
                    spin_unlock(g_lock, irq);
                    gpio_put(PIN_BUZZER, 0);
                    if (!stable_usb) {
                        sync_ds3231_irq_mode(false, &cfg_copy, false, 0, 0);
                    }
                } else {
                    bool buzz_on = false;
                    if (elapsed < APP_ALARM_STAGE1_END_MS) {
                        buzz_on = (elapsed % 2000u) < 40u;
                    } else if (elapsed < APP_ALARM_STAGE2_END_MS) {
                        uint32_t p = elapsed % 1200u;
                        buzz_on = (p < 75u) || (p >= 165u && p < 240u);
                    } else if (elapsed < APP_ALARM_STAGE3_END_MS) {
                        uint32_t p = elapsed % 900u;
                        buzz_on = (p < 100u) || (p >= 180u && p < 280u) || (p >= 360u && p < 460u);
                    } else {
                        buzz_on = (elapsed % 200u) < 120u;
                    }
                    gpio_put(PIN_BUZZER, buzz_on ? 1 : 0);
                }
            }
        }

        // Feed hardware watchdog only if Core 1 is alive
        if (c1_hb != last_c1_hb) {
            last_c1_hb = c1_hb;
            watchdog_update();
        }

        // Poll non-blocking USB CDC CLI
        poll_usb_cli(stable_usb, &rtc, &tel);

        sleep_ms(stable_usb ? 10 : 20);
    }
}
```

## `src/ds3231.h`

```h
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
    bool osf;          // Oscillator Stop Flag (DS3231 0x0F bit 7)
    int16_t temp_c_q2; // Signed quarter-degrees Celsius (raw * 4)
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
bool ds3231_enable_1hz_sqw(void);
bool ds3231_arm_battery_alarms(bool al1_en, uint8_t al1_h, uint8_t al1_m,
                               bool al2_en, uint8_t al2_h, uint8_t al2_m);
bool ds3231_clear_alarm_flags(uint8_t *fired_mask);
bool ds3231_read_aging(int8_t *out);
bool ds3231_write_aging(int8_t val);

#endif // DS3231_H
```

## `src/ds3231.c`

```c
// ============================================================================
// ds3231.c — Bare-metal I2C0 driver for DS3231 RTC (+ I2C bus recovery/scan)
// ============================================================================
// Uses non-blocking timeouts on all I2C transfers so a stuck bus can never
// freeze Core 0 or starve the 4 s hardware watchdog.
// ============================================================================

#include "ds3231.h"
#include "config.h"
#include <stdio.h>
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/time.h"

// Convert a packed BCD byte (0x00..0x99) to binary (0..99).
static uint8_t bcd_to_bin(uint8_t val) {
    return (uint8_t)((val & 0x0Fu) + ((val >> 4) * 10u));
}

// Convert a binary value (0..99) to packed BCD (0x00..0x99).
static uint8_t bin_to_bcd(uint8_t val) {
    return (uint8_t)(((val / 10u) << 4) | (val % 10u));
}

// Perform a 9-clock SCL bit-bang recovery sequence to release a slave holding
// SDA LOW after an interrupted transfer, then re-initialize I2C0.
void rtc_i2c_recover(void) {
    gpio_init(PIN_I2C0_SDA);
    gpio_set_dir(PIN_I2C0_SDA, GPIO_IN); // Release SDA so slave can clock out
    gpio_pull_up(PIN_I2C0_SDA);

    gpio_init(PIN_I2C0_SCL);
    gpio_put(PIN_I2C0_SCL, 1);           // Idle SCL HIGH
    gpio_set_dir(PIN_I2C0_SCL, GPIO_OUT);

    for (int i = 0; i < 9; i++) {
        gpio_put(PIN_I2C0_SCL, 0);       // Falling edge clocks stuck slave
        sleep_us(5);
        gpio_put(PIN_I2C0_SCL, 1);       // Rising edge
        sleep_us(5);
    }
    rtc_i2c_init();                      // Hand pins back to hardware I2C0
}

// Initialize I2C0 at RTC_I2C_BAUD_HZ on GP0 (SDA) and GP1 (SCL).
void rtc_i2c_init(void) {
    i2c_init(RTC_I2C_PORT, RTC_I2C_BAUD_HZ);
    gpio_set_function(PIN_I2C0_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C0_SCL, GPIO_FUNC_I2C);
    // Internal pull-ups enabled as safe fallback; external 4.7k pull-ups dominate
    gpio_pull_up(PIN_I2C0_SDA);
    gpio_pull_up(PIN_I2C0_SCL);
}

// Scan I2C0 addresses 0x08..0x77 and record whether DS3231 / AT24C32 ACK.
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

// Perform a single 19-byte burst read (0x00..0x12) to fetch time, date,
// oscillator-stop flag (OSF), and 0.25 C resolution die temperature.
bool ds3231_read_state(ds3231_state_t *out) {
    if (!out) {
        return false;
    }

    uint8_t reg = 0x00;           // Start at seconds register
    uint8_t regs[0x13] = {0};     // 19 bytes: 0x00..0x12

    // Write starting register pointer with repeated-start (nostop = true)
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    // Read all 19 registers atomically
    if (i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, regs, sizeof(regs), false,
                            RTC_I2C_TIMEOUT_US) != (int)sizeof(regs)) {
        return false;
    }

    out->sec   = bcd_to_bin(regs[0x00] & 0x7Fu);
    out->min   = bcd_to_bin(regs[0x01] & 0x7Fu);
    if (regs[0x02] & 0x40u) { // Handle 12-hour mode if set by another tool
        uint8_t hr12 = bcd_to_bin(regs[0x02] & 0x1Fu);
        bool pm = (regs[0x02] & 0x20u) != 0;
        out->hour = (hr12 == 12) ? (pm ? 12 : 0) : (pm ? (uint8_t)(hr12 + 12) : hr12);
    } else {                  // Standard 24-hour mode
        out->hour = bcd_to_bin(regs[0x02] & 0x3Fu);
    }
    out->day   = bcd_to_bin(regs[0x03] & 0x07u); // 1=Sun .. 7=Sat
    out->date  = bcd_to_bin(regs[0x04] & 0x3Fu); // 1..31
    out->month = bcd_to_bin(regs[0x05] & 0x1Fu); // 1..12
    out->year  = bcd_to_bin(regs[0x06]);         // 0..99
    out->osf   = (regs[0x0F] & 0x80u) != 0;      // Status reg bit 7 = OSF

    // Temperature is signed 10-bit (MSB = integer C, top 2 bits of LSB = 0.25 C)
    int8_t msb = (int8_t)regs[0x11];
    uint8_t frac = (regs[0x12] >> 6) & 0x03u;
    out->temp_c_q2 = (int16_t)((int16_t)msb * 4 + (int16_t)frac);

    return true;
}

// Write time in 24-hour format (0x00..0x02) and clear the DS3231 OSF flag.
bool ds3231_set_time(uint8_t hour24, uint8_t min, uint8_t sec) {
    uint8_t pkt[4] = {0x00, bin_to_bcd(sec), bin_to_bcd(min), bin_to_bcd(hour24)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, pkt, 4, false,
                             RTC_I2C_TIMEOUT_US) != 4) {
        return false;
    }
    // Clear OSF bit (0x0F bit 7) while preserving all other status bits
    uint8_t stat_reg = 0x0F;
    uint8_t stat_val = 0;
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1 ||
        i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_val, 1, false,
                            RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    uint8_t clr[2] = {0x0F, (uint8_t)(stat_val & ~0x80u)};
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, clr, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}

// Write day-of-week, date, month, and 2-digit year (0x03..0x06).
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

// Read and clear latched alarm flags A1F/A2F (0x0F bits 0..1), preserving OSF.
// If fired_mask != NULL, returns the mask of flags that were set.
bool ds3231_clear_alarm_flags(uint8_t *fired_mask) {
    uint8_t stat_reg = 0x0F;
    uint8_t stat_val = 0;
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1 ||
        i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_val, 1, false,
                            RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    if (fired_mask) *fired_mask = (uint8_t)(stat_val & 0x03u); // Return A1F|A2F
    uint8_t clr[2] = {0x0F, (uint8_t)(stat_val & ~0x03u)};     // Preserve OSF bit 7
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, clr, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}

// Configure DS3231 Control register (0x0E) for 1 Hz square-wave output on GP23.
bool ds3231_enable_1hz_sqw(void) {
    // Control 0x0E = 0x00 -> INTCN=0, RS2=0, RS1=0 (1 Hz SQW on GP23)
    uint8_t ctrl[2] = {0x0E, 0x00};
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, ctrl, 2, false,
                             RTC_I2C_TIMEOUT_US) != 2) {
        return false;
    }
    return ds3231_clear_alarm_flags(NULL);
}

// Program DS3231 Alarm 1 and Alarm 2 for daily HH:MM matching and switch GP23
// to active-LOW interrupt mode (INTCN=1) for battery-backup wake-ups.
bool ds3231_arm_battery_alarms(bool al1_en, uint8_t al1_h, uint8_t al1_m,
                               bool al2_en, uint8_t al2_h, uint8_t al2_m) {
    // Alarm 1 (0x07..0x0A): match HH:MM:00 daily (A1M4=1)
    uint8_t a1[5] = {
        0x07,
        0x00,             // Seconds = 00
        bin_to_bcd(al1_m),
        bin_to_bcd(al1_h),
        0x80              // Ignore day/date (A1M4=1)
    };
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, a1, sizeof(a1), false,
                             RTC_I2C_TIMEOUT_US) != (int)sizeof(a1)) {
        return false;
    }
    // Alarm 2 (0x0B..0x0D): match HH:MM daily (A2M4=1)
    uint8_t a2[4] = {
        0x0B,
        bin_to_bcd(al2_m),
        bin_to_bcd(al2_h),
        0x80              // Ignore day/date (A2M4=1)
    };
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, a2, sizeof(a2), false,
                             RTC_I2C_TIMEOUT_US) != (int)sizeof(a2)) {
        return false;
    }
    if (!ds3231_clear_alarm_flags(NULL)) {
        return false;
    }
    // INTCN=1 (0x04) plus A1IE (0x01) / A2IE (0x02) as enabled
    uint8_t ctrl_val = (uint8_t)(0x04u | (al1_en ? 0x01u : 0x00u) | (al2_en ? 0x02u : 0x00u));
    uint8_t ctrl[2] = {0x0E, ctrl_val};
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, ctrl, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}

// Read signed DS3231 Aging Offset register (0x10, ~0.1 ppm/LSB).
bool ds3231_read_aging(int8_t *out) {
    if (!out) return false;
    uint8_t reg = 0x10;
    uint8_t val = 0;
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1 ||
        i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &val, 1, false,
                            RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    *out = (int8_t)val;
    return true;
}

// Write signed DS3231 Aging Offset register (0x10) for crystal drift trim.
bool ds3231_write_aging(int8_t val) {
    uint8_t pkt[2] = {0x10, (uint8_t)val};
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, pkt, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}
```

## `src/settings_store.h`

```h
#ifndef SETTINGS_STORE_H
#define SETTINGS_STORE_H

#include "shared_state.h"
#include <stdbool.h>

void settings_load_defaults(clock_settings_t *out);
bool settings_load_eeprom(clock_settings_t *out);
bool settings_save_eeprom(const clock_settings_t *in);

void settings_load_ext_defaults(ext_settings_t *out);
bool settings_load_ext(ext_settings_t *out);
bool settings_save_ext(const ext_settings_t *in);

uint16_t days_since_2000(uint8_t y00_99, uint8_t m, uint8_t d);

typedef struct {
    uint16_t last_outage_min;
    uint16_t cum_bat_min;
    uint32_t last_sync_epoch_s;
} telemetry_store_t;

bool telemetry_load(telemetry_store_t *out);
bool telemetry_save(const telemetry_store_t *in);

#define MAX_SPECIAL_EVENTS 8u

typedef struct {
    uint8_t month;      // 1..12 (0 = empty slot)
    uint8_t day;        // 1..31
    uint8_t show_id;    // ambient show index
    char    label[16];  // NUL-terminated label
} special_event_t;

bool event_load(uint8_t idx, special_event_t *out);
bool event_save(uint8_t idx, const special_event_t *in);
bool event_delete(uint8_t idx);

bool settings_load_scores(game_scores_t *out);
bool settings_save_scores(const game_scores_t *in);

#endif // SETTINGS_STORE_H
```

## `src/settings_store.c`

```c
// ============================================================================
// settings_store.c — Fault-tolerant A/B ping-pong AT24C32 EEPROM persistence
// ============================================================================
// Partitions (CRC16-protected, dual-slot alternating writes for power-loss safety):
//   0x0000 / 0x0020 : TKC4 — Core clock settings & Alarm 1/2
//   0x0040 / 0x0060 : TKX1 — Extended UX settings, Alarm 3, font/FX/face
//   0x0080 / 0x00A0 : TKT1 — Power-outage & cumulative battery telemetry
//   0x00C0 / 0x00E0 : TKG1 — Arcade game high scores
//   0x0100..0x01FF  : EVT1 — 8-slot Special Dates table
// ============================================================================

#include "settings_store.h"
#include "config.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"
#include <stddef.h>
#include <string.h>

#define SLOT_A_ADDR    0x0000u
#define SLOT_B_ADDR    0x0020u
#define SETTINGS_MAGIC 0x544B4334u // "TKC4"

typedef struct {
    uint32_t magic;
    uint32_t seq;
    clock_settings_t cfg;
    uint16_t crc;
} eeprom_record_t;

_Static_assert(sizeof(eeprom_record_t) <= 32, "AT24C32 page overflow");

static uint8_t          s_active_slot    = 0; // 0 = A, 1 = B
static uint32_t         s_last_seq       = 0;
static clock_settings_t s_last_saved_cfg = {0};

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

// Clamp core clock settings to safe hardware/UI ranges.
static void clamp_settings(clock_settings_t *cfg) {
    if (cfg->fmt_24h > 1)    cfg->fmt_24h = 0;
    if (cfg->brightness > 16) cfg->brightness = 0;
    if (cfg->al1_hour > 23)  cfg->al1_hour = 7;
    if (cfg->al1_min > 59)   cfg->al1_min = 0;
    if (cfg->al1_mode > 3)   cfg->al1_mode = 0;
    if (cfg->al2_hour > 23)  cfg->al2_hour = 8;
    if (cfg->al2_min > 59)   cfg->al2_min = 0;
    if (cfg->al2_mode > 3)   cfg->al2_mode = 0;
}

static bool read_slot(uint16_t mem_addr, eeprom_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(eeprom_record_t, crc));
    return (rec->magic == SETTINGS_MAGIC && rec->crc == expected && rec->seq > 0);
}

// Populate out with factory-default core clock settings.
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

// Load the newest valid TKC4 core settings record (falls back to defaults).
bool settings_load_eeprom(clock_settings_t *out) {
    if (!out) return false;
    eeprom_record_t rec_a = {0};
    eeprom_record_t rec_b = {0};
    bool valid_a = read_slot(SLOT_A_ADDR, &rec_a);
    bool valid_b = read_slot(SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.cfg;
        clamp_settings(out);
        s_active_slot    = 0;
        s_last_seq       = rec_a.seq;
        s_last_saved_cfg = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.cfg;
        clamp_settings(out);
        s_active_slot    = 1;
        s_last_seq       = rec_b.seq;
        s_last_saved_cfg = *out;
        return true;
    }

    settings_load_defaults(out);
    s_active_slot    = 0;
    s_last_seq       = 0;
    s_last_saved_cfg = *out;
    return false;
}

// Persist core settings to the inactive A/B slot with incremented sequence & CRC16.
bool settings_save_eeprom(const clock_settings_t *in) {
    if (!in) return false;
    // Skip redundant write if unchanged (wear leveling)
    if (s_last_seq > 0 && memcmp(in, &s_last_saved_cfg, sizeof(*in)) == 0) {
        return true;
    }

    uint8_t target_slot = (s_last_seq == 0) ? 0u : (uint8_t)(s_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? SLOT_B_ADDR : SLOT_A_ADDR;

    eeprom_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = SETTINGS_MAGIC;
    rec.seq   = s_last_seq + 1u;
    rec.cfg   = *in;
    rec.crc   = calc_crc16((const uint8_t *)&rec, offsetof(eeprom_record_t, crc));

    uint8_t pkt[2 + sizeof(eeprom_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_active_slot    = target_slot;
    s_last_seq       = rec.seq;
    s_last_saved_cfg = *in;
    return true;
}

// ============================================================================
// Extended Config (TKX1) — A/B Ping-Pong at 0x0040 / 0x0060
// ============================================================================
#define EXT_SLOT_A_ADDR 0x0040u
#define EXT_SLOT_B_ADDR 0x0060u
#define EXT_MAGIC       0x544B5831u // "TKX1"

typedef struct {
    uint32_t       magic;
    uint32_t       seq;
    ext_settings_t ext;
    uint16_t       crc;
} ext_record_t;

_Static_assert(sizeof(ext_record_t) <= 32, "AT24C32 ext page overflow");

static uint8_t        s_ext_active_slot = 0;
static uint32_t       s_ext_last_seq    = 0;
static ext_settings_t s_ext_last_saved  = {0};

static void clamp_ext(ext_settings_t *e) {
    if (e->al3_en > 1)      e->al3_en = 0;
    if (e->al3_hour > 23)   e->al3_hour = 8;
    if (e->al3_min > 59)    e->al3_min = 0;
    if (e->al3_mode > 3)    e->al3_mode = 0;
    if (e->al3_gentle > 1)  e->al3_gentle = 1;
    if (e->temp_offset_q2 < -20) e->temp_offset_q2 = -20;
    if (e->temp_offset_q2 > 20)  e->temp_offset_q2 = 20;
    if (e->desk_lock > 1)   e->desk_lock = 0;
    // All 8 watch faces (0..7) and extended FX (0..17) are valid
    if (((e->clock_face >> 3) & 0x1Fu) > 17u) e->clock_face &= 0x07u;
    e->smart_mode &= 0x0Fu;
    if (EXT_GET_SCROLL_SPEED(*e) > 2u) EXT_SET_SCROLL_SPEED(*e, 0u);
    if (EXT_GET_DIGIT_FX(*e) > 4u) EXT_SET_DIGIT_FX(*e, 4u);
}

static bool read_ext_slot(uint16_t mem_addr, ext_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(ext_record_t, crc));
    return (rec->magic == EXT_MAGIC && rec->crc == expected && rec->seq > 0);
}

void settings_load_ext_defaults(ext_settings_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->al3_en         = 0;
    out->al3_hour       = 8;
    out->al3_min        = 0;
    out->al3_mode       = AL3_MODE_WEEKLY;
    out->al3_gentle     = 1;
    out->al3_anchor_day = 0;
    out->temp_offset_q2 = 0;
    out->desk_lock      = 0;
    out->clock_face     = 0;
    out->smart_mode     = 1; // Default ON
    out->anim_cfg       = (4u << 2); // Default SMOOTH + ODOMETER
}

// Load the newest valid TKX1 extended settings record (falls back to defaults).
bool settings_load_ext(ext_settings_t *out) {
    if (!out) return false;
    ext_record_t rec_a = {0};
    ext_record_t rec_b = {0};
    bool valid_a = read_ext_slot(EXT_SLOT_A_ADDR, &rec_a);
    bool valid_b = read_ext_slot(EXT_SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.ext;
        clamp_ext(out);
        s_ext_active_slot = 0;
        s_ext_last_seq    = rec_a.seq;
        s_ext_last_saved  = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.ext;
        clamp_ext(out);
        s_ext_active_slot = 1;
        s_ext_last_seq    = rec_b.seq;
        s_ext_last_saved  = *out;
        return true;
    }

    settings_load_ext_defaults(out);
    s_ext_active_slot = 0;
    s_ext_last_seq    = 0;
    s_ext_last_saved  = *out;
    return false;
}

// Persist extended settings to the inactive A/B TKX1 slot with CRC16.
bool settings_save_ext(const ext_settings_t *in) {
    if (!in) return false;
    // Copy field-by-field into a zeroed struct so alignment padding is always 0
    ext_settings_t clean;
    memset(&clean, 0, sizeof(clean));
    clean.al3_en         = in->al3_en;
    clean.al3_hour       = in->al3_hour;
    clean.al3_min        = in->al3_min;
    clean.al3_mode       = in->al3_mode;
    clean.al3_gentle     = in->al3_gentle;
    clean.al3_anchor_day = in->al3_anchor_day;
    clean.temp_offset_q2 = in->temp_offset_q2;
    clean.desk_lock      = in->desk_lock;
    clean.clock_face     = in->clock_face;
    clean.smart_mode     = in->smart_mode;
    clean.anim_cfg       = in->anim_cfg;

    if (s_ext_last_seq > 0 && memcmp(&clean, &s_ext_last_saved, sizeof(clean)) == 0) {
        return true;
    }

    uint8_t target_slot = (s_ext_last_seq == 0) ? 0u : (uint8_t)(s_ext_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? EXT_SLOT_B_ADDR : EXT_SLOT_A_ADDR;

    ext_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = EXT_MAGIC;
    rec.seq   = s_ext_last_seq + 1u;
    rec.ext   = clean;
    rec.crc   = calc_crc16((const uint8_t *)&rec, offsetof(ext_record_t, crc));

    uint8_t pkt[2 + sizeof(ext_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_ext_active_slot = target_slot;
    s_ext_last_seq    = rec.seq;
    s_ext_last_saved  = clean;
    return true;
}

// ============================================================================
// Monotonic Calendar Math (Zero Float, Exact Leap Years)
// ============================================================================
static bool is_leap_year(uint16_t y) {
    return (y % 4u == 0u && y % 100u != 0u) || (y % 400u == 0u);
}

static uint8_t dim_for_month(uint16_t y, uint8_t m) {
    static const uint8_t dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 31;
    if (m == 2 && is_leap_year(y)) return 29;
    return dm[m - 1];
}

uint16_t days_since_2000(uint8_t y00_99, uint8_t m, uint8_t d) {
    if (m < 1) m = 1;
    if (m > 12) m = 12;
    uint16_t y_full = (uint16_t)(2000u + y00_99);
    uint16_t days = 0;
    for (uint16_t y = 2000u; y < y_full; y++) {
        days = (uint16_t)(days + (is_leap_year(y) ? 366u : 365u));
    }
    for (uint8_t mo = 1; mo < m; mo++) {
        days = (uint16_t)(days + dim_for_month(y_full, mo));
    }
    uint8_t max_d = dim_for_month(y_full, m);
    if (d < 1) d = 1;
    if (d > max_d) d = max_d;
    days = (uint16_t)(days + (uint16_t)(d - 1u));
    return days;
}

// ============================================================================
// Telemetry Log (TKT1) — A/B Ping-Pong at 0x0080 / 0x00A0
// ============================================================================
#define TEL_SLOT_A_ADDR 0x0080u
#define TEL_SLOT_B_ADDR 0x00A0u
#define TEL_MAGIC       0x544B5431u // "TKT1"

typedef struct {
    uint32_t          magic;
    uint32_t          seq;
    telemetry_store_t tel;
    uint16_t          crc;
} tel_record_t;

_Static_assert(sizeof(tel_record_t) <= 32, "AT24C32 tel page overflow");

static uint8_t           s_tel_active_slot = 0;
static uint32_t          s_tel_last_seq    = 0;
static telemetry_store_t s_tel_last_saved  = {0};

static bool read_tel_slot(uint16_t mem_addr, tel_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(tel_record_t, crc));
    return (rec->magic == TEL_MAGIC && rec->crc == expected && rec->seq > 0);
}

// Load the newest valid TKT1 outage/battery telemetry record.
bool telemetry_load(telemetry_store_t *out) {
    if (!out) return false;
    tel_record_t rec_a = {0};
    tel_record_t rec_b = {0};
    bool valid_a = read_tel_slot(TEL_SLOT_A_ADDR, &rec_a);
    bool valid_b = read_tel_slot(TEL_SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.tel;
        s_tel_active_slot = 0;
        s_tel_last_seq    = rec_a.seq;
        s_tel_last_saved  = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.tel;
        s_tel_active_slot = 1;
        s_tel_last_seq    = rec_b.seq;
        s_tel_last_saved  = *out;
        return true;
    }
    memset(out, 0, sizeof(*out));
    s_tel_active_slot = 0;
    s_tel_last_seq    = 0;
    s_tel_last_saved  = *out;
    return false;
}

// Persist outage/battery telemetry to the inactive A/B TKT1 slot with CRC16.
bool telemetry_save(const telemetry_store_t *in) {
    if (!in) return false;
    if (s_tel_last_seq > 0 && memcmp(in, &s_tel_last_saved, sizeof(*in)) == 0) {
        return true;
    }
    uint8_t target_slot = (s_tel_last_seq == 0) ? 0u : (uint8_t)(s_tel_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? TEL_SLOT_B_ADDR : TEL_SLOT_A_ADDR;

    tel_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = TEL_MAGIC;
    rec.seq   = s_tel_last_seq + 1u;
    rec.tel   = *in;
    rec.crc   = calc_crc16((const uint8_t *)&rec, offsetof(tel_record_t, crc));

    uint8_t pkt[2 + sizeof(tel_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_tel_active_slot = target_slot;
    s_tel_last_seq    = rec.seq;
    s_tel_last_saved  = *in;
    return true;
}

// ============================================================================
// Special Dates Table (8 x 32-byte slots at 0x0100..0x01FF)
// ============================================================================
#define EVT_BASE_ADDR 0x0100u
#define EVT_MAGIC     0x45565431u // "EVT1"

typedef struct {
    uint32_t magic;
    uint8_t  month;
    uint8_t  day;
    uint8_t  show_id;
    char     label[16];
    uint16_t crc;
} evt_record_t;

_Static_assert(sizeof(evt_record_t) <= 32, "AT24C32 event page overflow");

// Load Special Date slot idx (0..MAX_SPECIAL_EVENTS-1); returns false if empty/bad CRC.
bool event_load(uint8_t idx, special_event_t *out) {
    if (!out || idx >= MAX_SPECIAL_EVENTS) return false;
    uint16_t mem_addr = (uint16_t)(EVT_BASE_ADDR + (uint16_t)idx * 32u);
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    evt_record_t rec = {0};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)&rec,
                            sizeof(rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)&rec, offsetof(evt_record_t, crc));
    if (rec.magic != EVT_MAGIC || rec.crc != expected || rec.month < 1 || rec.month > 12) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->month   = rec.month;
    out->day     = rec.day;
    out->show_id = rec.show_id;
    memcpy(out->label, rec.label, sizeof(out->label));
    out->label[15] = '\0';
    return true;
}

// Write Special Date slot idx with magic header and CRC16.
bool event_save(uint8_t idx, const special_event_t *in) {
    if (!in || idx >= MAX_SPECIAL_EVENTS) return false;
    uint16_t mem_addr = (uint16_t)(EVT_BASE_ADDR + (uint16_t)idx * 32u);
    evt_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic   = EVT_MAGIC;
    rec.month   = in->month;
    rec.day     = in->day;
    rec.show_id = in->show_id;
    memcpy(rec.label, in->label, sizeof(rec.label));
    rec.label[15] = '\0';
    rec.crc = calc_crc16((const uint8_t *)&rec, offsetof(evt_record_t, crc));

    uint8_t pkt[2 + sizeof(evt_record_t)];
    pkt[0] = (uint8_t)(mem_addr >> 8);
    pkt[1] = (uint8_t)(mem_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);
    return true;
}

// Clear Special Date slot idx by invalidating its magic header.
bool event_delete(uint8_t idx) {
    if (idx >= MAX_SPECIAL_EVENTS) return false;
    special_event_t empty = {0};
    return event_save(idx, &empty);
}

// ============================================================================
// Game High Scores (TKG1) — A/B Ping-Pong at 0x00C0 / 0x00E0
// ============================================================================
#define SCORES_SLOT_A_ADDR 0x00C0u
#define SCORES_SLOT_B_ADDR 0x00E0u
#define SCORES_MAGIC       0x544B4731u // "TKG1"

typedef struct {
    uint32_t      magic;
    uint32_t      seq;
    game_scores_t scores;
    uint16_t      crc;
} scores_record_t;

_Static_assert(sizeof(scores_record_t) <= 32, "AT24C32 scores page overflow");

static uint8_t       s_sc_active_slot = 0;
static uint32_t      s_sc_last_seq    = 0;
static game_scores_t s_sc_last_saved  = {0};

static bool read_scores_slot(uint16_t mem_addr, scores_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(scores_record_t, crc));
    return (rec->magic == SCORES_MAGIC && rec->crc == expected && rec->seq > 0);
}

// Load the newest valid TKG1 high-scores record (zero-initializes if missing).
bool settings_load_scores(game_scores_t *out) {
    if (!out) return false;
    scores_record_t rec_a = {0};
    scores_record_t rec_b = {0};
    bool valid_a = read_scores_slot(SCORES_SLOT_A_ADDR, &rec_a);
    bool valid_b = read_scores_slot(SCORES_SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.scores;
        s_sc_active_slot = 0;
        s_sc_last_seq    = rec_a.seq;
        s_sc_last_saved  = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.scores;
        s_sc_active_slot = 1;
        s_sc_last_seq    = rec_b.seq;
        s_sc_last_saved  = *out;
        return true;
    }
    memset(out, 0, sizeof(*out));
    s_sc_active_slot = 0;
    s_sc_last_seq    = 0;
    s_sc_last_saved  = *out;
    return false;
}

// Persist arcade high scores to the inactive A/B TKG1 slot with CRC16.
bool settings_save_scores(const game_scores_t *in) {
    if (!in) return false;
    if (s_sc_last_seq > 0 && memcmp(in, &s_sc_last_saved, sizeof(*in)) == 0) {
        return true;
    }
    uint8_t target_slot = (s_sc_last_seq == 0) ? 0u : (uint8_t)(s_sc_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? SCORES_SLOT_B_ADDR : SCORES_SLOT_A_ADDR;

    scores_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic  = SCORES_MAGIC;
    rec.seq    = s_sc_last_seq + 1u;
    rec.scores = *in;
    rec.crc    = calc_crc16((const uint8_t *)&rec, offsetof(scores_record_t, crc));

    uint8_t pkt[2 + sizeof(scores_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_sc_active_slot = target_slot;
    s_sc_last_seq    = rec.seq;
    s_sc_last_saved  = *in;
    return true;
}
```

## `src/power_mgr.h`

```h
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
// ============================================================================
// power_mgr.c — Power sense, IP5306 keep-alive, buzzer, and diag strap HAL
// ============================================================================

#include "power_mgr.h"
#include "config.h"
#include "hardware/gpio.h"
#include "pico/time.h"

// Configure all power-control outputs in a safe LOW state first, then set up
// USB sense, diagnostic strap, and DS3231 open-drain SQW/INT inputs.
void power_mgr_init(void) {
    // Outputs: force LOW immediately to keep MOSFETs Q1/Q2 OFF at boot
    gpio_init(PIN_IP5306_KEY);
    gpio_put(PIN_IP5306_KEY, 0);          // Ensure IP5306 button line is released
    gpio_set_dir(PIN_IP5306_KEY, GPIO_OUT);

    gpio_init(PIN_BUZZER);
    gpio_put(PIN_BUZZER, 0);              // Ensure active buzzer is silent at boot
    gpio_set_dir(PIN_BUZZER, GPIO_OUT);

    // GP22: Inverted USB 5V sense (external R5 10k pull-up to 3.3V)
    gpio_init(PIN_USB_SENSE);
    gpio_set_dir(PIN_USB_SENSE, GPIO_IN);
    gpio_disable_pulls(PIN_USB_SENSE);    // Use external pull-up only

    // GP20: Engineering / Diag strap (internal pull-up; LOW = ENG mode)
    gpio_init(PIN_DIAG_STRAP);
    gpio_set_dir(PIN_DIAG_STRAP, GPIO_IN);
    gpio_pull_up(PIN_DIAG_STRAP);         // Floating = normal clock boot

    // GP23: DS3231 SQW/INT (open-drain active-LOW)
    gpio_init(PIN_RTC_SQW_INT);
    gpio_set_dir(PIN_RTC_SQW_INT, GPIO_IN);
#if CFG_SQW_INTERNAL_PULLUP
    gpio_pull_up(PIN_RTC_SQW_INT);        // Optional RP2040 pull-up fallback
#else
    gpio_disable_pulls(PIN_RTC_SQW_INT);  // External pull-up on DS3231 board
#endif
}

// Return true when external USB 5V power is present.
// GP22 is inverted by Q4: LOW (0) = USB_PRESENT, HIGH (1) = USB_ABSENT.
bool power_mgr_usb_present(void) {
    return !gpio_get(PIN_USB_SENSE);
}

// Return true when the GP20 engineering/diagnostic strap is grounded.
bool power_mgr_diag_strap_active(void) {
    return !gpio_get(PIN_DIAG_STRAP);
}

// Read the raw logic level of the DS3231 SQW/INT pin (active-LOW).
bool power_mgr_rtc_sqw_level(void) {
    return gpio_get(PIN_RTC_SQW_INT);
}

// Emit a blocking buzzer chirp clamped to 500 ms (used by self-test/boot).
void power_mgr_buzzer_chirp(uint32_t ms) {
    if (ms > 500) ms = 500;     // Safety clamp against stuck-on blocking calls
    gpio_put(PIN_BUZZER, 1);    // Drive Q2 ON (buzzer active)
    sleep_ms(ms);               // Hold for requested duration
    gpio_put(PIN_BUZZER, 0);    // Drive Q2 OFF (buzzer silent)
}

// Emit a blocking IP5306 keep-alive/wake button pulse clamped to 500 ms.
void power_mgr_ip5306_pulse(uint32_t ms) {
    if (ms > 500) ms = 500;     // Safety clamp to avoid accidental power-off hold
    gpio_put(PIN_IP5306_KEY, 1);// Drive Q1 ON (simulate button press)
    sleep_ms(ms);               // Hold pulse width
    gpio_put(PIN_IP5306_KEY, 0);// Release IP5306 key line
}
```

## `src/keypad_adc.h`

```h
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
int16_t keypad_adc_read_mcu_temp_q2(void);
key1_id_t keypad_decode_key1(uint16_t raw, key1_id_t prev);
key2_id_t keypad_decode_key2(uint16_t raw, key2_id_t prev);
const char *keypad_key1_name(key1_id_t k);
const char *keypad_key2_name(key2_id_t k);

#endif // KEYPAD_ADC_H
```

## `src/keypad_adc.c`

```c
// ============================================================================
// keypad_adc.c — Dual-channel ADC resistor-ladder keypad driver (6 keys)
// ============================================================================
// Hardware mapping (configured in include/config.h):
//   ADC0 (GP26): MENU, AUTO, DOWN
//   ADC2 (GP28): POWER, UP, INPUT
// ============================================================================

#include "keypad_adc.h"
#include "config.h"
#include "hardware/adc.h"

// Initialize the RP2040 ADC peripheral and route both keypad GPIO pins
// to analog input mode (disabling digital input buffers).
void keypad_adc_init(void) {
    adc_init();                  // Enable ADC clock and power up the block
    adc_gpio_init(PIN_KEY1_ADC); // GP26 -> ADC0 (MENU / AUTO / DOWN ladder)
    adc_gpio_init(PIN_KEY2_ADC); // GP28 -> ADC2 (POWER / UP / INPUT ladder)
    adc_set_temp_sensor_enabled(true); // Enable internal silicon temp sensor (ADC4)
}

// Sample a single ADC channel with one discarded settling read followed by
// ADC_AVG_SAMPLES averaged readings (power-of-2 compiles to a single shift).
uint16_t keypad_adc_read_raw(uint8_t adc_ch) {
    adc_select_input(adc_ch); // Switch the internal 5-channel ADC mux
    (void)adc_read();         // Discard first sample after mux switch to settle S&H cap

    uint32_t sum = 0;         // 32-bit accumulator prevents overflow on 12-bit samples
    for (int i = 0; i < ADC_AVG_SAMPLES; i++) {
        sum += adc_read();    // Add each 12-bit reading (0..4095)
    }
    return (uint16_t)(sum / ADC_AVG_SAMPLES); // Return averaged raw ADC count
}

// Read RP2040 internal silicon temperature sensor (ADC4) in 0.25 C units (q2).
int16_t keypad_adc_read_mcu_temp_q2(void) {
    uint16_t raw = keypad_adc_read_raw(4u);
    float v = (float)raw * (3.3f / 4096.0f);
    float temp_c = 27.0f - (v - 0.706f) / 0.001721f;
    float scaled = temp_c * 4.0f;
    return (int16_t)((scaled >= 0.0f) ? (scaled + 0.5f) : (scaled - 0.5f));
}

// Decode ADC0 (GP26) voltage band into a logical KEY1 ID with hysteresis:
// readings inside transition deadbands preserve the previous key state.
key1_id_t keypad_decode_key1(uint16_t raw, key1_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY1_MENU; // Lowest resistor band
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY1_AUTO; // Middle resistor band
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY1_DOWN; // Upper resistor band
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY1_IDLE; // Pulled high -> no key pressed
    return prev;                                      // Deadband -> hold prior state
}

// Decode ADC2 (GP28) voltage band into a logical KEY2 ID with hysteresis:
// readings inside transition deadbands preserve the previous key state.
key2_id_t keypad_decode_key2(uint16_t raw, key2_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY2_POWER; // Lowest resistor band
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY2_UP;    // Middle resistor band
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY2_INPUT; // Upper resistor band
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY2_IDLE;  // Pulled high -> no key pressed
    return prev;                                       // Deadband -> hold prior state
}

// Return a human-readable uppercase label for a KEY1 ID (CLI/self-test).
const char *keypad_key1_name(key1_id_t k) {
    switch (k) {
        case KEY1_MENU: return "MENU";
        case KEY1_AUTO: return "AUTO";
        case KEY1_DOWN: return "DOWN";
        default:        return "IDLE";
    }
}

// Return a human-readable uppercase label for a KEY2 ID (CLI/self-test).
const char *keypad_key2_name(key2_id_t k) {
    switch (k) {
        case KEY2_POWER: return "POWER";
        case KEY2_UP:    return "UP";
        case KEY2_INPUT: return "INPUT";
        default:         return "IDLE";
    }
}
```
