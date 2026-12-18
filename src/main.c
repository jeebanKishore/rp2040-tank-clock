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
