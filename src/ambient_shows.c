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

// Anime show states
#define SAKURA_PETALS 14
static int8_t sak_x[SAKURA_PETALS], sak_y[SAKURA_PETALS];
static uint8_t kame_tick = 0;
static int8_t neko_x = 0;
static uint8_t neko_tick = 0;

static const uint8_t SINE_16[16] = {3, 4, 5, 6, 7, 6, 5, 4, 3, 2, 1, 0, 0, 1, 2, 3};

// 8x7 Chibi Neko (cat) sprite, two walk frames (MSB = left)
static const uint8_t NEKO_SPRITE[2][7] = {
    {0x42, 0xE7, 0x99, 0xFF, 0x7E, 0x3C, 0x24}, // frame 0: legs apart
    {0x42, 0xE7, 0xFF, 0xFF, 0x7E, 0x3C, 0x18}, // frame 1: blink + legs together
};

// 8x8 Swastik (2-px bold arms, exact 4-way symmetry across all 8x8 LEDs)
static const uint8_t SPRITE_SWASTIK[8] = {
    0xDF, // ##.#####
    0xDF, // ##.#####
    0xD8, // ##.##...
    0xFF, // ########
    0xFF, // ########
    0x1B, // ...##.##
    0xFB, // #####.##
    0xFB  // #####.##
};

// 8x8 Om symbol (full 8 rows)
static const uint8_t SPRITE_OM[8] = {
    0x0C, // ....##..
    0x1E, // ...####.
    0x60, // .##.....
    0x3C, // ..####..
    0x7F, // .#######
    0xC3, // ##....##
    0x67, // .##..###
    0x3C  // ..####..
};

// 8x8 Trishul (trident, full 8 rows)
static const uint8_t SPRITE_TRISHUL[8] = {
    0x99, // #..##..#
    0x99, // #..##..#
    0xFF, // ########
    0x18, // ...##...
    0x3C, // ..####..
    0x18, // ...##...
    0x18, // ...##...
    0x18  // ...##...
};

// Diya (oil lamp, full 8 rows) base + 2 flame frames
static const uint8_t SPRITE_DIYA[2][8] = {
    {0x08, 0x1C, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C}, // flame center
    {0x10, 0x18, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C}  // flame sway
};

