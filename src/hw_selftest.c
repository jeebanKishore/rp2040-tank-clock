// ============================================================================
// hw_selftest.c — Interactive factory/engineering hardware self-test suite
// ============================================================================
// Triggered by grounding GP20 at boot, selecting SETTINGS -> HARDWARE TEST,
// or sending TEST over USB serial.
// Interactive checks with user confirmation:
//   1. Guided 6-key ADC keypad test + idle check
//   2. All-320-pixel LED & brightness test + user confirmation
//   3. Buzzer random beep-count quiz (2..5 beeps)
//   4. DS3231 RTC date/time/temp/OSF display + user confirmation
//   5. AT24C32 EEPROM non-destructive R/W + 1 Hz SQW edge check
//   6. Interactive USB plug-out & plug-in detection test
// ============================================================================

#include "hw_selftest.h"
#include "config.h"
#include "ds3231.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "power_mgr.h"
#include <stdio.h>
#include <string.h>
#include "hardware/i2c.h"
#include "hardware/watchdog.h"
#include "pico/stdlib.h"

#define SELFTEST_EEPROM_ADDR 0x0FF0u

#define NOM_K1_MENU   27
#define NOM_K1_AUTO   558
#define NOM_K1_DOWN   1300
#define NOM_K2_POWER  25
#define NOM_K2_UP     558
#define NOM_K2_INPUT  1285

typedef enum {
    ENG_NONE = 0,
    ENG_MENU,
    ENG_AUTO,
    ENG_DOWN,
    ENG_POWER,
    ENG_UP,
    ENG_INPUT
} eng_btn_t;

// Sleep while feeding the hardware watchdog so interactive prompts never reset.
static void sleep_wdt_ms(uint32_t ms) {
    while (ms > 0) {
        uint32_t step = (ms > 20u) ? 20u : ms;
        sleep_ms(step);
        watchdog_update();
        ms -= step;
    }
}

// Non-destructive 4-byte AT24C32 read/write/verify/restore test at 0x0FF0.
static bool eeprom_selftest(void) {
    uint8_t addr_buf[2] = {(uint8_t)(SELFTEST_EEPROM_ADDR >> 8),
                           (uint8_t)(SELFTEST_EEPROM_ADDR & 0xFFu)};
    uint8_t orig[4] = {0};

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr_buf, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, orig, 4, false,
                            RTC_I2C_TIMEOUT_US) != 4) {
        return false;
    }

    uint8_t wr[6] = {addr_buf[0], addr_buf[1], 0xA5, 0x5A, 0x3C, 0xC3};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, wr, 6, false,
                             RTC_I2C_TIMEOUT_US) != 6) {
        return false;
    }
    sleep_wdt_ms(10);

    uint8_t rd[4] = {0};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr_buf, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, rd, 4, false,
                            RTC_I2C_TIMEOUT_US) != 4) {
        return false;
    }
    bool match = (memcmp(&wr[2], rd, 4) == 0);

    uint8_t restore[6] = {addr_buf[0], addr_buf[1], orig[0], orig[1], orig[2], orig[3]};
    (void)i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, restore, 6, false,
                               RTC_I2C_TIMEOUT_US);
    sleep_wdt_ms(10);
    return match;
}

static void show_step(const char *label, uint32_t hold_ms) {
    max7219_draw_text(label);
    sleep_wdt_ms(hold_ms);
}

static void scroll_once(const char *msg, uint32_t step_ms) {
    int total = (int)strlen(msg) * 6;
    for (int x = 0; x < total; x++) {
        max7219_scroll_text_step(msg, x);
        sleep_wdt_ms(step_ms);
    }
}

// Debounced keypad edge detector for interactive self-test (called every ~10 ms).
static eng_btn_t eng_poll_btn_edge(uint16_t *out_raw) {
    static key1_id_t st1 = KEY1_IDLE, c1 = KEY1_IDLE;
    static key2_id_t st2 = KEY2_IDLE, c2 = KEY2_IDLE;
    static uint8_t cnt1 = 0, cnt2 = 0;

    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
    key1_id_t k1 = keypad_decode_key1(r1, st1);
    key2_id_t k2 = keypad_decode_key2(r2, st2);

    eng_btn_t pressed = ENG_NONE;
    if (k1 != st1) {
        if (k1 == c1 && ++cnt1 >= 3) {
            st1 = k1; cnt1 = 0;
            if (st1 == KEY1_MENU) pressed = ENG_MENU;
            else if (st1 == KEY1_AUTO) pressed = ENG_AUTO;
            else if (st1 == KEY1_DOWN) pressed = ENG_DOWN;
            if (pressed != ENG_NONE && out_raw) *out_raw = r1;
        } else if (k1 != c1) { c1 = k1; cnt1 = 1; }
    } else { cnt1 = 0; }

    if (k2 != st2) {
        if (k2 == c2 && ++cnt2 >= 3) {
            st2 = k2; cnt2 = 0;
            if (pressed == ENG_NONE) {
                if (st2 == KEY2_POWER) pressed = ENG_POWER;
                else if (st2 == KEY2_UP) pressed = ENG_UP;
                else if (st2 == KEY2_INPUT) pressed = ENG_INPUT;
                if (pressed != ENG_NONE && out_raw) *out_raw = r2;
            }
        } else if (k2 != c2) { c2 = k2; cnt2 = 1; }
    } else { cnt2 = 0; }

    return pressed;
}

