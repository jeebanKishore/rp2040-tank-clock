#include "ambient_shows.h"
#include "config.h"
#include "max7219.h"
#include <string.h>

#define W 40
#define H 8

static uint32_t s_rng = 0xCAFEBABEu;
static uint32_t next_rng(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < W && y >= 0 && y < H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static uint32_t s_next_ms = 0;
static int8_t rain_y[W];
static uint8_t wave_phase = 0;
static uint8_t life_grid[H][W];
static uint16_t life_gen = 0;

static const uint8_t SINE_16[16] = {3, 4, 5, 6, 7, 6, 5, 4, 3, 2, 1, 0, 0, 1, 2, 3};

static void seed_life(void) {
    life_gen = 0;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            life_grid[y][x] = (next_rng() & 3u) == 0 ? 1u : 0u;
        }
    }
}

void ambient_shows_start(show_id_t id, uint32_t seed) {
    s_rng = seed ? seed : 0xCAFEBABEu;
    s_next_ms = 0;
    if (id == SHOW_RAIN) {
        for (int x = 0; x < W; x++) rain_y[x] = (int8_t)(-(int)(next_rng() % 12));
    } else if (id == SHOW_WAVE) {
        wave_phase = 0;
    } else if (id == SHOW_LIFE) {
        seed_life();
    }
}

void ambient_shows_step(show_id_t id, uint32_t now_ms) {
    if ((int32_t)(now_ms - s_next_ms) < 0) return;

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    if (id == SHOW_RAIN) {
        s_next_ms = now_ms + 85u;
        for (int x = 0; x < W; x++) {
            rain_y[x]++;
            if (rain_y[x] > 11) rain_y[x] = (int8_t)(-(int)(next_rng() % 8));
            for (int t = 0; t < 3; t++) {
                fb_set(fb, x, rain_y[x] - t);
            }
        }
    } else if (id == SHOW_WAVE) {
        s_next_ms = now_ms + 65u;
        wave_phase++;
        for (int x = 0; x < W; x++) {
            uint8_t y = SINE_16[(x + wave_phase) & 15u];
            fb_set(fb, x, y);
            if (y < 7) fb_set(fb, x, y + 1);
        }
    } else if (id == SHOW_LIFE) {
        s_next_ms = now_ms + 160u;
        uint8_t next[H][W] = {0};
        uint16_t alive = 0;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int n = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        if (dx == 0 && dy == 0) continue;
                        n += life_grid[(y + dy + H) % H][(x + dx + W) % W];
                    }
                }
                uint8_t cell = life_grid[y][x];
                next[y][x] = (cell && (n == 2 || n == 3)) || (!cell && n == 3) ? 1u : 0u;
                if (next[y][x]) {
                    alive++;
                    fb_set(fb, x, y);
                }
            }
        }
        memcpy(life_grid, next, sizeof(life_grid));
        if (alive < 6 || ++life_gen > 120) seed_life();
    } else {
        s_next_ms = now_ms + 120u;
        for (int i = 0; i < 22; i++) {
            fb_set(fb, (int)(next_rng() % W), (int)(next_rng() % H));
        }
    }

    max7219_flush(fb);
}
