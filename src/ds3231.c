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

    // Single 19-byte burst read (0x00..0x12): time, status (0x0F), temperature (0x11..0x12)
    uint8_t reg = 0x00;
    uint8_t regs[0x13] = {0};

    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    if (i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, regs, sizeof(regs), false,
                            RTC_I2C_TIMEOUT_US) != (int)sizeof(regs)) {
        return false;
    }

    out->sec   = bcd_to_bin(regs[0x00] & 0x7Fu);
    out->min   = bcd_to_bin(regs[0x01] & 0x7Fu);
    if (regs[0x02] & 0x40u) {
        uint8_t hr12 = bcd_to_bin(regs[0x02] & 0x1Fu);
        bool pm = (regs[0x02] & 0x20u) != 0;
        out->hour = (hr12 == 12) ? (pm ? 12 : 0) : (pm ? (uint8_t)(hr12 + 12) : hr12);
    } else {
        out->hour = bcd_to_bin(regs[0x02] & 0x3Fu);
    }
    out->day   = bcd_to_bin(regs[0x03] & 0x07u);
    out->date  = bcd_to_bin(regs[0x04] & 0x3Fu);
    out->month = bcd_to_bin(regs[0x05] & 0x1Fu);
    out->year  = bcd_to_bin(regs[0x06]);
    out->osf   = (regs[0x0F] & 0x80u) != 0;

    int8_t msb = (int8_t)regs[0x11];
    uint8_t frac = (regs[0x12] >> 6) & 0x03u;
    out->temp_c_q2 = (int16_t)((int16_t)msb * 4 + (int16_t)frac);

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

bool ds3231_clear_alarm_flags(uint8_t *fired_mask) {
    uint8_t stat_reg = 0x0F;
    uint8_t stat_val = 0;
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1 ||
        i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &stat_val, 1, false,
                            RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    if (fired_mask) *fired_mask = (uint8_t)(stat_val & 0x03u);
    uint8_t clr[2] = {0x0F, (uint8_t)(stat_val & ~0x03u)}; // preserve OSF bit 7
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, clr, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}

bool ds3231_enable_1hz_sqw(void) {
    // Control 0x0E = 0x00 -> INTCN=0, RS2=0, RS1=0 (1 Hz SQW on GP23)
    uint8_t ctrl[2] = {0x0E, 0x00};
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, ctrl, 2, false,
                             RTC_I2C_TIMEOUT_US) != 2) {
        return false;
    }
    return ds3231_clear_alarm_flags(NULL);
}

bool ds3231_arm_battery_alarms(bool al1_en, uint8_t al1_h, uint8_t al1_m,
                               bool al2_en, uint8_t al2_h, uint8_t al2_m) {
    // Alarm 1 (0x07..0x0A): match HH:MM:00 daily (A1M4=1)
    uint8_t a1[5] = {
        0x07,
        0x00,
        bin_to_bcd(al1_m),
        bin_to_bcd(al1_h),
        0x80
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
        0x80
    };
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, a2, sizeof(a2), false,
                             RTC_I2C_TIMEOUT_US) != (int)sizeof(a2)) {
        return false;
    }
    if (!ds3231_clear_alarm_flags(NULL)) {
        return false;
    }
    uint8_t ctrl_val = (uint8_t)(0x04u | (al1_en ? 0x01u : 0x00u) | (al2_en ? 0x02u : 0x00u));
    uint8_t ctrl[2] = {0x0E, ctrl_val};
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, ctrl, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}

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

bool ds3231_write_aging(int8_t val) {
    uint8_t pkt[2] = {0x10, (uint8_t)val};
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, pkt, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}