// Wait until all keys are released so previous presses don't leak into next prompt.
static void eng_wait_release(void) {
    for (int i = 0; i < 100; i++) {
        uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
        uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
        (void)eng_poll_btn_edge(NULL);
        if (r1 >= ADC_THRESH_IDLE_MIN && r2 >= ADC_THRESH_IDLE_MIN) {
            sleep_wdt_ms(30);
            break;
        }
        sleep_wdt_ms(15);
    }
}

// Scroll or show prompt until any button is pressed or timeout_ms expires.
static eng_btn_t eng_prompt_wait(const char *msg, uint32_t timeout_ms, uint16_t *out_raw) {
    eng_wait_release();
    int len = (int)strlen(msg);
    bool scroll = (len * 6 > 40);
    int total = (len + 4) * 6;
    int px = 0;
    uint32_t last_scroll_ms = to_ms_since_boot(get_absolute_time());
    absolute_time_t deadline = make_timeout_time_ms(timeout_ms);

    if (!scroll) max7219_draw_text(msg);

    while (!time_reached(deadline)) {
        watchdog_update();
        if (scroll) {
            uint32_t now = to_ms_since_boot(get_absolute_time());
            if ((uint32_t)(now - last_scroll_ms) >= 42u) {
                last_scroll_ms = now;
                max7219_scroll_text_step(msg, px);
                px = (px + 1) % total;
            }
        }
        eng_btn_t b = eng_poll_btn_edge(out_raw);
        if (b != ENG_NONE) {
            power_mgr_buzzer_chirp(20);
            return b;
        }
        sleep_ms(10);
    }
    return ENG_NONE;
}

// Ask yes/no confirmation: INPUT = YES, MENU = NO, AUTO = replay.
static bool eng_ask_yn(const char *prompt, bool *out_replay) {
    if (out_replay) *out_replay = false;
    eng_btn_t b = eng_prompt_wait(prompt, 30000u, NULL);
    if (b == ENG_AUTO && out_replay) {
        *out_replay = true;
        return false;
    }
    return (b == ENG_INPUT);
}