static uint8_t sacred_tick = 0;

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
    if (id == SHOW_RAIN) {
        for (int x = 0; x < W; x++) rain_y[x] = (int8_t)(-(int)(next_rng() % 12));
    } else if (id == SHOW_WAVE) {
        wave_phase = 0;
    } else if (id == SHOW_LIFE) {
        seed_life();
    } else if (id == SHOW_SAKURA) {
        for (int i = 0; i < SAKURA_PETALS; i++) {
            sak_x[i] = (int8_t)(next_rng() % W);
            sak_y[i] = (int8_t)(next_rng() % H);
        }
    } else if (id == SHOW_KAMEH) {
        kame_tick = 0;
    } else if (id == SHOW_NEKO) {
        neko_x = -8;
        neko_tick = 0;
    } else {
        sacred_tick = 0;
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
    } else if (id == SHOW_SAKURA) {
        // Falling cherry blossoms drifting diagonally in the wind
        s_next_ms = now_ms + 110u;
        for (int i = 0; i < SAKURA_PETALS; i++) {
            sak_x[i] = (int8_t)((sak_x[i] + W - (1 + (i & 1))) % W);
            if ((i & 1) == 0 || (now_ms & 1u)) {
                sak_y[i]++;
            }
            if (sak_y[i] >= H) {
                sak_y[i] = 0;
                sak_x[i] = (int8_t)(next_rng() % W);
            }
            fb_set(fb, sak_x[i], sak_y[i]);
            if ((i % 3) == 0) fb_set(fb, (sak_x[i] + 1) % W, sak_y[i]);
        }
    } else if (id == SHOW_KAMEH) {
        // Anime energy charge -> full 40-px beam blast!
        s_next_ms = now_ms + 70u;
        kame_tick = (uint8_t)((kame_tick + 1u) % 44u);

        // Fighter silhouette on left (cols 1..3)
        fb_set(fb, 2, 1); fb_set(fb, 2, 2);
        fb_set(fb, 1, 3); fb_set(fb, 2, 3); fb_set(fb, 3, 3);
        fb_set(fb, 2, 4); fb_set(fb, 2, 5);
        fb_set(fb, 1, 6); fb_set(fb, 3, 6);

        if (kame_tick < 18) {
            // Charge orb pulsing at cols 5..7
            int r = (kame_tick / 5);
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = 0; dx <= (r > 1 ? 2 : 1); dx++) {
                    if ((kame_tick & 1u) || dx == 0) fb_set(fb, 5 + dx, 3 + dy);
                }
            }
            if (kame_tick & 1u) {
                fb_set(fb, (int)(next_rng() % 12), (int)(next_rng() % H));
            }
        } else if (kame_tick < 36) {
            // Beam shoots across x = 6..39
            int reach = 6 + (kame_tick - 18) * 3;
            if (reach > W) reach = W;
            for (int x = 5; x < reach; x++) {
                fb_set(fb, x, 3);
                fb_set(fb, x, 4);
                if (((x + kame_tick) & 3u) == 0) {
                    fb_set(fb, x, 2);
                    fb_set(fb, x, 5);
                }
            }
            if (reach == W) {
                for (int y = 0; y < H; y++) {
                    if ((y + kame_tick) & 1u) fb_set(fb, 39, y);
                }
            }
        }
    } else if (id == SHOW_NEKO) {
        // Cute chibi anime cat walking across the 40x8 display
        s_next_ms = now_ms + 115u;
        neko_tick++;
        if ((neko_tick & 1u) == 0) {
            if (++neko_x > W) neko_x = -8;
        }
        uint8_t frame = ((neko_tick / 4u) & 3u) == 3u ? 1u : 0u;
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 8; c++) {
                if (NEKO_SPRITE[frame][r] & (0x80u >> c)) {
                    fb_set(fb, neko_x + c, 1 + r);
                }
            }
        }
        // Wagging tail behind cat
        int tail_y = (neko_tick & 2u) ? 4 : 5;
        fb_set(fb, neko_x - 1, 5);
        fb_set(fb, neko_x - 2, tail_y);
    } else if (id == SHOW_SWASTK) {
        s_next_ms = now_ms + 180u;
        sacred_tick++;
        draw_8x8_at(fb, 16, SPRITE_SWASTIK);
        // Radiating temple aura dots flanking left & right
        int d = sacred_tick % 4;
        fb_set(fb, 12 - d * 2, 1); fb_set(fb, 12 - d * 2, 5);
        fb_set(fb, 27 + d * 2, 1); fb_set(fb, 27 + d * 2, 5);
    } else if (id == SHOW_OM) {
        s_next_ms = now_ms + 180u;
        sacred_tick++;
        draw_8x8_at(fb, 16, SPRITE_OM);
        // Flanking flickering diyas
        uint8_t df = sacred_tick & 1u;
        draw_8x8_at(fb, 4, SPRITE_DIYA[df]);
        draw_8x8_at(fb, 28, SPRITE_DIYA[df ^ 1u]);
    } else if (id == SHOW_JAGNT) {
        // Lord Jagannath: iconic round Chaka Akhi eyes, tilak, and broad smile
        s_next_ms = now_ms + 220u;
        sacred_tick++;
        bool blink = (sacred_tick % 14) == 0;
        // Tilak on forehead (center x=19..20, y=0..2)
        fb_set(fb, 19, 0); fb_set(fb, 20, 0);
        fb_set(fb, 19, 1); fb_set(fb, 20, 1);
        fb_set(fb, 19, 2); fb_set(fb, 20, 2);
        // Left & Right large round eyes (centers x=13, x=26)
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
                fb_set(fb, cx, 2); // pupil
            }
        }
        // Broad crescent smile (y=6..7)
        for (int x = 14; x <= 25; x++) {
            int y = (x <= 15 || x >= 24) ? 6 : 7;
            fb_set(fb, x, y);
        }
        // Flanking temple lamp glow
        uint8_t df = sacred_tick & 1u;
        draw_8x8_at(fb, 1, SPRITE_DIYA[df]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[df ^ 1u]);
    } else if (id == SHOW_TRISHL) {
        s_next_ms = now_ms + 150u;
        sacred_tick++;
        draw_8x8_at(fb, 16, SPRITE_TRISHUL);
        // Pulsing energy waves outward
        int w = (sacred_tick % 5) * 3;
        for (int y = 2; y <= 5; y += 3) {
            fb_set(fb, 14 - w, y);
            fb_set(fb, 25 + w, y);
        }
    } else if (id == SHOW_DIYA) {
        s_next_ms = now_ms + 180u;
        sacred_tick++;
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            draw_8x8_at(fb, m * 8, SPRITE_DIYA[(sacred_tick + m) & 1u]);
        }
    } else {
        s_next_ms = now_ms + 120u;
        for (int i = 0; i < 22; i++) {
            fb_set(fb, (int)(next_rng() % W), (int)(next_rng() % H));
        }
    }

    max7219_flush(fb);
}
