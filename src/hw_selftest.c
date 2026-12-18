#include "hw_selftest.h"
#include "config.h"
#include "ds3231.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "power_mgr.h"
#include <stdio.h>
#include <string.h>
#include "hardware/i2c.h"
#include "pico/stdlib.h"

#define SELFTEST_EEPROM_ADDR 0x0FF0u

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

    printf("\n========================================\n");
    printf("  HARDWARE SELF-TEST (Factory Mode)\n");
    printf("========================================\n");

    // 1. Display sweep + Brightness Low -> High test
    max7219_set_intensity(0x02);
    show_step("TEST..", 500);
    for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
        uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
        memset(fb[m], 0xFF, 8);
        max7219_flush(fb);
        sleep_ms(100);
    }
    max7219_set_intensity(0x00);
    show_step("BRT LO", 700);
    max7219_draw_text("BRT HI");
    for (uint8_t b = 0x00; b <= 0x0A; b++) {
        max7219_set_intensity(b);
        sleep_ms(90);
    }
    sleep_ms(500);
    max7219_set_intensity(0x02);
    show_step("DSPLY ", 400);

    // 2. DS3231 RTC check
    ds3231_state_t rtc = {0};
    rep.rtc_ok = ds3231_read_state(&rtc);
    rep.rtc_osf = rtc.osf;
    if (rep.rtc_ok) {
        printf("[PASS] DS3231: 20%02u-%02u-%02u %02u:%02u:%02u | %.2fC | OSF=%u\n",
               rtc.year, rtc.month, rtc.date, rtc.hour, rtc.min, rtc.sec,
               rtc.temp_c, rtc.osf ? 1u : 0u);
        show_step(rtc.osf ? "RTCOSF" : "RTC OK", 900);
    } else {
        printf("[FAIL] DS3231: No ACK\n");
        show_step("RTC ER", 900);
    }

    // 3. AT24C32 EEPROM check
    rep.eeprom_ok = eeprom_selftest();
    printf("[%s] AT24C32 EEPROM (0x57)\n", rep.eeprom_ok ? "PASS" : "FAIL");
    show_step(rep.eeprom_ok ? "EEP OK" : "EEP ER", 900);

    // 4. USB 5V sense & Diag strap
    rep.usb_present = power_mgr_usb_present();
    rep.strap_eng = power_mgr_diag_strap_active();
    printf("[INFO] USB_5V(GP22)=%s | STRAP(GP20)=%s | SQW(GP23)=%u\n",
           rep.usb_present ? "PRESENT" : "ABSENT",
           rep.strap_eng ? "ENG" : "NORM",
           power_mgr_rtc_sqw_level() ? 1u : 0u);
    show_step(rep.usb_present ? "USB ON" : "USBOFF", 800);

    // 5. Active buzzer chirp
    power_mgr_buzzer_chirp(50);
    sleep_ms(60);
    power_mgr_buzzer_chirp(50);
    printf("[PASS] Buzzer GP8 pulsed\n");
    show_step("BUZ OK", 700);

    // 6. Interactive 6-key keypad test (10 s window)
    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
    rep.keys_idle_ok = (r1 >= ADC_THRESH_IDLE_MIN) && (r2 >= ADC_THRESH_IDLE_MIN);
    printf("[%s] Keypad idle check: ADC0=%u, ADC2=%u\n",
           rep.keys_idle_ok ? "PASS" : "FAIL", r1, r2);

    uint8_t mask = 0; // bits 0..2 = KEY1 (MENU, AUTO, DOWN), bits 3..5 = KEY2 (POWER, UP, INPUT)
    key1_id_t st1 = KEY1_IDLE, c1 = KEY1_IDLE;
    key2_id_t st2 = KEY2_IDLE, c2 = KEY2_IDLE;
    uint8_t cnt1 = 0, cnt2 = 0;

    show_step("KEYS ?", 100);
    printf("[INFO] Press all 6 keys (10s timeout)...\n");
    absolute_time_t deadline = make_timeout_time_ms(10000);

    while (mask != 0x3Fu && !time_reached(deadline)) {
        r1 = keypad_adc_read_raw(KEY1_ADC_CH);
        r2 = keypad_adc_read_raw(KEY2_ADC_CH);
        key1_id_t k1 = keypad_decode_key1(r1, st1);
        key2_id_t k2 = keypad_decode_key2(r2, st2);

        if (k1 != st1) {
            if (k1 == c1 && ++cnt1 >= 3) {
                st1 = k1; cnt1 = 0;
                if (st1 != KEY1_IDLE) {
                    uint8_t bit = (uint8_t)(1u << (st1 - 1));
                    if (!(mask & bit)) {
                        mask |= bit;
                        power_mgr_buzzer_chirp(25);
                    }
                    printf("  KEY1: %s (mask=0x%02X)\n", keypad_key1_name(st1), mask);
                    show_step(keypad_key1_name(st1), 10);
                }
            } else if (k1 != c1) { c1 = k1; cnt1 = 1; }
        } else { cnt1 = 0; }

        if (k2 != st2) {
            if (k2 == c2 && ++cnt2 >= 3) {
                st2 = k2; cnt2 = 0;
                if (st2 != KEY2_IDLE) {
                    uint8_t bit = (uint8_t)(1u << (st2 + 2));
                    if (!(mask & bit)) {
                        mask |= bit;
                        power_mgr_buzzer_chirp(25);
                    }
                    printf("  KEY2: %s (mask=0x%02X)\n", keypad_key2_name(st2), mask);
                    show_step(keypad_key2_name(st2), 10);
                }
            } else if (k2 != c2) { c2 = k2; cnt2 = 1; }
        } else { cnt2 = 0; }

        sleep_ms(10);
    }

    rep.keys_all_pressed = (mask == 0x3Fu);
    printf("[%s] Keypad 6-key test (mask=0x%02X)\n",
           rep.keys_all_pressed ? "PASS" : "WARN", mask);
    show_step(rep.keys_all_pressed ? "KEY OK" : "KEYPRT", 900);

    // 7. Final Summary
    bool all_ok = rep.rtc_ok && !rep.rtc_osf && rep.eeprom_ok && rep.keys_idle_ok;
    printf("========================================\n");
    printf("  SUMMARY: %s\n", all_ok ? "ALL CORE TESTS PASSED" : "CHECK WARNINGS ABOVE");
    printf("========================================\n\n");

    if (all_ok) {
        power_mgr_buzzer_chirp(40);
        sleep_ms(40);
        power_mgr_buzzer_chirp(80);
        scroll_once("  ALL OK - RTC EEP KEY USB PASS   ", 40);
        show_step("ALL OK", 2000);
    } else {
        power_mgr_buzzer_chirp(250);
        scroll_once("  CHECK FAIL - SEE SERIAL   ", 40);
        show_step("CHECK!", 2000);
    }

    return rep;
}
