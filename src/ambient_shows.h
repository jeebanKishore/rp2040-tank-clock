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
    SHOW_BREAKOUT,
    SHOW_BOUNCE,
    SHOW_HORIZON,
    SHOW_SCANNER,
    SHOW_EQUALIZER,
    SHOW_FIREWORKS,
    SHOW_WARP,
    SHOW_PENDULUM,
    SHOW_HELIX,
    SHOW_RIPPLES,
    SHOW_FIREFLIES,
    SHOW_LAVA,
    SHOW_WATER,
    SHOW_SAND,
    SHOW_CRADLE,
    SHOW_ORBIT,
    SHOW_STRING,
    SHOW_FIRE,
    SHOW_MATRIX,
    SHOW_ANT,
    SHOW_MAZE,
    SHOW_SORT,
    SHOW_HEART,
    SHOW_ECG,
    SHOW_AI_SNAKE,
    SHOW_AI_JUMP,
    SHOW_AI_PONG,
    SHOW_AI_SPACE,
    SHOW_AI_DINO,
    SHOW_AQUARIUM,
    SHOW_MOON,
    SHOW_COUNT
} show_id_t;

void ambient_shows_start(show_id_t id, uint32_t seed);
void ambient_shows_step(show_id_t id, uint32_t now_ms);

#endif // AMBIENT_SHOWS_H
