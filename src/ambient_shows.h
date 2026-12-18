#ifndef AMBIENT_SHOWS_H
#define AMBIENT_SHOWS_H

#include <stdint.h>

typedef enum {
    SHOW_RAIN = 0,
    SHOW_WAVE,
    SHOW_LIFE,
    SHOW_STARS,
    SHOW_SAKURA,
    SHOW_KAMEH,
    SHOW_NEKO,
    SHOW_SWASTK,
    SHOW_OM,
    SHOW_JAGNT,
    SHOW_TRISHL,
    SHOW_DIYA,
    SHOW_BREATHE,
    SHOW_COUNT
} show_id_t;

void ambient_shows_start(show_id_t id, uint32_t seed);
void ambient_shows_step(show_id_t id, uint32_t now_ms);

#endif // AMBIENT_SHOWS_H
