#include "settings_store.h"
#include "config.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"
#include <stddef.h>
#include <string.h>

#define SLOT_A_ADDR    0x0000u
#define SLOT_B_ADDR    0x0020u
#define SETTINGS_MAGIC 0x544B4334u // "TKC4"

typedef struct {
    uint32_t magic;
    uint32_t seq;
    clock_settings_t cfg;
    uint16_t crc;
} eeprom_record_t;

_Static_assert(sizeof(eeprom_record_t) <= 32, "AT24C32 page overflow");

static uint8_t          s_active_slot    = 0; // 0 = A, 1 = B
static uint32_t         s_last_seq       = 0;
static clock_settings_t s_last_saved_cfg = {0};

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

static void clamp_settings(clock_settings_t *cfg) {
    if (cfg->fmt_24h > 1)    cfg->fmt_24h = 0;
    if (cfg->brightness > 15) cfg->brightness = 0;
    if (cfg->al1_hour > 23)  cfg->al1_hour = 7;
    if (cfg->al1_min > 59)   cfg->al1_min = 0;
    if (cfg->al1_mode > 3)   cfg->al1_mode = 0;
    if (cfg->al2_hour > 23)  cfg->al2_hour = 8;
    if (cfg->al2_min > 59)   cfg->al2_min = 0;
    if (cfg->al2_mode > 3)   cfg->al2_mode = 0;
}

static bool read_slot(uint16_t mem_addr, eeprom_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(eeprom_record_t, crc));
    return (rec->magic == SETTINGS_MAGIC && rec->crc == expected && rec->seq > 0);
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
    eeprom_record_t rec_a = {0};
    eeprom_record_t rec_b = {0};
    bool valid_a = read_slot(SLOT_A_ADDR, &rec_a);
    bool valid_b = read_slot(SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.cfg;
        clamp_settings(out);
        s_active_slot    = 0;
        s_last_seq       = rec_a.seq;
        s_last_saved_cfg = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.cfg;
        clamp_settings(out);
        s_active_slot    = 1;
        s_last_seq       = rec_b.seq;
        s_last_saved_cfg = *out;
        return true;
    }

    settings_load_defaults(out);
    s_active_slot    = 0;
    s_last_seq       = 0;
    s_last_saved_cfg = *out;
    return false;
}

bool settings_save_eeprom(const clock_settings_t *in) {
    if (!in) return false;
    // Skip redundant write if unchanged (wear leveling)
    if (s_last_seq > 0 && memcmp(in, &s_last_saved_cfg, sizeof(*in)) == 0) {
        return true;
    }

    uint8_t target_slot = (s_last_seq == 0) ? 0u : (uint8_t)(s_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? SLOT_B_ADDR : SLOT_A_ADDR;

    eeprom_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = SETTINGS_MAGIC;
    rec.seq   = s_last_seq + 1u;
    rec.cfg   = *in;
    rec.crc   = calc_crc16((const uint8_t *)&rec, offsetof(eeprom_record_t, crc));

    uint8_t pkt[2 + sizeof(eeprom_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_active_slot    = target_slot;
    s_last_seq       = rec.seq;
    s_last_saved_cfg = *in;
    return true;
}
