#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "config.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"

#define EEPROM_TEST_ADDR 0x0FF0u

static uint8_t bcd2bin(uint8_t v) {
    return (uint8_t)((v & 0x0Fu) + ((v >> 4) * 10u));
}

static uint8_t bin2bcd(uint8_t v) {
    return (uint8_t)(((v / 10u) << 4) | (v % 10u));
}

static void rtc_bus_init(void) {
    i2c_init(RTC_I2C_PORT, RTC_I2C_BAUD_HZ);
    gpio_set_function(PIN_I2C0_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C0_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(PIN_I2C0_SDA);
    gpio_pull_up(PIN_I2C0_SCL);
}

static bool ds_read_regs(uint8_t start_reg, uint8_t *buf, size_t len) {
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, &start_reg, 1, true,
                             RTC_I2C_TIMEOUT_US) != 1) {
        return false;
    }
    return i2c_read_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, buf, len, false,
                               RTC_I2C_TIMEOUT_US) == (int)len;
}

static bool ds_write_reg(uint8_t reg, uint8_t val) {
    uint8_t pkt[2] = {reg, val};
    return i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, pkt, 2, false,
                                RTC_I2C_TIMEOUT_US) == 2;
}

static bool eeprom_read(uint16_t mem_addr, uint8_t *buf, size_t len) {
    uint8_t addr_hi_lo[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr_hi_lo, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2) {
        return false;
    }
    return i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, buf, len, false,
                               RTC_I2C_TIMEOUT_US) == (int)len;
}

static bool eeprom_write_page(uint16_t mem_addr, const uint8_t *data, size_t len) {
    if (len == 0 || len > 32) return false;
    uint8_t pkt[34];
    pkt[0] = (uint8_t)(mem_addr >> 8);
    pkt[1] = (uint8_t)(mem_addr & 0xFFu);
    memcpy(&pkt[2], data, len);

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, len + 2, false,
                             RTC_I2C_TIMEOUT_US) != (int)(len + 2)) {
        return false;
    }
    sleep_ms(10); // AT24C32 t_WR max 5-10 ms
    return true;
}

static void run_i2c_scan(void) {
    printf("\n[I2C0] Scanning 0x08..0x77 (SDA=GP%d, SCL=GP%d)...\n",
           PIN_I2C0_SDA, PIN_I2C0_SCL);
    int found = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        uint8_t rx = 0;
        if (i2c_read_timeout_us(RTC_I2C_PORT, addr, &rx, 1, false,
                                RTC_I2C_TIMEOUT_US) >= 0) {
            found++;
            printf("  -> ACK 0x%02X%s\n", addr,
                   (addr == DS3231_I2C_ADDR)  ? " (DS3231 RTC)" :
                   (addr == AT24C32_I2C_ADDR) ? " (AT24C32 EEPROM)" : "");
        }
    }
    if (found == 0) {
        printf("  -> No devices responded!\n");
    }
}

