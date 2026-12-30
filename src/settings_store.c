// ============================================================================
// settings_store.c — Fault-tolerant A/B ping-pong AT24C32 EEPROM persistence
// ============================================================================
// Partitions (CRC16-protected, dual-slot alternating writes for power-loss safety):
//   0x0000 / 0x0020 : TKC4 — Core clock settings & Alarm 1/2
//   0x0040 / 0x0060 : TKX1 — Extended UX settings, Alarm 3, font/FX/face
//   0x0080 / 0x00A0 : TKT1 — Power-outage & cumulative battery telemetry
//   0x00C0 / 0x00E0 : TKG1 — Arcade game high scores
//   0x0100..0x01FF  : EVT1 — 8-slot Special Dates table
// ============================================================================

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

// Clamp core clock settings to safe hardware/UI ranges.
static void clamp_settings(clock_settings_t *cfg) {
    if (cfg->fmt_24h > 1)    cfg->fmt_24h = 0;
    if (cfg->brightness > 16) cfg->brightness = 0;
    if (cfg->al1_hour > 23)  cfg->al1_hour = 7;
    if (cfg->al1_min > 59)   cfg->al1_min = 0;
    cfg->al1_mode &= 0x1Fu;
    if (AL_GET_TUNE(cfg->al1_mode) >= AL_TUNE_COUNT) AL_SET_TUNE(cfg->al1_mode, 0u);
    if (cfg->al2_hour > 23)  cfg->al2_hour = 8;
    if (cfg->al2_min > 59)   cfg->al2_min = 0;
    cfg->al2_mode &= 0x1Fu;
    if (AL_GET_TUNE(cfg->al2_mode) >= AL_TUNE_COUNT) AL_SET_TUNE(cfg->al2_mode, 0u);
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

// Populate out with factory-default core clock settings.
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

// Load the newest valid TKC4 core settings record (falls back to defaults).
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

// Persist core settings to the inactive A/B slot with incremented sequence & CRC16.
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
    e->al3_mode &= 0x1Fu;
    if (AL_GET_TUNE(e->al3_mode) >= AL_TUNE_COUNT) AL_SET_TUNE(e->al3_mode, 0u);
    if (e->al3_gentle > 1)  e->al3_gentle = 1;
    if (e->temp_offset_q2 < -20) e->temp_offset_q2 = -20;
    if (e->temp_offset_q2 > 20)  e->temp_offset_q2 = 20;
    if (e->desk_lock > 1)   e->desk_lock = 0;
    // All 8 watch faces (0..7) and extended FX (0..17) are valid
    if (((e->clock_face >> 3) & 0x1Fu) > 17u) e->clock_face &= 0x07u;
    e->smart_mode &= 0x1Fu;
    if (EXT_GET_SCROLL_SPEED(*e) > 2u) EXT_SET_SCROLL_SPEED(*e, 0u);
    if (EXT_GET_DIGIT_FX(*e) > 4u) EXT_SET_DIGIT_FX(*e, 4u);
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
    out->smart_mode     = 1; // Default ON
    out->anim_cfg       = (4u << 2); // Default SMOOTH + ODOMETER
}

// Load the newest valid TKX1 extended settings record (falls back to defaults).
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

