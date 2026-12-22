#include "moon_phase.h"
#include <stdbool.h>

/* Meeus-based integer lunar phase calculator (zero float/double, zero <math.h>).
   Mean elongation D, Sun mean anomaly M, Moon mean anomaly Mp are tracked in
   units of 1/256 turn (0..255 == 0..360 deg), scaled in Q16 to avoid drift. */
static const uint16_t C90[17] = {
    256, 255, 251, 245, 237, 226, 213, 198,
    181, 162, 142, 121,  98,  74,  50,  25, 0
};

static int16_t moon_cos_q8(uint8_t angle_q8) {
    uint8_t q = angle_q8 & 63u;
    uint8_t quad = (angle_q8 >> 6) & 3u;
    uint8_t idx = (quad == 0 || quad == 2) ? q : (uint8_t)(64u - q);
    uint8_t seg = idx >> 2;
    uint8_t frac = idx & 3u;
    int32_t v = (int32_t)C90[seg] + (((int32_t)C90[seg + 1] - (int32_t)C90[seg]) * (int32_t)frac) / 4;
    return (quad == 1 || quad == 2) ? (int16_t)(-v) : (int16_t)v;
}

static int16_t moon_sin_q8(uint8_t angle_q8) {
    return moon_cos_q8((uint8_t)(angle_q8 - 64u));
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

/* Converts days since J2000.0 (2000-01-01 12:00 UTC) into Q8 angle (0..255). */
static uint8_t angle_q8(int64_t d_s, int64_t base_deg_x1000, int64_t rate_deg_per_day_x1e6) {
    /* total_deg_x1e6 = base*1000 + d_s * rate / 86400 */
    int64_t deg_x1e6 = base_deg_x1000 * 1000LL + (d_s * rate_deg_per_day_x1e6) / 86400LL;
    int64_t mod = deg_x1e6 % 360000000LL;
    if (mod < 0) mod += 360000000LL;
    return (uint8_t)((mod * 256LL) / 360000000LL);
}

/* Local timezone offset from UTC in minutes (IST = UTC+05:30 = +330).
   Set to 0 if the DS3231 stores UTC. */
#ifndef MOON_TZ_OFFSET_MIN
#define MOON_TZ_OFFSET_MIN 330
#endif

uint8_t moon_phase_q8(uint8_t year, uint8_t month, uint8_t date,
                      uint8_t hour, uint8_t min, uint8_t sec) {
    /* Seconds since J2000.0 (2000-01-01 12:00:00 UTC), converting local time to UTC */
    int64_t d_s = (int64_t)days_from_2000(year, month, date) * 86400LL
                + (int64_t)hour * 3600LL
                + (int64_t)min * 60LL
                + (int64_t)sec
                - (int64_t)MOON_TZ_OFFSET_MIN * 60LL
                - 43200LL;

    /* Mean angles (degrees x 1000) and rates (deg/day x 1e6) from Meeus:
       D  = 297.8501921 + 12.1907491144 * d
       M  = 357.5291092 +  0.9856002818 * d
       Mp = 134.9633964 + 13.0649929502 * d */
    uint8_t D  = angle_q8(d_s, 297850LL, 12190749LL);
    uint8_t M  = angle_q8(d_s, 357529LL,   985600LL);
    uint8_t Mp = angle_q8(d_s, 134963LL, 13064993LL);

    /* Primary equation-of-center, evection & variation terms in Q8 turn units.
       1 deg = 256/360 = 0.7111 Q8 units -> coeff_mdeg * 256 / 360000. */
    int32_t corr_mdeg =
          6289 * (int32_t)moon_sin_q8(Mp) / 256
        - 2100 * (int32_t)moon_sin_q8(M)  / 256
        - 1274 * (int32_t)moon_sin_q8((uint8_t)(2u * D - Mp)) / 256
        -  658 * (int32_t)moon_sin_q8((uint8_t)(2u * D)) / 256
        -  214 * (int32_t)moon_sin_q8((uint8_t)(2u * Mp)) / 256
        -  110 * (int32_t)moon_sin_q8(D) / 256;

    int32_t elong_q8 = (int32_t)D + (corr_mdeg * 256) / 360000;
    return (uint8_t)(elong_q8 & 0xFF);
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
    /* Half-width of an 8x8 disc centered at (3.5, 3.5) in doubled units */
    static const int8_t HALF_DX[8] = {4, 6, 7, 7, 7, 7, 6, 4};
    int16_t c = moon_cos_q8(phase_q8); /* +256 new, 0 quarter, -256 full */
    bool waxing = (phase_q8 < 128u);

    for (int y = 0; y < 8; y++) {
        int dy = 2 * y - 7;
        int hw = HALF_DX[y];
        int x_term = (hw * (int)c) / 256;
        for (int x = 0; x < 8; x++) {
            int dx = 2 * x - 7;
            if (dx * dx + dy * dy > 56) continue;
            bool lit = waxing ? (dx >= x_term) : (dx <= -x_term);
            if (lit) put(x0 + x, y, ctx);
        }
    }
}
