#include "settings_store.h"
#include "config.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"
#include <string.h>

#define SETTINGS_EEPROM_ADDR 0x0000u
#define SETTINGS_MAGIC       0x544B4333u // "TKC3"

typedef struct {
    uint32_t magic;
    clock_settings_t cfg;
    uint16_t crc;
} eeprom_record_t;

static uint16_t calc_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0xA001u) : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

void settings_load_defaults(clock_settings_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->fmt_24h    = CFG_DEFAULT_24H_FORMAT; // 0 = 12H default
    out->brightness = 0;                      // 0 = AUTO
    out->al1_en     = 0;
    out->al1_hour   = 7;
    out->al1_min    = 0;
    out->al1_mode   = 0; // DAILY
    out->al2_en     = 0;
    out->al2_hour   = 8;
    out->al2_min    = 0;
    out->al2_mode   = 0; // DAILY
    out->sound_en   = 1;
    out->chime_en   = 1;
    out->snake_hi   = 0;
}

bool settings_load_eeprom(clock_settings_t *out) {
    if (!out) return false;
    uint8_t addr[2] = {(uint8_t)(SETTINGS_EEPROM_ADDR >> 8),
                       (uint8_t)(SETTINGS_EEPROM_ADDR & 0xFFu)};
    eeprom_record_t rec = {0};

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)&rec,
                            sizeof(rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(rec)) {
        settings_load_defaults(out);
        return false;
    }

    uint16_t expected = calc_crc16((const uint8_t *)&rec,
                                   sizeof(rec) - sizeof(rec.crc));
    if (rec.magic != SETTINGS_MAGIC || rec.crc != expected) {
        settings_load_defaults(out);
        return false;
    }

    *out = rec.cfg;
    // Clamp fields to valid ranges
    if (out->fmt_24h > 1) out->fmt_24h = 0;
    if (out->brightness > 15) out->brightness = 0;
    if (out->al1_hour > 23) out->al1_hour = 7;
    if (out->al1_min > 59) out->al1_min = 0;
    if (out->al1_mode > 3) out->al1_mode = 0;
    if (out->al2_hour > 23) out->al2_hour = 8;
    if (out->al2_min > 59) out->al2_min = 0;
    if (out->al2_mode > 3) out->al2_mode = 0;
    return true;
}

bool settings_save_eeprom(const clock_settings_t *in) {
    if (!in) return false;
    eeprom_record_t rec = {0};
    rec.magic = SETTINGS_MAGIC;
    rec.cfg   = *in;
    rec.crc   = calc_crc16((const uint8_t *)&rec,
                           sizeof(rec) - sizeof(rec.crc));

    // AT24C32 has 32-byte pages; record fits in a single page at 0x0000
    uint8_t pkt[2 + sizeof(eeprom_record_t)];
    pkt[0] = (uint8_t)(SETTINGS_EEPROM_ADDR >> 8);
    pkt[1] = (uint8_t)(SETTINGS_EEPROM_ADDR & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);
    return true;
}