static void dump_ds3231_full(void) {
    uint8_t regs[0x13] = {0};
    if (!ds_read_regs(0x00, regs, sizeof(regs))) {
        printf("[DS3231] Read failed (NACK or timeout)\n");
        return;
    }

    uint8_t sec  = bcd2bin(regs[0x00] & 0x7Fu);
    uint8_t min  = bcd2bin(regs[0x01] & 0x7Fu);
    bool is_12h  = (regs[0x02] & 0x40u) != 0;
    uint8_t hr   = is_12h ? bcd2bin(regs[0x02] & 0x1Fu) : bcd2bin(regs[0x02] & 0x3Fu);
    bool is_pm   = (regs[0x02] & 0x20u) != 0;
    uint8_t dow  = bcd2bin(regs[0x03] & 0x07u);
    uint8_t date = bcd2bin(regs[0x04] & 0x3Fu);
    uint8_t mon  = bcd2bin(regs[0x05] & 0x1Fu);
    bool century = (regs[0x05] & 0x80u) != 0;
    uint8_t yr   = bcd2bin(regs[0x06]);

    uint8_t ctrl = regs[0x0E];
    uint8_t stat = regs[0x0F];
    int8_t aging = (int8_t)regs[0x10];
    int8_t t_msb = (int8_t)regs[0x11];
    float temp_c = (float)t_msb + (float)((regs[0x12] >> 6) & 0x03u) * 0.25f;

    static const char *const DOW_NAMES[8] = {"?", "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const RS_FREQ[4]   = {"1Hz", "1.024kHz", "4.096kHz", "8.192kHz"};

    printf("\n[DS3231] Date: %u%02u-%02u-%02u (%s) | Time: %02u:%02u:%02u %s\n",
           century ? 21u : 20u, yr, mon, date,
           (dow <= 7) ? DOW_NAMES[dow] : "?",
           hr, min, sec,
           is_12h ? (is_pm ? "PM" : "AM") : "(24h)");
    printf("[DS3231] Temp: %.2f C | Aging Offset: %d\n", temp_c, aging);
    printf("[DS3231] Control (0x0E)=0x%02X: EOSC=%u BBSQW=%u CONV=%u SQW=%s INTCN=%u A2IE=%u A1IE=%u\n",
           ctrl,
           (ctrl >> 7) & 1u, (ctrl >> 6) & 1u, (ctrl >> 5) & 1u,
           RS_FREQ[(ctrl >> 3) & 3u],
           (ctrl >> 2) & 1u, (ctrl >> 1) & 1u, ctrl & 1u);
    printf("[DS3231] Status  (0x0F)=0x%02X: OSF=%u EN32kHz=%u BSY=%u A2F=%u A1F=%u\n",
           stat,
           (stat >> 7) & 1u, (stat >> 3) & 1u, (stat >> 2) & 1u,
           (stat >> 1) & 1u, stat & 1u);
    printf("[DS3231] Alarm1 (0x07..0A): %02X %02X %02X %02X | Alarm2 (0x0B..0D): %02X %02X %02X\n",
           regs[0x07], regs[0x08], regs[0x09], regs[0x0A],
           regs[0x0B], regs[0x0C], regs[0x0D]);
}

static void set_test_time(void) {
    // Write 2026-12-18 (Fri=6) 22:45:00 in 24h mode, and clear OSF
    uint8_t pkt[8] = {
        0x00,
        bin2bcd(0),   // sec
        bin2bcd(45),  // min
        bin2bcd(22),  // hour (24h, bit6=0)
        bin2bcd(6),   // dow
        bin2bcd(18),  // date
        bin2bcd(12),  // month
        bin2bcd(26),  // year
    };
    if (i2c_write_timeout_us(RTC_I2C_PORT, DS3231_I2C_ADDR, pkt, sizeof(pkt), false,
                             RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        printf("[DS3231] Time write failed!\n");
        return;
    }

    uint8_t stat = 0;
    if (ds_read_regs(0x0F, &stat, 1)) {
        stat &= (uint8_t)~0x80u; // Clear OSF
        (void)ds_write_reg(0x0F, stat);
    }
    printf("[DS3231] Set time to 2026-12-18 22:45:00 (24h) and cleared OSF.\n");
}

static void run_eeprom_test(void) {
    printf("\n[AT24C32] Non-destructive R/W test at 0x%04X...\n", EEPROM_TEST_ADDR);
    uint8_t orig[4] = {0};
    if (!eeprom_read(EEPROM_TEST_ADDR, orig, sizeof(orig))) {
        printf("[AT24C32] Initial read failed (no ACK at 0x%02X).\n", AT24C32_I2C_ADDR);
        return;
    }
    printf("  Original bytes: %02X %02X %02X %02X\n", orig[0], orig[1], orig[2], orig[3]);

    const uint8_t pattern[4] = {0xA5, 0x5A, 0x3C, 0xC3};
    if (!eeprom_write_page(EEPROM_TEST_ADDR, pattern, sizeof(pattern))) {
        printf("[AT24C32] Write failed!\n");
        return;
    }

    uint8_t verify[4] = {0};
    if (!eeprom_read(EEPROM_TEST_ADDR, verify, sizeof(verify))) {
        printf("[AT24C32] Read-back failed!\n");
        return;
    }
    printf("  Read-back     : %02X %02X %02X %02X -> %s\n",
           verify[0], verify[1], verify[2], verify[3],
           (memcmp(pattern, verify, 4) == 0) ? "MATCH (PASS)" : "MISMATCH (FAIL)");

    // Restore original bytes
    if (!eeprom_write_page(EEPROM_TEST_ADDR, orig, sizeof(orig))) {
        printf("[AT24C32] Restore write failed!\n");
        return;
    }
    uint8_t restored[4] = {0};
    if (eeprom_read(EEPROM_TEST_ADDR, restored, sizeof(restored)) &&
        memcmp(orig, restored, 4) == 0) {
        printf("  Restored orig : PASS\n");
    } else {
        printf("  Restored orig : FAIL\n");
    }
}

static void print_help(void) {
    printf("\n=== DS3231 + AT24C32 From-Scratch Test (I2C0: SDA=GP%d, SCL=GP%d) ===\n",
           PIN_I2C0_SDA, PIN_I2C0_SCL);
    printf("  s : I2C0 scan + full DS3231 register dump\n");
    printf("  e : Run non-destructive AT24C32 EEPROM R/W test (0x%04X)\n", EEPROM_TEST_ADDR);
    printf("  t : Set sample time (2026-12-18 22:45:00) & clear OSF\n");
    printf("  c : Trigger manual DS3231 temperature conversion\n");
    printf("  p : Toggle 1 Hz live time/temp stream\n");
    printf("  h : Show this help\n\n");
}

int main(void) {
    stdio_init_all();
    rtc_bus_init();

    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }

    run_i2c_scan();
    dump_ds3231_full();
    run_eeprom_test();
    print_help();

    bool stream = true;
    absolute_time_t next_tick = make_timeout_time_ms(1000);

    while (true) {
        int ch = getchar_timeout_us(0);
        if (ch != PICO_ERROR_TIMEOUT) {
            switch (ch) {
                case 's':
                    run_i2c_scan();
                    dump_ds3231_full();
                    break;
                case 'e':
                    run_eeprom_test();
                    break;
                case 't':
                    set_test_time();
                    break;
                case 'c': {
                    uint8_t ctrl = 0;
                    if (ds_read_regs(0x0E, &ctrl, 1)) {
                        (void)ds_write_reg(0x0E, (uint8_t)(ctrl | 0x20u));
                        printf("[DS3231] Triggered CONV bit.\n");
                    }
                    break;
                }
                case 'p':
                    stream = !stream;
                    printf("[STREAM] 1 Hz readout %s\n", stream ? "RESUMED" : "PAUSED");
                    break;
                case 'h':
                case '?':
                    print_help();
                    break;
                default:
                    break;
            }
        }

        if (stream && time_reached(next_tick)) {
            uint8_t regs[0x13] = {0};
            if (ds_read_regs(0x00, regs, sizeof(regs))) {
                uint8_t sec = bcd2bin(regs[0x00] & 0x7Fu);
                uint8_t min = bcd2bin(regs[0x01] & 0x7Fu);
                uint8_t hr  = (regs[0x02] & 0x40u) ? bcd2bin(regs[0x02] & 0x1Fu)
                                                   : bcd2bin(regs[0x02] & 0x3Fu);
                uint8_t osf = (regs[0x0F] >> 7) & 1u;
                float temp  = (float)(int8_t)regs[0x11] +
                              (float)((regs[0x12] >> 6) & 0x03u) * 0.25f;
                printf("[LIVE] %02u:%02u:%02u | Temp=%.2f C | OSF=%u\n",
                       hr, min, sec, temp, osf);
            } else {
                printf("[LIVE] DS3231 read error\n");
            }
            next_tick = make_timeout_time_ms(1000);
        }

        sleep_ms(10);
    }
}
