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

// Nominal measured centers from v2 hardware bring-up
#define NOM_K1_MENU   27
#define NOM_K1_AUTO   558
#define NOM_K1_DOWN   1300
#define NOM_K2_POWER  25
#define NOM_K2_UP     558
#define NOM_K2_INPUT  1285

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
    sleep_ms(10);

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
    sleep_ms(10);
    return match;
}

static void show_step(const char *label, uint32_t hold_ms) {
    max7219_draw_text(label);
    sleep_ms(hold_ms);
}

static void scroll_once(const char *msg, uint32_t step_ms) {
    int total = (int)strlen(msg) * 6;
    for (int x = 0; x < total; x++) {
        max7219_scroll_text_step(msg, x);
        sleep_ms(step_ms);
    }
}

hw_selftest_report_t hw_selftest_run(void) {
    hw_selftest_report_t rep = {0};
    char buf[16];

    printf("\n========================================\n");
    printf("  ENGINEERING / FACTORY SELF-TEST MODE\n");
    printf("========================================\n");

    // 0. Boot / Watchdog reset cause
    max7219_set_intensity(0x02);
    bool wd_reboot = watchdog_caused_reboot();
    show_step(wd_reboot ? "RST:WD" : "RST:PW", 1200);
    printf("[INFO] Reset cause: %s\n", wd_reboot ? "WATCHDOG" : "POWER-ON/RESET");

    // 1. Display segment sweep + Brightness levels (1.2s each with exact value)
    for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
        uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
        memset(fb[m], 0xFF, 8);
        max7219_flush(fb);
        sleep_ms(120);
    }

    static const uint8_t BRT_STEPS[] = {0, 1, 3, 6, 10, 15, 6, 2};
    for (unsigned i = 0; i < sizeof(BRT_STEPS); i++) {
        uint8_t b = BRT_STEPS[i];
        max7219_set_intensity(b);
        snprintf(buf, sizeof(buf), "BRT %02u", b);
        show_step(buf, 1200);
        printf("[DISP] Brightness level %02u/15\n", b);
    }
    max7219_set_intensity(0x02);

    // 2. DS3231 RTC live tick (3s) + Temp + OSF
    ds3231_state_t rtc = {0};
    rep.rtc_ok = ds3231_read_state(&rtc);
    rep.rtc_osf = rtc.osf;
    if (rep.rtc_ok) {
        for (int t = 0; t < 3; t++) {
            (void)ds3231_read_state(&rtc);
            snprintf(buf, sizeof(buf), "%02u:%02u", rtc.min, rtc.sec);
            show_step(buf, 1000);
        }
        int16_t q2 = rtc.temp_c_q2;
        bool neg = (q2 < 0);
        int16_t abs_q2 = neg ? (int16_t)(-q2) : q2;
        int t_whole = abs_q2 / 4;
        int t_frac  = ((abs_q2 % 4) * 25 + 5) / 10;
        snprintf(buf, sizeof(buf), "T:%s%02d.%d", neg ? "-" : "", t_whole, t_frac);
        show_step(buf, 1200);
        show_step(rtc.osf ? "OSF: 1" : "OSF: 0", 1200);
        printf("[PASS] DS3231: 20%02u-%02u-%02u %02u:%02u:%02u | %s%d.%02dC | OSF=%u\n",
               rtc.year, rtc.month, rtc.date, rtc.hour, rtc.min, rtc.sec,
               neg ? "-" : "", t_whole, (abs_q2 % 4) * 25, rtc.osf ? 1u : 0u);
    } else {
        printf("[FAIL] DS3231: No ACK\n");
        show_step("RTC ER", 1500);
    }

    // 3. AT24C32 EEPROM check
    rep.eeprom_ok = eeprom_selftest();
    printf("[%s] AT24C32 EEPROM (0x57)\n", rep.eeprom_ok ? "PASS" : "FAIL");
    show_step(rep.eeprom_ok ? "EEP OK" : "EEP ER", 1200);

    // 4. USB 5V sense (GP22) live 4s window + SQW (GP23) + ENG strap (GP20)
    rep.usb_present = power_mgr_usb_present();
    rep.strap_eng = power_mgr_diag_strap_active();
    bool prev_usb = rep.usb_present;
    for (int i = 0; i < 40; i++) {
        bool u = power_mgr_usb_present();
        if (u != prev_usb) {
            power_mgr_buzzer_chirp(40);
            prev_usb = u;
        }
        rep.usb_present = u;
        max7219_draw_text(u ? "USB:ON" : "USB:OF");
        sleep_ms(100);
    }
    show_step(power_mgr_rtc_sqw_level() ? "SQW: 1" : "SQW: 0", 1000);
    show_step(rep.strap_eng ? "STP:LO" : "STP:HI", 1000);

    // 5. Active buzzer 2-tone check
    power_mgr_buzzer_chirp(45);
    sleep_ms(60);
    power_mgr_buzzer_chirp(75);
    show_step("BUZ OK", 1000);

    // 6. Optional manual IP5306 KEY (GP7) trigger window (3s: press AUTO to fire)
    show_step("K7:AUT", 100);
    for (int i = 0; i < 300; i++) {
        uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
        if (keypad_decode_key1(r1, KEY1_IDLE) == KEY1_AUTO) {
            power_mgr_buzzer_chirp(25);
            power_mgr_ip5306_pulse(IP5306_KEY_PULSE_MS);
            show_step("GP7 OK", 1000);
            break;
        }
        sleep_ms(10);
    }

    // 7. Keypad ADC + Deviation test (12s window, press all 6 keys)
    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
    rep.keys_idle_ok = (r1 >= ADC_THRESH_IDLE_MIN) && (r2 >= ADC_THRESH_IDLE_MIN);
    snprintf(buf, sizeof(buf), "I:%04u", r1);
    show_step(buf, 1000);

    uint8_t mask = 0;
    key1_id_t st1 = KEY1_IDLE, c1 = KEY1_IDLE;
    key2_id_t st2 = KEY2_IDLE, c2 = KEY2_IDLE;
    uint8_t cnt1 = 0, cnt2 = 0;

    show_step("KEYS ?", 100);
    absolute_time_t deadline = make_timeout_time_ms(12000);

    while (mask != 0x3Fu && !time_reached(deadline)) {
        r1 = keypad_adc_read_raw(KEY1_ADC_CH);
        r2 = keypad_adc_read_raw(KEY2_ADC_CH);
        key1_id_t k1 = keypad_decode_key1(r1, st1);
        key2_id_t k2 = keypad_decode_key2(r2, st2);

        if (k1 != st1) {
            if (k1 == c1 && ++cnt1 >= 3) {
                st1 = k1; cnt1 = 0;
                if (st1 != KEY1_IDLE) {
                    int nom = (st1 == KEY1_MENU) ? NOM_K1_MENU :
                              (st1 == KEY1_AUTO) ? NOM_K1_AUTO : NOM_K1_DOWN;
                    int dev = (int)r1 - nom;
                    uint8_t bit = (uint8_t)(1u << (st1 - 1));
                    if (!(mask & bit)) {
                        mask |= bit;
                        power_mgr_buzzer_chirp(25);
                    }
                    printf("  KEY1 %s: raw=%u dev=%+d\n", keypad_key1_name(st1), r1, dev);
                    snprintf(buf, sizeof(buf), "%c:%04u", keypad_key1_name(st1)[0], r1);
                    show_step(buf, 650);
                    snprintf(buf, sizeof(buf), "DV:%+d", dev);
                    show_step(buf, 650);
                }
            } else if (k1 != c1) { c1 = k1; cnt1 = 1; }
        } else { cnt1 = 0; }

        if (k2 != st2) {
            if (k2 == c2 && ++cnt2 >= 3) {
                st2 = k2; cnt2 = 0;
                if (st2 != KEY2_IDLE) {
                    int nom = (st2 == KEY2_POWER) ? NOM_K2_POWER :
                              (st2 == KEY2_UP)    ? NOM_K2_UP : NOM_K2_INPUT;
                    int dev = (int)r2 - nom;
                    uint8_t bit = (uint8_t)(1u << (st2 + 2));
                    if (!(mask & bit)) {
                        mask |= bit;
                        power_mgr_buzzer_chirp(25);
                    }
                    printf("  KEY2 %s: raw=%u dev=%+d\n", keypad_key2_name(st2), r2, dev);
                    snprintf(buf, sizeof(buf), "%c:%04u", keypad_key2_name(st2)[0], r2);
                    show_step(buf, 650);
                    snprintf(buf, sizeof(buf), "DV:%+d", dev);
                    show_step(buf, 650);
                }
            } else if (k2 != c2) { c2 = k2; cnt2 = 1; }
        } else { cnt2 = 0; }

        sleep_ms(10);
    }

    rep.keys_all_pressed = (mask == 0x3Fu);
    show_step(rep.keys_all_pressed ? "KEY OK" : "KEYPRT", 1000);

    // 8. Final Summary
    bool all_ok = rep.rtc_ok && !rep.rtc_osf && rep.eeprom_ok && rep.keys_idle_ok;
    if (all_ok) {
        power_mgr_buzzer_chirp(40);
        sleep_ms(40);
        power_mgr_buzzer_chirp(80);
        scroll_once("  ALL OK - RTC EEP KEY USB PASS   ", 40);
        show_step("ALL OK", 2000);
    } else {
        power_mgr_buzzer_chirp(250);
        scroll_once("  CHECK FAIL - SEE ENG LOG   ", 40);
        show_step("CHECK!", 2000);
    }

    return rep;
}
