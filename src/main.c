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
#include "ambient_shows.h"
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
static const cue_step_t CUE_SFX_PLIP[]   = {{2, 1}};
static const cue_step_t CUE_SFX_CRACKLE[]= {{1, 1}};
static const cue_step_t CUE_SFX_HEART[]  = {{4, 1}, {90, 0}, {3, 1}};
static const cue_step_t CUE_SFX_PING[]   = {{10, 1}};
static const cue_step_t CUE_SFX_TRAIN[]  = {{3, 1}, {60, 0}, {3, 1}};
static const cue_step_t CUE_SFX_THUNDER[]= {{2, 1}, {14, 0}, {2, 1}, {14, 0}, {2, 1}, {14, 0}, {2, 1}, {14, 0}, {2, 1}};
static const cue_step_t CUE_TUNE_0[]     = {{40,1},{80,0},{65,1}};
static const cue_step_t CUE_TUNE_1[]     = {{60,1},{60,0},{60,1},{60,0},{60,1},{60,0},{60,1}};
static const cue_step_t CUE_TUNE_2[]     = {{60,1},{60,0},{60,1},{60,0},{60,1},{120,0},{180,1}};
static const cue_step_t CUE_TUNE_3[]     = {{120,1}};
static const cue_step_t CUE_TUNE_4[]     = {{50,1},{50,0},{50,1},{50,0},{180,1}};
static const cue_step_t CUE_TUNE_5[]     = {{90,1},{90,0},{90,1},{90,0},{90,1}};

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
        case AUDIO_CUE_SFX_PLIP:   steps = CUE_SFX_PLIP;   len = 1; break;
        case AUDIO_CUE_SFX_CRACKLE:steps = CUE_SFX_CRACKLE;len = 1; break;
        case AUDIO_CUE_SFX_HEART:  steps = CUE_SFX_HEART;  len = 3; break;
        case AUDIO_CUE_SFX_PING:   steps = CUE_SFX_PING;   len = 1; break;
        case AUDIO_CUE_SFX_TRAIN:  steps = CUE_SFX_TRAIN;  len = 3; break;
        case AUDIO_CUE_SFX_THUNDER:steps = CUE_SFX_THUNDER;len = 9; break;
        case AUDIO_CUE_TUNE_0:     steps = CUE_TUNE_0;     len = 3; break;
        case AUDIO_CUE_TUNE_1:     steps = CUE_TUNE_1;     len = 7; break;
        case AUDIO_CUE_TUNE_2:     steps = CUE_TUNE_2;     len = 7; break;
        case AUDIO_CUE_TUNE_3:     steps = CUE_TUNE_3;     len = 1; break;
        case AUDIO_CUE_TUNE_4:     steps = CUE_TUNE_4;     len = 5; break;
        case AUDIO_CUE_TUNE_5:     steps = CUE_TUNE_5;     len = 5; break;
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
    switch (AL_GET_MODE(ext->al3_mode)) {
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
                            AL_SET_MODE(g_shared.snap.settings.al1_mode, 0u); // DAILY (preserve tune bits)
                        } else {
                            g_shared.snap.settings.al2_en = (uint8_t)en;
                            g_shared.snap.settings.al2_hour = (uint8_t)hh;
                            g_shared.snap.settings.al2_min = (uint8_t)mm;
                            AL_SET_MODE(g_shared.snap.settings.al2_mode, 0u); // DAILY (preserve tune bits)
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
                        mo >= 1 && mo <= 12 && dy >= 1 && dy <= 31 && sh >= 0 && sh < (int)SHOW_COUNT) {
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

// Return days in month m (1..12) for year 2000+y00.
static uint8_t dst_days_in_month(uint8_t y00, uint8_t m) {
    static const uint8_t DIM[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1u || m > 12u) return 30u;
    if (m == 2u && ((uint16_t)(2000u + y00) % 4u) == 0u) return 29u;
    return DIM[m - 1u];
}

// Return day-of-month (1..31) of the n-th Sunday (n=1..5; 0=last) in month m.
static uint8_t dst_sunday_dom(uint8_t y00, uint8_t m, uint8_t n) {
    uint8_t dim = dst_days_in_month(y00, m);
    uint8_t dow1 = calc_dow_ds3231((uint16_t)(2000u + y00), m, 1u); // 1=Sun..7=Sat
    uint8_t first_sun = (uint8_t)(1u + ((8u - dow1) % 7u));
    if (n == 0u) {
        uint8_t s = first_sun;
        while ((uint8_t)(s + 7u) <= dim) s = (uint8_t)(s + 7u);
        return s;
    }
    return (uint8_t)(first_sun + (n - 1u) * 7u);
}

// True when Daylight Saving Time (+1 h offset from standard RTC time) is active.
static bool dst_is_active(uint8_t mode, uint8_t y00, uint8_t m, uint8_t d, uint8_t h) {
    if (mode == DST_MODE_ON) return true;
    if (mode == DST_MODE_US) {
        // 2nd Sunday of March 02:00 -> 1st Sunday of November 01:00 std (02:00 DST)
        uint8_t mar_s = dst_sunday_dom(y00, 3u, 2u);
        uint8_t nov_s = dst_sunday_dom(y00, 11u, 1u);
        if (m > 3u && m < 11u) return true;
        if (m == 3u)  return (d > mar_s) || (d == mar_s && h >= 2u);
        if (m == 11u) return (d < nov_s) || (d == nov_s && h < 1u);
        return false;
    }
    if (mode == DST_MODE_EU) {
        // Last Sunday of March 01:00 -> Last Sunday of October 01:00
        uint8_t mar_s = dst_sunday_dom(y00, 3u, 0u);
        uint8_t oct_s = dst_sunday_dom(y00, 10u, 0u);
        if (m > 3u && m < 10u) return true;
        if (m == 3u)  return (d > mar_s) || (d == mar_s && h >= 1u);
        if (m == 10u) return (d < oct_s) || (d == oct_s && h < 1u);
        return false;
    }
    return false;
}

// Apply +1 h DST offset cleanly with midnight/month/year/DOW rollover.
static void apply_dst_local(uint8_t mode, uint8_t *y00, uint8_t *m, uint8_t *d,
                            uint8_t *dow, uint8_t *h) {
    if (!dst_is_active(mode, *y00, *m, *d, *h)) return;
    if (++(*h) >= 24u) {
        *h = 0u;
        *dow = (uint8_t)((*dow % 7u) + 1u);
        uint8_t dim = dst_days_in_month(*y00, *m);
        if (++(*d) > dim) {
            *d = 1u;
            if (++(*m) > 12u) {
                *m = 1u;
                *y00 = (uint8_t)((*y00 + 1u) % 100u);
            }
        }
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

                // Check Alarms & Snooze on minute boundary (using local DST time)
                uint8_t ly = rtc.year, lm = rtc.month, ld = rtc.date, ldow = rtc.day, lh = rtc.hour;
                apply_dst_local((uint8_t)EXT_GET_DST(g_shared.snap.ext), &ly, &lm, &ld, &ldow, &lh);
                g_shared.snap.hour  = lh;
                g_shared.snap.day   = ldow;
                g_shared.snap.date  = ld;
                g_shared.snap.month = lm;
                g_shared.snap.year  = ly;

                if (rtc.min != last_trig_min) {
                    last_trig_min = rtc.min;
                    bool al1_hit = g_shared.snap.settings.al1_en &&
                                   lh == g_shared.snap.settings.al1_hour &&
                                   rtc.min == g_shared.snap.settings.al1_min &&
                                   alarm_day_matches(AL_GET_MODE(g_shared.snap.settings.al1_mode), ldow);
                    bool al2_hit = g_shared.snap.settings.al2_en &&
                                   lh == g_shared.snap.settings.al2_hour &&
                                   rtc.min == g_shared.snap.settings.al2_min &&
                                   alarm_day_matches(AL_GET_MODE(g_shared.snap.settings.al2_mode), ldow);

                    if (al1_hit && AL_GET_MODE(g_shared.snap.settings.al1_mode) == 3) {
                        g_shared.snap.settings.al1_en = 0;
                        once_cfg = g_shared.snap.settings;
                        save_once_disable = true;
                    }
                    if (al2_hit && AL_GET_MODE(g_shared.snap.settings.al2_mode) == 3) {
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
        uint8_t al3_mode_snap = g_shared.snap.ext.al3_mode;
        clock_settings_t cfg_copy = g_shared.snap.settings;
        spin_unlock(g_lock, irq);

        if (cue != AUDIO_CUE_NONE && al_ring == 0) {
            cue_start(cue);
        }

        // Progressive 4-stage alarm ramp (gentle -> moderate -> firm -> urgent, 3-min max)
        // Or gentle Alarm 3 reminder (soft double-pip every 30 s, 5-min max)
        if (al_ring != 0) {
            uint8_t tune_id = 0u;
            if (al_ring == 1u)      tune_id = AL_GET_TUNE(cfg_copy.al1_mode);
            else if (al_ring == 2u) tune_id = AL_GET_TUNE(cfg_copy.al2_mode);
            else if (al_ring == 3u) tune_id = AL_GET_TUNE(al3_mode_snap);
            if (tune_id >= AL_TUNE_COUNT) tune_id = 0u;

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
                    cue_start((audio_cue_t)(AUDIO_CUE_TUNE_0 + tune_id));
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
                    switch (tune_id) {
                        case 1u: { // CASIO: 4x (60ms ON, 60ms OFF), then 500ms OFF
                            uint32_t p = elapsed % 980u;
                            buzz_on = (p < 480u) && ((p % 120u) < 60u);
                        } break;
                        case 2u: { // SOS: 3x70 (gap 70), 3x200 (gap 70), 3x70 (gap 70), rest OFF
                            uint32_t p = elapsed % 2200u;
                            buzz_on = (p < 70u) || (p >= 140u && p < 210u) || (p >= 280u && p < 350u) ||
                                      (p >= 420u && p < 620u) || (p >= 690u && p < 890u) || (p >= 960u && p < 1160u) ||
                                      (p >= 1230u && p < 1300u) || (p >= 1370u && p < 1440u) || (p >= 1510u && p < 1580u);
                        } break;
                        case 3u: { // PULSE
                            buzz_on = (elapsed % 1000u) < 120u;
                        } break;
                        case 4u: { // GALLOP
                            uint32_t p = elapsed % 780u;
                            buzz_on = (p < 50u) || (p >= 100u && p < 150u) || (p >= 200u && p < 380u);
                        } break;
                        case 5u: { // URGENT
                            buzz_on = (elapsed % 180u) < 90u;
                        } break;
                        default: { // 0: RAMP (4-stage progressive)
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
                        } break;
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
