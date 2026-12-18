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
