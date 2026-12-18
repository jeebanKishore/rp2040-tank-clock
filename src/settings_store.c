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

// ============================================================================
// Extended Config (TKX1) — A/B Ping-Pong at 0x0040 / 0x0060
// ============================================================================
#define EXT_SLOT_A_ADDR 0x0040u
#define EXT_SLOT_B_ADDR 0x0060u
#define EXT_MAGIC       0x544B5831u // "TKX1"

typedef struct {
    uint32_t       magic;
    uint32_t       seq;
    ext_settings_t ext;
    uint16_t       crc;
} ext_record_t;

_Static_assert(sizeof(ext_record_t) <= 32, "AT24C32 ext page overflow");

static uint8_t        s_ext_active_slot = 0;
static uint32_t       s_ext_last_seq    = 0;
static ext_settings_t s_ext_last_saved  = {0};

static void clamp_ext(ext_settings_t *e) {
    if (e->al3_en > 1)      e->al3_en = 0;
    if (e->al3_hour > 23)   e->al3_hour = 8;
    if (e->al3_min > 59)    e->al3_min = 0;
    if (e->al3_mode > 3)    e->al3_mode = 0;
    if (e->al3_gentle > 1)  e->al3_gentle = 1;
    if (e->temp_offset_q2 < -20) e->temp_offset_q2 = -20;
    if (e->temp_offset_q2 > 20)  e->temp_offset_q2 = 20;
    if (e->desk_lock > 1)   e->desk_lock = 0;
    if (e->clock_face > 2)  e->clock_face = 0;
}

static bool read_ext_slot(uint16_t mem_addr, ext_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(ext_record_t, crc));
    return (rec->magic == EXT_MAGIC && rec->crc == expected && rec->seq > 0);
}

void settings_load_ext_defaults(ext_settings_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->al3_en         = 0;
    out->al3_hour       = 8;
    out->al3_min        = 0;
    out->al3_mode       = AL3_MODE_WEEKLY;
    out->al3_gentle     = 1;
    out->al3_anchor_day = 0;
    out->temp_offset_q2 = 0;
    out->desk_lock      = 0;
    out->clock_face     = 0;
}

bool settings_load_ext(ext_settings_t *out) {
    if (!out) return false;
    ext_record_t rec_a = {0};
    ext_record_t rec_b = {0};
    bool valid_a = read_ext_slot(EXT_SLOT_A_ADDR, &rec_a);
    bool valid_b = read_ext_slot(EXT_SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.ext;
        clamp_ext(out);
        s_ext_active_slot = 0;
        s_ext_last_seq    = rec_a.seq;
        s_ext_last_saved  = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.ext;
        clamp_ext(out);
        s_ext_active_slot = 1;
        s_ext_last_seq    = rec_b.seq;
        s_ext_last_saved  = *out;
        return true;
    }

    settings_load_ext_defaults(out);
    s_ext_active_slot = 0;
    s_ext_last_seq    = 0;
    s_ext_last_saved  = *out;
    return false;
}

bool settings_save_ext(const ext_settings_t *in) {
    if (!in) return false;
    if (s_ext_last_seq > 0 && memcmp(in, &s_ext_last_saved, sizeof(*in)) == 0) {
        return true;
    }

    uint8_t target_slot = (s_ext_last_seq == 0) ? 0u : (uint8_t)(s_ext_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? EXT_SLOT_B_ADDR : EXT_SLOT_A_ADDR;

    ext_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = EXT_MAGIC;
    rec.seq   = s_ext_last_seq + 1u;
    rec.ext   = *in;
    rec.crc   = calc_crc16((const uint8_t *)&rec, offsetof(ext_record_t, crc));

    uint8_t pkt[2 + sizeof(ext_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_ext_active_slot = target_slot;
    s_ext_last_seq    = rec.seq;
    s_ext_last_saved  = *in;
    return true;
}

// ============================================================================
// Monotonic Calendar Math (Zero Float, Exact Leap Years)
// ============================================================================
static bool is_leap_year(uint16_t y) {
    return (y % 4u == 0u && y % 100u != 0u) || (y % 400u == 0u);
}

static uint8_t dim_for_month(uint16_t y, uint8_t m) {
    static const uint8_t dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 31;
    if (m == 2 && is_leap_year(y)) return 29;
    return dm[m - 1];
}

uint16_t days_since_2000(uint8_t y00_99, uint8_t m, uint8_t d) {
    if (m < 1) m = 1;
    if (m > 12) m = 12;
    uint16_t y_full = (uint16_t)(2000u + y00_99);
    uint16_t days = 0;
    for (uint16_t y = 2000u; y < y_full; y++) {
        days = (uint16_t)(days + (is_leap_year(y) ? 366u : 365u));
    }
    for (uint8_t mo = 1; mo < m; mo++) {
        days = (uint16_t)(days + dim_for_month(y_full, mo));
    }
    uint8_t max_d = dim_for_month(y_full, m);
    if (d < 1) d = 1;
    if (d > max_d) d = max_d;
    days = (uint16_t)(days + (uint16_t)(d - 1u));
    return days;
}
