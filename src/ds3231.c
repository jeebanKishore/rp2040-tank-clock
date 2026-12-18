#include "ds3231.h"
#include "config.h"
#include <stdio.h>
#include "hardware/gpio.h"
#include "hardware/i2c.h"

static uint8_t bcd_to_bin(uint8_t val) {
    return (uint8_t)((val & 0x0Fu) + ((val >> 4) * 10u));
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
