#include "moon_phase.h"
#include <stdbool.h>

/* Known New Moon: 2000-01-06 18:14:00 UTC = 5*86400 + 18*3600 + 14*60 = 497640 s
   after 2000-01-01 00:00:00. Mean synodic month = 29.530588853 days = 2551443 s. */
#define MOON_EPOCH_OFF_S  497640LL
#define MOON_SYNODIC_S    2551443LL

static int16_t moon_cos_q8(uint8_t phase_q8) {
    /* Map 0..255 to cos(2*pi*phase/256)*256: 0->+256, 64->0, 128->-256, 192->0. */
    static const uint16_t C90[17] = {
        256, 255, 251, 245, 237, 226, 213, 198,
        181, 162, 142, 121,  98,  74,  50,  25, 0
    };
    uint8_t q = phase_q8 & 63u;
    uint8_t quad = (phase_q8 >> 6) & 3u;
    uint8_t idx = (quad == 0 || quad == 2) ? q : (uint8_t)(64u - q);
    uint8_t seg = idx >> 2;
    uint8_t frac = idx & 3u;
    int32_t v = (int32_t)C90[seg] + (((int32_t)C90[seg + 1] - (int32_t)C90[seg]) * (int32_t)frac) / 4;
    return (quad == 1 || quad == 2) ? (int16_t)(-v) : (int16_t)v;
}

static bool is_leap_y(uint16_t y) {
    return (y % 4u == 0u) && ((y % 100u != 0u) || (y % 400u == 0u));
}

static uint32_t days_from_2000(uint8_t year, uint8_t month, uint8_t date) {
    static const uint8_t MD[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint16_t fy = (uint16_t)(2000u + year);
    uint32_t days = 0;
    for (uint16_t y = 2000u; y < fy; y++) days += is_leap_y(y) ? 366u : 365u;
    for (uint8_t m = 1; m < month && m <= 12; m++) {
        days += MD[m - 1];
        if (m == 2 && is_leap_y(fy)) days++;
    }
    if (date >= 1) days += (uint32_t)(date - 1u);
    return days;
}

uint8_t moon_phase_q8(uint8_t year, uint8_t month, uint8_t date,
                      uint8_t hour, uint8_t min, uint8_t sec) {
    int64_t total_s = (int64_t)days_from_2000(year, month, date) * 86400LL
                    + (int64_t)hour * 3600LL
                    + (int64_t)min * 60LL
                    + (int64_t)sec;
    int64_t age = (total_s - MOON_EPOCH_OFF_S) % MOON_SYNODIC_S;
    if (age < 0) age += MOON_SYNODIC_S;
    return (uint8_t)((age * 256LL) / MOON_SYNODIC_S);
}

uint8_t moon_illum_pct(uint8_t phase_q8) {
    /* illum = (1 - cos(phase)) / 2 */
    int32_t c = moon_cos_q8(phase_q8);
    int32_t pct = ((256 - c) * 100 + 256) / 512;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return (uint8_t)pct;
}

const char *moon_phase_name(uint8_t phase_q8) {
    static const char *const NAMES[8] = {
        "NEW MOON", "WAX CRES", "1ST QTR",  "WAX GIB",
        "FULL MOON", "WAN GIB", "LAST QTR", "WAN CRES"
    };
    return NAMES[((uint8_t)(phase_q8 + 16u) >> 5) & 7u];
}

void moon_draw_disc(uint8_t phase_q8, int x0, moon_put_fn put, void *ctx) {
    if (!put) return;
    /* Half-width of an 8x8 disc centered at (3.5, 3.5) in doubled units (radius ~ 7.2) */
    static const int8_t HALF_DX[8] = {4, 6, 7, 7, 7, 7, 6, 4};
    int16_t c = moon_cos_q8(phase_q8); /* +256 new, 0 quarter, -256 full */
    bool waxing = (phase_q8 < 128u);

    for (int y = 0; y < 8; y++) {
        int dy = 2 * y - 7;
        int hw = HALF_DX[y];
        int x_term = (hw * (int)c) / 256; /* terminator position in doubled dx units */
        for (int x = 0; x < 8; x++) {
            int dx = 2 * x - 7;
            if (dx * dx + dy * dy > 56) continue;
            bool lit = waxing ? (dx >= x_term) : (dx <= -x_term);
            if (lit) put(x0 + x, y, ctx);
        }
    }
}
