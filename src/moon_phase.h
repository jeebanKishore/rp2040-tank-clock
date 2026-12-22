#pragma once
#include <stdint.h>

typedef void (*moon_put_fn)(int x, int y, void *ctx);

/* Returns lunar phase in Q8: 0 = New, 64 = First Quarter, 128 = Full, 192 = Last Quarter. */
uint8_t     moon_phase_q8(uint8_t year, uint8_t month, uint8_t date,
                          uint8_t hour, uint8_t min, uint8_t sec);

/* Returns illuminated fraction in percent (0..100). */
uint8_t     moon_illum_pct(uint8_t phase_q8);

/* Returns short phase label (e.g., "NEW MOON", "WAX CRES", "FULL MOON"). */
const char *moon_phase_name(uint8_t phase_q8);

/* Draws an 8x8 lunar disc at x0..x0+7, y=0..7 using integer elliptical terminator math. */
void        moon_draw_disc(uint8_t phase_q8, int x0, moon_put_fn put, void *ctx);