// Run the full interactive engineering self-test sequence and return report.
hw_selftest_report_t hw_selftest_run(void) {
    hw_selftest_report_t rep = {0};
    char buf[36];

    printf("\n========================================\n");
    printf("  INTERACTIVE ENGINEERING SELF-TEST\n");
    printf("========================================\n");

    max7219_set_intensity(0x02);
    bool wd_reboot = watchdog_caused_reboot();
    show_step(wd_reboot ? "RST:WD" : "RST:PW", 900);
    printf("[INFO] Reset cause: %s\n", wd_reboot ? "WATCHDOG" : "POWER-ON/RESET");

    // 1. Guided Keypad ADC + Deviation test (proves all 6 buttons first)
    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
    rep.keys_idle_ok = (r1 >= ADC_THRESH_IDLE_MIN) && (r2 >= ADC_THRESH_IDLE_MIN);
    snprintf(buf, sizeof(buf), "I:%04u", r1);
    show_step(buf, 800);

    static const struct {
        eng_btn_t   expected;
        const char *prompt;
        int         nominal;
        char        tag;
    } KEY_STEPS[6] = {
        { ENG_MENU,  "PRS MENU",  NOM_K1_MENU,  'M' },
        { ENG_AUTO,  "PRS AUTO",  NOM_K1_AUTO,  'A' },
        { ENG_DOWN,  "PRS DOWN",  NOM_K1_DOWN,  'D' },
        { ENG_POWER, "PRS PWR",   NOM_K2_POWER, 'P' },
        { ENG_UP,    "PRS UP",    NOM_K2_UP,    'U' },
        { ENG_INPUT, "PRS INP",   NOM_K2_INPUT, 'I' },
    };

    uint8_t key_mask = 0;
    for (int i = 0; i < 6; i++) {
        uint16_t raw = 0;
        eng_btn_t got = eng_prompt_wait(KEY_STEPS[i].prompt, 10000u, &raw);
        if (got == KEY_STEPS[i].expected) {
            key_mask |= (uint8_t)(1u << i);
            int dev = (int)raw - KEY_STEPS[i].nominal;
            printf("  [PASS] KEY %c: raw=%u dev=%+d\n", KEY_STEPS[i].tag, raw, dev);
            snprintf(buf, sizeof(buf), "%c:%04u", KEY_STEPS[i].tag, raw);
            show_step(buf, 550);
            snprintf(buf, sizeof(buf), "DV:%+d", dev);
            show_step(buf, 550);
        } else {
            printf("  [FAIL] KEY %c: got=%d\n", KEY_STEPS[i].tag, (int)got);
            snprintf(buf, sizeof(buf), "%c ERR", KEY_STEPS[i].tag);
            show_step(buf, 700);
        }
    }
    rep.keys_all_pressed = (key_mask == 0x3Fu);
    show_step(rep.keys_all_pressed ? "KEY OK" : "KEY ER", 900);

    // 2. All-pixels lit & brightness sweep + user confirmation
    bool disp_ok = false;
    bool replay = true;
    while (replay) {
        replay = false;
        uint8_t all_on[MAX7219_NUM_MODULES][8];
        memset(all_on, 0xFF, sizeof(all_on));
        max7219_set_intensity(0x03);
        max7219_flush(all_on);
        sleep_wdt_ms(1400);

        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
            memset(fb[m], 0xFF, 8);
            max7219_flush(fb);
            sleep_wdt_ms(140);
        }
        static const uint8_t BRT_STEPS[] = {1, 6, 15, 2};
        for (unsigned i = 0; i < sizeof(BRT_STEPS); i++) {
            max7219_set_intensity(BRT_STEPS[i]);
            snprintf(buf, sizeof(buf), "BRT %02u", BRT_STEPS[i]);
            show_step(buf, 650);
        }
        max7219_set_intensity(0x02);
        disp_ok = eng_ask_yn("  ALL PIXELS OK? INP=Y MNU=N AUT=RE  ", &replay);
    }
    printf("[%s] Display all-pixels confirmation\n", disp_ok ? "PASS" : "FAIL");
    show_step(disp_ok ? "DSP OK" : "DSP ER", 800);

    // 3. Buzzer interactive beep-count quiz (2..5 beeps)
    bool buz_ok = false;
    replay = true;
    while (replay) {
        replay = false;
        uint8_t n_beeps = (uint8_t)(2u + (time_us_32() % 4u));
        show_step("LISTEN", 450);
        for (uint8_t b = 0; b < n_beeps; b++) {
            power_mgr_buzzer_chirp(70);
            sleep_wdt_ms(220);
        }

        uint8_t ans = 3;
        eng_wait_release();
        absolute_time_t dl = make_timeout_time_ms(20000u);
        while (!time_reached(dl)) {
            watchdog_update();
            snprintf(buf, sizeof(buf), "BEP:%u?", ans);
            max7219_draw_text(buf);
            eng_btn_t b = eng_poll_btn_edge(NULL);
            if (b == ENG_UP && ans < 6u) {
                ans++;
                power_mgr_buzzer_chirp(15);
            } else if (b == ENG_DOWN && ans > 0u) {
                ans--;
                power_mgr_buzzer_chirp(15);
            } else if (b == ENG_MENU) {
                replay = true;
                break;
            } else if (b == ENG_INPUT) {
                buz_ok = (ans == n_beeps);
                break;
            }
            sleep_ms(10);
        }
    }
    printf("[%s] Buzzer count quiz\n", buz_ok ? "PASS" : "FAIL");
    show_step(buz_ok ? "BUZ OK" : "BUZ ER", 900);

    // 4. DS3231 RTC live date, time, temp, OSF + user confirmation
    ds3231_state_t rtc = {0};
    rep.rtc_ok = ds3231_read_state(&rtc);
    rep.rtc_osf = rtc.osf;
    bool rtc_user_ok = false;
    if (rep.rtc_ok) {
        snprintf(buf, sizeof(buf), "%02u-%02u", rtc.date, rtc.month);
        show_step(buf, 1000);
        snprintf(buf, sizeof(buf), "20%02u", rtc.year);
        show_step(buf, 800);
        for (int t = 0; t < 2; t++) {
            (void)ds3231_read_state(&rtc);
            snprintf(buf, sizeof(buf), "%02u:%02u", rtc.hour, rtc.min);
            show_step(buf, 900);
        }
        int16_t q2 = rtc.temp_c_q2;
        bool neg = (q2 < 0);
        int16_t abs_q2 = neg ? (int16_t)(-q2) : q2;
        snprintf(buf, sizeof(buf), "T:%s%02d.%d", neg ? "-" : "", abs_q2 / 4, ((abs_q2 % 4) * 25 + 5) / 10);
        show_step(buf, 900);
        show_step(rtc.osf ? "OSF: 1" : "OSF: 0", 900);
        rtc_user_ok = eng_ask_yn("  RTC DATE/TIME OK? INP=Y MNU=N  ", NULL);
        printf("[%s] DS3231: 20%02u-%02u-%02u %02u:%02u:%02u | OSF=%u | user=%u\n",
               (rep.rtc_ok && rtc_user_ok) ? "PASS" : "FAIL",
               rtc.year, rtc.month, rtc.date, rtc.hour, rtc.min, rtc.sec,
               rtc.osf ? 1u : 0u, rtc_user_ok ? 1u : 0u);
    } else {
        printf("[FAIL] DS3231: No ACK\n");
        show_step("RTC ER", 1200);
    }

    // 5. AT24C32 EEPROM & 1 Hz SQW pulse check
    rep.eeprom_ok = eeprom_selftest();
    printf("[%s] AT24C32 EEPROM (0x57)\n", rep.eeprom_ok ? "PASS" : "FAIL");
    show_step(rep.eeprom_ok ? "EEP OK" : "EEP ER", 900);

    bool sqw0 = false, sqw1 = false;
    for (int i = 0; i < 130; i++) {
        if (power_mgr_rtc_sqw_level()) sqw1 = true;
        else sqw0 = true;
        if (sqw0 && sqw1) break;
        sleep_wdt_ms(10);
    }
    bool sqw_ok = (sqw0 && sqw1) || !power_mgr_usb_present();
    show_step((sqw0 && sqw1) ? "SQW OK" : (sqw1 ? "SQW: 1" : "SQW: 0"), 900);

    // 6. Interactive USB plug-out & plug-in test
    rep.usb_present = power_mgr_usb_present();
    rep.strap_eng = power_mgr_diag_strap_active();
    bool usb_test_ok = true;
    for (int phase = 0; phase < 2; phase++) {
        bool want_usb = (phase == 0) ? !rep.usb_present : rep.usb_present;
        const char *prompt = want_usb ? "  PLUG USB IN (MNU=SKIP)  "
                                      : "  UNPLUG USB (MNU=SKIP)  ";
        eng_wait_release();
        int len = (int)strlen(prompt);
        int total = (len + 4) * 6;
        int px = 0;
        uint32_t last_sc = to_ms_since_boot(get_absolute_time());
        absolute_time_t dl = make_timeout_time_ms(15000u);
        bool phase_ok = false;

        while (!time_reached(dl)) {
            watchdog_update();
            if (power_mgr_usb_present() == want_usb) {
                power_mgr_buzzer_chirp(50);
                phase_ok = true;
                break;
            }
            uint32_t now = to_ms_since_boot(get_absolute_time());
            if ((uint32_t)(now - last_sc) >= 40u) {
                last_sc = now;
                max7219_scroll_text_step(prompt, px);
                px = (px + 1) % total;
            }
            if (eng_poll_btn_edge(NULL) == ENG_MENU) {
                break;
            }
            sleep_ms(10);
        }
        if (!phase_ok) usb_test_ok = false;
        show_step(phase_ok ? (want_usb ? "USB IN" : "USB OF") : "USB SK", 700);
    }
    rep.usb_present = power_mgr_usb_present();

    // 7. Final Summary
    bool all_ok = rep.rtc_ok && !rep.rtc_osf && rtc_user_ok &&
                  rep.eeprom_ok && sqw_ok && rep.keys_idle_ok &&
                  rep.keys_all_pressed && disp_ok && buz_ok && usb_test_ok;

    if (all_ok) {
        power_mgr_buzzer_chirp(40);
        sleep_wdt_ms(40);
        power_mgr_buzzer_chirp(80);
        scroll_once("  ALL PASS - KEY DSP BUZ RTC EEP USB  ", 36);
        show_step("ALL OK", 1500);
    } else {
        power_mgr_buzzer_chirp(220);
        snprintf(buf, sizeof(buf), "FAIL:%s%s%s%s%s%s",
                 rep.keys_all_pressed ? "" : " KEY",
                 disp_ok ? "" : " DSP",
                 buz_ok ? "" : " BUZ",
                 (rep.rtc_ok && !rep.rtc_osf && rtc_user_ok) ? "" : " RTC",
                 rep.eeprom_ok ? "" : " EEP",
                 usb_test_ok ? "" : " USB");
        scroll_once(buf, 40);
        show_step("CHECK!", 1500);
    }

    printf("[SUMMARY] all_ok=%u | KEY=%u DSP=%u BUZ=%u RTC=%u EEP=%u USB=%u\n",
           all_ok ? 1u : 0u, rep.keys_all_pressed ? 1u : 0u, disp_ok ? 1u : 0u,
           buz_ok ? 1u : 0u, (rep.rtc_ok && !rep.rtc_osf && rtc_user_ok) ? 1u : 0u,
           rep.eeprom_ok ? 1u : 0u, usb_test_ok ? 1u : 0u);
    printf("========================================\n\n");
    return rep;
}