// Persist extended settings to the inactive A/B TKX1 slot with CRC16.
bool settings_save_ext(const ext_settings_t *in) {
    if (!in) return false;
    // Copy field-by-field into a zeroed struct so alignment padding is always 0
    ext_settings_t clean;
    memset(&clean, 0, sizeof(clean));
    clean.al3_en         = in->al3_en;
    clean.al3_hour       = in->al3_hour;
    clean.al3_min        = in->al3_min;
    clean.al3_mode       = in->al3_mode;
    clean.al3_gentle     = in->al3_gentle;
    clean.al3_anchor_day = in->al3_anchor_day;
    clean.temp_offset_q2 = in->temp_offset_q2;
    clean.desk_lock      = in->desk_lock;
    clean.clock_face     = in->clock_face;
    clean.smart_mode     = in->smart_mode;
    clean.anim_cfg       = in->anim_cfg;

    if (s_ext_last_seq > 0 && memcmp(&clean, &s_ext_last_saved, sizeof(clean)) == 0) {
        return true;
    }

    uint8_t target_slot = (s_ext_last_seq == 0) ? 0u : (uint8_t)(s_ext_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? EXT_SLOT_B_ADDR : EXT_SLOT_A_ADDR;

    ext_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = EXT_MAGIC;
    rec.seq   = s_ext_last_seq + 1u;
    rec.ext   = clean;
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
    s_ext_last_saved  = clean;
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

// ============================================================================
// Telemetry Log (TKT1) — A/B Ping-Pong at 0x0080 / 0x00A0
// ============================================================================
#define TEL_SLOT_A_ADDR 0x0080u
#define TEL_SLOT_B_ADDR 0x00A0u
#define TEL_MAGIC       0x544B5431u // "TKT1"

typedef struct {
    uint32_t          magic;
    uint32_t          seq;
    telemetry_store_t tel;
    uint16_t          crc;
} tel_record_t;

_Static_assert(sizeof(tel_record_t) <= 32, "AT24C32 tel page overflow");

static uint8_t           s_tel_active_slot = 0;
static uint32_t          s_tel_last_seq    = 0;
static telemetry_store_t s_tel_last_saved  = {0};

static bool read_tel_slot(uint16_t mem_addr, tel_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(tel_record_t, crc));
    return (rec->magic == TEL_MAGIC && rec->crc == expected && rec->seq > 0);
}

// Load the newest valid TKT1 outage/battery telemetry record.
bool telemetry_load(telemetry_store_t *out) {
    if (!out) return false;
    tel_record_t rec_a = {0};
    tel_record_t rec_b = {0};
    bool valid_a = read_tel_slot(TEL_SLOT_A_ADDR, &rec_a);
    bool valid_b = read_tel_slot(TEL_SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.tel;
        s_tel_active_slot = 0;
        s_tel_last_seq    = rec_a.seq;
        s_tel_last_saved  = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.tel;
        s_tel_active_slot = 1;
        s_tel_last_seq    = rec_b.seq;
        s_tel_last_saved  = *out;
        return true;
    }
    memset(out, 0, sizeof(*out));
    s_tel_active_slot = 0;
    s_tel_last_seq    = 0;
    s_tel_last_saved  = *out;
    return false;
}

// Persist outage/battery telemetry to the inactive A/B TKT1 slot with CRC16.
bool telemetry_save(const telemetry_store_t *in) {
    if (!in) return false;
    if (s_tel_last_seq > 0 && memcmp(in, &s_tel_last_saved, sizeof(*in)) == 0) {
        return true;
    }
    uint8_t target_slot = (s_tel_last_seq == 0) ? 0u : (uint8_t)(s_tel_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? TEL_SLOT_B_ADDR : TEL_SLOT_A_ADDR;

    tel_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = TEL_MAGIC;
    rec.seq   = s_tel_last_seq + 1u;
    rec.tel   = *in;
    rec.crc   = calc_crc16((const uint8_t *)&rec, offsetof(tel_record_t, crc));

    uint8_t pkt[2 + sizeof(tel_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_tel_active_slot = target_slot;
    s_tel_last_seq    = rec.seq;
    s_tel_last_saved  = *in;
    return true;
}

// ============================================================================
// Special Dates Table (8 x 32-byte slots at 0x0100..0x01FF)
// ============================================================================
#define EVT_BASE_ADDR 0x0100u
#define EVT_MAGIC     0x45565431u // "EVT1"

typedef struct {
    uint32_t magic;
    uint8_t  month;
    uint8_t  day;
    uint8_t  show_id;
    char     label[16];
    uint16_t crc;
} evt_record_t;

_Static_assert(sizeof(evt_record_t) <= 32, "AT24C32 event page overflow");

// Load Special Date slot idx (0..MAX_SPECIAL_EVENTS-1); returns false if empty/bad CRC.
bool event_load(uint8_t idx, special_event_t *out) {
    if (!out || idx >= MAX_SPECIAL_EVENTS) return false;
    uint16_t mem_addr = (uint16_t)(EVT_BASE_ADDR + (uint16_t)idx * 32u);
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    evt_record_t rec = {0};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)&rec,
                            sizeof(rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)&rec, offsetof(evt_record_t, crc));
    if (rec.magic != EVT_MAGIC || rec.crc != expected || rec.month < 1 || rec.month > 12) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->month   = rec.month;
    out->day     = rec.day;
    out->show_id = rec.show_id;
    memcpy(out->label, rec.label, sizeof(out->label));
    out->label[15] = '\0';
    return true;
}

// Write Special Date slot idx with magic header and CRC16.
bool event_save(uint8_t idx, const special_event_t *in) {
    if (!in || idx >= MAX_SPECIAL_EVENTS) return false;
    uint16_t mem_addr = (uint16_t)(EVT_BASE_ADDR + (uint16_t)idx * 32u);
    evt_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic   = EVT_MAGIC;
    rec.month   = in->month;
    rec.day     = in->day;
    rec.show_id = in->show_id;
    memcpy(rec.label, in->label, sizeof(rec.label));
    rec.label[15] = '\0';
    rec.crc = calc_crc16((const uint8_t *)&rec, offsetof(evt_record_t, crc));

    uint8_t pkt[2 + sizeof(evt_record_t)];
    pkt[0] = (uint8_t)(mem_addr >> 8);
    pkt[1] = (uint8_t)(mem_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);
    return true;
}

// Clear Special Date slot idx by invalidating its magic header.
bool event_delete(uint8_t idx) {
    if (idx >= MAX_SPECIAL_EVENTS) return false;
    special_event_t empty = {0};
    return event_save(idx, &empty);
}

// ============================================================================
// Game High Scores (TKG1) — A/B Ping-Pong at 0x00C0 / 0x00E0
// ============================================================================
#define SCORES_SLOT_A_ADDR 0x00C0u
#define SCORES_SLOT_B_ADDR 0x00E0u
#define SCORES_MAGIC       0x544B4731u // "TKG1"

typedef struct {
    uint32_t      magic;
    uint32_t      seq;
    game_scores_t scores;
    uint16_t      crc;
} scores_record_t;

_Static_assert(sizeof(scores_record_t) <= 32, "AT24C32 scores page overflow");

static uint8_t       s_sc_active_slot = 0;
static uint32_t      s_sc_last_seq    = 0;
static game_scores_t s_sc_last_saved  = {0};

static bool read_scores_slot(uint16_t mem_addr, scores_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(scores_record_t, crc));
    return (rec->magic == SCORES_MAGIC && rec->crc == expected && rec->seq > 0);
}

// Load the newest valid TKG1 high-scores record (zero-initializes if missing).
bool settings_load_scores(game_scores_t *out) {
    if (!out) return false;
    scores_record_t rec_a = {0};
    scores_record_t rec_b = {0};
    bool valid_a = read_scores_slot(SCORES_SLOT_A_ADDR, &rec_a);
    bool valid_b = read_scores_slot(SCORES_SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.scores;
        s_sc_active_slot = 0;
        s_sc_last_seq    = rec_a.seq;
        s_sc_last_saved  = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.scores;
        s_sc_active_slot = 1;
        s_sc_last_seq    = rec_b.seq;
        s_sc_last_saved  = *out;
        return true;
    }
    memset(out, 0, sizeof(*out));
    s_sc_active_slot = 0;
    s_sc_last_seq    = 0;
    s_sc_last_saved  = *out;
    return false;
}

// Persist arcade high scores to the inactive A/B TKG1 slot with CRC16.
bool settings_save_scores(const game_scores_t *in) {
    if (!in) return false;
    if (s_sc_last_seq > 0 && memcmp(in, &s_sc_last_saved, sizeof(*in)) == 0) {
        return true;
    }
    uint8_t target_slot = (s_sc_last_seq == 0) ? 0u : (uint8_t)(s_sc_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? SCORES_SLOT_B_ADDR : SCORES_SLOT_A_ADDR;

    scores_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic  = SCORES_MAGIC;
    rec.seq    = s_sc_last_seq + 1u;
    rec.scores = *in;
    rec.crc    = calc_crc16((const uint8_t *)&rec, offsetof(scores_record_t, crc));

    uint8_t pkt[2 + sizeof(scores_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_sc_active_slot = target_slot;
    s_sc_last_seq    = rec.seq;
    s_sc_last_saved  = *in;
    return true;
}

// --- Tamagotchi Pet State (TKP1, 0x0200 / 0x0220) ---
#define PET_SLOT_A_ADDR 0x0200u
#define PET_SLOT_B_ADDR 0x0220u
#define PET_MAGIC       0x544B5031u // "TKP1"

typedef struct {
    uint32_t    magic;
    uint32_t    seq;
    pet_state_t pet;
    uint16_t    crc;
} pet_record_t;

_Static_assert(sizeof(pet_record_t) <= 32, "AT24C32 pet page overflow");

static uint8_t     s_pet_active_slot = 0;
static uint32_t    s_pet_last_seq    = 0;
static pet_state_t s_pet_last_saved  = {0};

static void clamp_pet(pet_state_t *p) {
    if (p->stage > 3u) p->stage = 0;
    if (p->species > 2u) p->species = 0;
    if (p->hunger > 100u) p->hunger = 100u;
    if (p->happiness > 100u) p->happiness = 100u;
    if (p->poop_count > 3u) p->poop_count = 3u;
    p->flags &= (PET_FLAG_SICK | PET_FLAG_SLEEP | PET_FLAG_LIGHTS_OFF);
    p->reserved = 0;
}

void settings_load_pet_defaults(pet_state_t *out, uint32_t now_epoch_s) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->stage         = 0;
    out->species       = 0;
    out->hunger        = 80;
    out->happiness     = 80;
    out->poop_count    = 0;
    out->flags         = 0;
    out->birth_epoch_s = now_epoch_s;
    out->last_update_s = now_epoch_s;
}

static bool read_pet_slot(uint16_t mem_addr, pet_record_t *rec) {
    uint8_t addr[2] = {(uint8_t)(mem_addr >> 8), (uint8_t)(mem_addr & 0xFFu)};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, (uint8_t *)rec,
                            sizeof(*rec), false, RTC_I2C_TIMEOUT_US) != (int)sizeof(*rec)) {
        return false;
    }
    uint16_t expected = calc_crc16((const uint8_t *)rec, offsetof(pet_record_t, crc));
    return (rec->magic == PET_MAGIC && rec->crc == expected && rec->seq > 0);
}

bool settings_load_pet(pet_state_t *out, uint32_t now_epoch_s) {
    if (!out) return false;
    pet_record_t rec_a = {0};
    pet_record_t rec_b = {0};
    bool valid_a = read_pet_slot(PET_SLOT_A_ADDR, &rec_a);
    bool valid_b = read_pet_slot(PET_SLOT_B_ADDR, &rec_b);

    if (valid_a && (!valid_b || rec_a.seq >= rec_b.seq)) {
        *out = rec_a.pet;
        clamp_pet(out);
        s_pet_active_slot = 0;
        s_pet_last_seq    = rec_a.seq;
        s_pet_last_saved  = *out;
        return true;
    }
    if (valid_b) {
        *out = rec_b.pet;
        clamp_pet(out);
        s_pet_active_slot = 1;
        s_pet_last_seq    = rec_b.seq;
        s_pet_last_saved  = *out;
        return true;
    }
    settings_load_pet_defaults(out, now_epoch_s);
    s_pet_active_slot = 0;
    s_pet_last_seq    = 0;
    s_pet_last_saved  = *out;
    return false;
}

bool settings_save_pet(const pet_state_t *in) {
    if (!in) return false;
    pet_state_t clean = *in;
    clamp_pet(&clean);
    if (s_pet_last_seq > 0 && memcmp(&clean, &s_pet_last_saved, sizeof(clean)) == 0) {
        return true;
    }
    uint8_t target_slot = (s_pet_last_seq == 0) ? 0u : (uint8_t)(s_pet_active_slot ^ 1u);
    uint16_t target_addr = target_slot ? PET_SLOT_B_ADDR : PET_SLOT_A_ADDR;

    pet_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = PET_MAGIC;
    rec.seq   = s_pet_last_seq + 1u;
    rec.pet   = clean;
    rec.crc   = calc_crc16((const uint8_t *)&rec, offsetof(pet_record_t, crc));

    uint8_t pkt[2 + sizeof(pet_record_t)];
    pkt[0] = (uint8_t)(target_addr >> 8);
    pkt[1] = (uint8_t)(target_addr & 0xFFu);
    memcpy(&pkt[2], &rec, sizeof(rec));

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, pkt, sizeof(pkt),
                             false, RTC_I2C_TIMEOUT_US) != (int)sizeof(pkt)) {
        return false;
    }
    sleep_ms(10);

    s_pet_active_slot = target_slot;
    s_pet_last_seq    = rec.seq;
    s_pet_last_saved  = clean;
    return true;
}
