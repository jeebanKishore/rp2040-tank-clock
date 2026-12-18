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
static uint16_t s_tick = 0;

// Rain (Q8 fixed point y for silky 60 FPS motion)
static int32_t rain_y_q8[W];
static uint8_t rain_spd_q8[W];

// Life
static uint8_t life_grid[H][W];
static uint16_t life_gen = 0;

// Sakura (Q8 sub-pixel positions)
#define SAKURA_PETALS 16
static int32_t sak_x_q8[SAKURA_PETALS], sak_y_q8[SAKURA_PETALS];

// Neko (Q8 x position)
static int32_t neko_x_q8 = 0;

// Smooth 32-step sine wave (0..7)
static const uint8_t SINE_32[32] = {
    3, 4, 5, 5, 6, 6, 7, 7, 7, 7, 6, 6, 5, 5, 4, 3,
    3, 2, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3
};

// Smooth 32-step luxury breathing intensity curve (0x01..0x08..0x01)
static const uint8_t BREATH_32[32] = {
    1, 1, 1, 2, 2, 3, 4, 4, 5, 6, 6, 7, 7, 8, 8, 8,
    8, 8, 8, 7, 7, 6, 6, 5, 4, 4, 3, 2, 2, 1, 1, 1
};

static const uint8_t NEKO_SPRITE[2][7] = {
    {0x42, 0xE7, 0x99, 0xFF, 0x7E, 0x3C, 0x24},
    {0x42, 0xE7, 0xFF, 0xFF, 0x7E, 0x3C, 0x18},
};

// 8x8 Swastik (2-px bold arms, 4-way symmetric across all 8x8 LEDs)
static const uint8_t SPRITE_SWASTIK[8] = {
    0xDF, 0xDF, 0xD8, 0xFF, 0xFF, 0x1B, 0xFB, 0xFB
};

// 8x8 Om symbol
static const uint8_t SPRITE_OM[8] = {
    0x0C, 0x1E, 0x60, 0x3C, 0x7F, 0xC3, 0x67, 0x3C
};

// 8x8 Trishul
static const uint8_t SPRITE_TRISHUL[8] = {
    0x99, 0x99, 0xFF, 0x18, 0x3C, 0x18, 0x18, 0x18
};

