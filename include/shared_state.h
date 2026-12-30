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

#define AL_TUNE_COUNT    6u
#define AL_GET_MODE(v)   ((v) & 0x03u)
#define AL_SET_MODE(v,m) ((v) = (uint8_t)(((v) & ~0x03u) | ((m) & 0x03u)))
#define AL_GET_TUNE(v)   (((v) >> 2) & 0x07u)
#define AL_SET_TUNE(v,t) ((v) = (uint8_t)(((v) & ~0x1Cu) | (((t) & 0x07u) << 2)))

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
#define EXT_GET_AMPM_ICON(e)      (((e).smart_mode >> 4) & 0x01u)
#define EXT_SET_AMPM_ICON(e,v)    ((e).smart_mode = (uint8_t)(((e).smart_mode & ~0x10u) | (((v) & 0x01u) << 4)))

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
    CORE_CMD_REBOOT,
    CORE_CMD_SAVE_PET
} core_cmd_type_t;

#define PET_FLAG_SICK       (1u << 0)
#define PET_FLAG_SLEEP      (1u << 1)
#define PET_FLAG_LIGHTS_OFF (1u << 2)

typedef struct {
    uint8_t  stage;             // 0=Egg, 1=Baby, 2=Teen, 3=Adult
    uint8_t  species;           // 0..2 variant
    uint8_t  hunger;            // 0..100
    uint8_t  happiness;         // 0..100
    uint8_t  poop_count;        // 0..3
    uint8_t  flags;             // PET_FLAG_*
    uint16_t reserved;
    uint32_t birth_epoch_s;     // DS3231 epoch_from_ymdhms()
    uint32_t last_update_s;     // Last decay calculation epoch
} pet_state_t;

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
    AUDIO_CUE_LONG_PRESS, // Distinct triple chirp for long-press
    AUDIO_CUE_SFX_PLIP,   // Water drop / bounce micro-pulse
    AUDIO_CUE_SFX_CRACKLE,// Fire crackle micro-pulse
    AUDIO_CUE_SFX_HEART,  // Lub-dub heartbeat
    AUDIO_CUE_SFX_PING,   // Sonar ping
    AUDIO_CUE_SFX_TRAIN,  // Rail clack-clack
    AUDIO_CUE_SFX_THUNDER,// Chopped thunder rumble
    AUDIO_CUE_TUNE_0,     // Alarm tune preview: RAMP
    AUDIO_CUE_TUNE_1,     // Alarm tune preview: CASIO
    AUDIO_CUE_TUNE_2,     // Alarm tune preview: SOS
    AUDIO_CUE_TUNE_3,     // Alarm tune preview: PULSE
    AUDIO_CUE_TUNE_4,     // Alarm tune preview: GALLOP
    AUDIO_CUE_TUNE_5      // Alarm tune preview: URGENT
} audio_cue_t;

typedef struct {
    core_cmd_type_t  cmd;
    uint8_t          p1;
    uint8_t          p2;
    uint8_t          p3;
    clock_settings_t settings;
    ext_settings_t   ext;
    game_scores_t    scores;
    pet_state_t      pet;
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
    pet_state_t      pet;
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