// 4-frame smooth dancing diya flame + full 8-row lamp base
static const uint8_t SPRITE_DIYA[4][8] = {
    {0x08, 0x1C, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
    {0x10, 0x18, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
    {0x08, 0x1C, 0x08, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
    {0x04, 0x0C, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
};

static void draw_8x8_at(uint8_t fb[MAX7219_NUM_MODULES][8], int x_off, const uint8_t rows[8]) {
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (rows[r] & (0x80u >> c)) fb_set(fb, x_off + c, r);
        }
    }
}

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
    s_tick = 0;

    if (id == SHOW_RAIN) {
        for (int x = 0; x < W; x++) {
            rain_y_q8[x]   = (int32_t)(-(int)(next_rng() % 12) * 256);
            rain_spd_q8[x] = (uint8_t)(11 + (next_rng() % 12));
        }
    } else if (id == SHOW_LIFE) {
        seed_life();
    } else if (id == SHOW_SAKURA) {
        for (int i = 0; i < SAKURA_PETALS; i++) {
            sak_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            sak_y_q8[i] = (int32_t)((next_rng() % H) * 256);
        }
    } else if (id == SHOW_NEKO) {
        neko_x_q8 = -8 * 256;
    }
}

void ambient_shows_step(show_id_t id, uint32_t now_ms) {
    if ((int32_t)(now_ms - s_next_ms) < 0) return;

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    s_tick++;

    if (id == SHOW_RAIN) {
        s_next_ms = now_ms + 8u; // 120 FPS Q8 fluid rain
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + ((SINE_32[((s_tick >> 3) + m * 5u) & 31u] * 5u) / 7u));
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            rain_y_q8[x] += rain_spd_q8[x];
            int y = (int)(rain_y_q8[x] >> 8);
            if (y > 11) {
                rain_y_q8[x]   = (int32_t)(-(int)(next_rng() % 8) * 256);
                rain_spd_q8[x] = (uint8_t)(11 + (next_rng() % 12));
                y = (int)(rain_y_q8[x] >> 8);
            }
            for (int t = 0; t < 3; t++) fb_set(fb, x, y - t);
        }
    } else if (id == SHOW_WAVE) {
        s_next_ms = now_ms + 8u; // 120 FPS silky dual-sine ribbon
        uint8_t ph = (uint8_t)(s_tick >> 2);
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + ((SINE_32[(ph + m * 6u) & 31u] * 5u) / 7u));
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            uint8_t y1 = SINE_32[(x + ph) & 31u];
            uint8_t y2 = SINE_32[(x * 2 + ph + 8) & 31u];
            fb_set(fb, x, y1);
            fb_set(fb, x, y2);
        }
    } else if (id == SHOW_LIFE) {
        s_next_ms = now_ms + 130u;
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
                if (next[y][x]) { alive++; fb_set(fb, x, y); }
            }
        }
        memcpy(life_grid, next, sizeof(life_grid));
        if (alive < 6 || ++life_gen > 140) seed_life();
    } else if (id == SHOW_SAKURA) {
        s_next_ms = now_ms + 8u; // 120 FPS Q8 wind drift
        for (int i = 0; i < SAKURA_PETALS; i++) {
            int sway = (SINE_32[(s_tick / 10 + i * 3) & 31u] > 3) ? 8 : 4;
            sak_x_q8[i] -= (9 + sway);
            sak_y_q8[i] += (5 + ((i & 1) * 4));
            if (sak_x_q8[i] < 0) sak_x_q8[i] += W * 256;
            if ((sak_y_q8[i] >> 8) >= H) {
                sak_y_q8[i] = 0;
                sak_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            }
            int px = (int)(sak_x_q8[i] >> 8);
            int py = (int)(sak_y_q8[i] >> 8);
            fb_set(fb, px, py);
            if ((i % 3) == 0) fb_set(fb, (px + 1) % W, py);
        }
    } else if (id == SHOW_KAMEH) {
        s_next_ms = now_ms + 8u; // 120 FPS anime charge & blast
        uint16_t t = (uint16_t)((s_tick >> 2) % 90u);

        // Fighter silhouette
        fb_set(fb, 2, 1); fb_set(fb, 2, 2);
        fb_set(fb, 1, 3); fb_set(fb, 2, 3); fb_set(fb, 3, 3);
        fb_set(fb, 2, 4); fb_set(fb, 2, 5);
        fb_set(fb, 1, 6); fb_set(fb, 3, 6);

        if (t < 36) {
            uint8_t z[MAX7219_NUM_MODULES] = {
                (uint8_t)(2 + (t * 8u) / 36u),
                (uint8_t)(1 + (t > 18 ? 1u : 0u)),
                1, 1, 1
            };
            max7219_set_module_intensities(z);
            // Inward-rushing energy sparks
            int sp = 14 - (int)(t % 12);
            fb_set(fb, 6 + sp, 1); fb_set(fb, 6 + sp, 6);
            fb_set(fb, 6, 3); fb_set(fb, 6, 4);
            if (t > 16) { fb_set(fb, 5, 3); fb_set(fb, 7, 3); fb_set(fb, 5, 4); fb_set(fb, 7, 4); }
        } else if (t < 74) {
            int reach = 6 + (int)(t - 36) * 2;
            if (reach > W) reach = W;
            int front_mod = (reach - 1) / 8;
            if (front_mod >= MAX7219_NUM_MODULES) front_mod = MAX7219_NUM_MODULES - 1;
            uint8_t z[MAX7219_NUM_MODULES];
            for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
                if (m == front_mod) z[m] = 0x0F;
                else if (m < front_mod) z[m] = 0x08;
                else z[m] = 0x01;
            }
            max7219_set_module_intensities(z);
            for (int x = 5; x < reach; x++) {
                fb_set(fb, x, 3); fb_set(fb, x, 4);
                if (((x + (int)t) & 3) == 0) { fb_set(fb, x, 2); fb_set(fb, x, 5); }
            }
            if (reach == W) {
                for (int y = 0; y < H; y++) if ((y + t) & 1u) fb_set(fb, 39, y);
            }
        } else {
            uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
            max7219_set_module_intensities(z);
        }
    } else if (id == SHOW_NEKO) {
        s_next_ms = now_ms + 8u; // 120 FPS Q8 chibi cat walk
        neko_x_q8 += 12;
        if ((neko_x_q8 >> 8) > W) neko_x_q8 = -8 * 256;
        int nx = (int)(neko_x_q8 >> 8);
        uint8_t frame = ((s_tick / 32u) & 3u) == 3u ? 1u : 0u;
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 8; c++) {
                if (NEKO_SPRITE[frame][r] & (0x80u >> c)) fb_set(fb, nx + c, 1 + r);
            }
        }
        int tail_y = SINE_32[(s_tick >> 2) & 31u] > 3 ? 4 : 5;
        fb_set(fb, nx - 1, 5);
        fb_set(fb, nx - 2, tail_y);
    } else if (id == SHOW_SWASTK) {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        draw_8x8_at(fb, 16, SPRITE_SWASTIK);
        int w = (int)((s_tick / 2u) % 14u);
        fb_set(fb, 13 - w, 2); fb_set(fb, 13 - w, 5);
        fb_set(fb, 26 + w, 2); fb_set(fb, 26 + w, 5);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } else if (id == SHOW_OM) {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        draw_8x8_at(fb, 16, SPRITE_OM);
        int w = (int)((s_tick / 2u) % 10u);
        fb_set(fb, 14 - w, 3); fb_set(fb, 14 - w, 4);
        fb_set(fb, 25 + w, 3); fb_set(fb, 25 + w, 4);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } else if (id == SHOW_JAGNT) {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        bool blink = (s_tick % 90u) < 4u;
        fb_set(fb, 19, 0); fb_set(fb, 20, 0);
        fb_set(fb, 19, 1); fb_set(fb, 20, 1);
        fb_set(fb, 19, 2); fb_set(fb, 20, 2);
        const int ex[2] = {13, 26};
        for (int e = 0; e < 2; e++) {
            int cx = ex[e];
            if (blink) {
                for (int dx = -2; dx <= 2; dx++) fb_set(fb, cx + dx, 2);
            } else {
                for (int dy = -2; dy <= 2; dy++) {
                    for (int dx = -2; dx <= 2; dx++) {
                        int d2 = dx * dx + dy * dy;
                        if (d2 >= 2 && d2 <= 5) fb_set(fb, cx + dx, 2 + dy);
                    }
                }
                fb_set(fb, cx, 2);
            }
        }
        for (int x = 14; x <= 25; x++) fb_set(fb, x, (x <= 15 || x >= 24) ? 6 : 7);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } else if (id == SHOW_TRISHL) {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        draw_8x8_at(fb, 16, SPRITE_TRISHUL);
        int w = (int)((s_tick / 2u) % 14u);
        fb_set(fb, 14 - w, 2); fb_set(fb, 14 - w, 5);
        fb_set(fb, 25 + w, 2); fb_set(fb, 25 + w, 5);
    } else if (id == SHOW_DIYA) {
        s_next_ms = now_ms + 40u;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + (SINE_32[((s_tick >> 2) + (uint16_t)m * 6u) & 31u] >> 1));
            draw_8x8_at(fb, m * 8, SPRITE_DIYA[((s_tick / 3u) + m) & 3u]);
        }
        max7219_set_module_intensities(z);
    } else if (id == SHOW_BREATHE) {
        // 16 s guided box breathing at 120 Hz: 4s inhale, 4s hold, 4s exhale, 4s hold
        s_next_ms = now_ms + 8u;
        uint32_t ph = now_ms % 16000u;
        int half_w = 0;
        uint8_t level = 1;
        if (ph < 4000u) {
            half_w = (int)((ph * 20u) / 4000u);
            level  = (uint8_t)(1u + (ph * 9u) / 4000u);
        } else if (ph < 8000u) {
            half_w = 20;
            level  = (uint8_t)(9u + (SINE_32[(ph / 120u) & 31u] > 4 ? 1u : 0u));
        } else if (ph < 12000u) {
            uint32_t ex = 4000u - (ph - 8000u);
            half_w = (int)((ex * 20u) / 4000u);
            level  = (uint8_t)(1u + (ex * 9u) / 4000u);
        } else {
            half_w = 1;
            level  = 1u;
        }
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int dist = m - 2;
            if (dist < 0) dist = -dist;
            int lv = (int)level - dist;
            z[m] = (uint8_t)((lv < 1) ? 1 : (lv > 15 ? 15 : lv));
        }
        max7219_set_module_intensities(z);
        for (int dx = 0; dx < half_w; dx++) {
            int lx = 19 - dx;
            int rx = 20 + dx;
            for (int y = 2; y <= 5; y++) {
                fb_set(fb, lx, y);
                fb_set(fb, rx, y);
            }
        }
    } else {
        s_next_ms = now_ms + 40u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
        for (int i = 0; i < 20; i++) fb_set(fb, (int)(next_rng() % W), (int)(next_rng() % H));
    }

    max7219_flush(fb);
}
