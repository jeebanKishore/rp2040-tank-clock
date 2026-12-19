// ============================================================================
// mini_games.c — 6 playable 40x8 arcade games + AI auto-play demo driver
// ============================================================================
// Games: SNAKE, JUMP, PONG, BREAKOUT, SPACE IMPACT, DINO RUN.
// Uses fixed-size static state, xorshift32 PRNG, and zero heap allocation.
// ============================================================================

#include "mini_games.h"
#include "config.h"
#include "max7219.h"
#include <stdio.h>
#include <string.h>

#define ARENA_W 40
#define ARENA_H 8
#define SNAKE_MAX 64

static uint32_t g_rng = 0x12345678u;
// Advance xorshift32 PRNG and return a pseudo-random 32-bit value.
static uint32_t rng_next(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

// Safely set pixel (x, y) inside the 40x8 game framebuffer.
static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < ARENA_W && y >= 0 && y < ARENA_H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static game_id_t g_game = GAME_SNAKE;
static bool g_game_over = false;
static bool g_tick_init = false;
static uint16_t g_score = 0;
static uint32_t g_next_tick_ms = 0;
static uint32_t g_ai_p_ms = 0;
static uint32_t g_ai_s_ms = 0;

// Snake state
static int8_t sn_x[SNAKE_MAX], sn_y[SNAKE_MAX];
static uint8_t sn_len;
static int8_t sn_dx, sn_dy;
static int8_t sn_last_dx, sn_last_dy;
static int8_t food_x, food_y;

// Jump state
static int8_t jmp_y, jmp_vy;
static int8_t obs_x, obs_h;

// Pong state
static int8_t p1_y, p2_y;
static int8_t ball_x, ball_y, ball_dx, ball_dy;

// 5-zone impact flash state
static uint8_t  g_mod_flash[MAX7219_NUM_MODULES];
static uint32_t g_flash_decay_ms = 0;
// Trigger a brief per-module hardware intensity flash at horizontal coordinate x.
static void flash_trigger(int x, uint8_t level) {
    int m = x / 8;
    if (m >= 0 && m < MAX7219_NUM_MODULES && level > g_mod_flash[m]) {
        g_mod_flash[m] = level;
    }
}
// Decay active per-module impact flashes back toward base brightness base_b.
static void flash_tick(uint32_t now_ms, uint8_t base_b) {
    if ((int32_t)(now_ms - g_flash_decay_ms) >= 0) {
        g_flash_decay_ms = now_ms + 16u;
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            if (g_mod_flash[m] > base_b) g_mod_flash[m]--;
            else g_mod_flash[m] = base_b;
        }
        max7219_set_module_intensities(g_mod_flash);
    }
}

// Breakout state (40x8, Q8 sub-pixel ball, 4 stages)
static int32_t brk_bx_q8, brk_by_q8, brk_dx_q8, brk_dy_q8;
static int8_t  brk_py;
static uint8_t brk_bricks[15];
static uint8_t brk_stage;
static uint8_t brk_charge_cnt;
static bool    brk_blaster_armed;
static int8_t  brk_bolt_x, brk_bolt_y;

static void brk_load_stage(uint8_t stg) {
    memset(brk_bricks, 0, sizeof(brk_bricks));
    uint8_t s = stg & 3u;
    for (int i = 0; i < 15; i++) {
        if (s == 0) brk_bricks[i] = (i % 2 == 0) ? 0xFFu : 0x00u;           // Wall
        else if (s == 1) brk_bricks[i] = (i & 1) ? 0xAAu : 0x55u;          // Checker
        else if (s == 2) brk_bricks[i] = (i < 8) ? (uint8_t)(0xFFu >> i) : 0x3Cu; // Chevron
        else brk_bricks[i] = (i == 0 || i == 1 || i == 6 || i == 7 || i == 12 || i == 13) ? 0xFFu : 0x00u;
    }
}

// Space Impact state (40x8)
static int8_t  sp_ship_y;
static int8_t  sp_bolt_x[4], sp_bolt_y[4];
static int32_t sp_en_x_q8[6];
static int8_t  sp_en_y[6];
static uint8_t sp_en_type[6]; // 0=dead, 1=drone, 2=cruiser, 3=gate
static uint32_t sp_spawn_ms;

// Dino Run state (40x8)
static int32_t dino_y_q8, dino_vy_q8;
static bool    dino_duck;
static int32_t dino_ox_q8[3];
static uint8_t dino_otype[3]; // 0=dead, 1=small, 2=tall, 3=ptero_hi, 4=ptero_lo
static uint32_t dino_spawn_ms;
static uint16_t dino_last_100;

static void spawn_food(void) {
    for (int tries = 0; tries < 50; tries++) {
        int8_t fx = (int8_t)(rng_next() % ARENA_W);
        int8_t fy = (int8_t)(rng_next() % ARENA_H);
        bool hit = false;
        for (uint8_t i = 0; i < sn_len; i++) {
            if (sn_x[i] == fx && sn_y[i] == fy) { hit = true; break; }
        }
        if (!hit) { food_x = fx; food_y = fy; return; }
    }
}

// Initialize and reset game state for the requested game_id_t.
void mini_games_start(game_id_t id, uint32_t seed) {
    g_game = id;
    g_rng = seed ? seed : 0xA5A55A5Au;
    g_game_over = false;
    g_tick_init = false;
    g_score = 0;
    g_next_tick_ms = 0;

    if (id == GAME_SNAKE) {
        sn_len = 4;
        for (uint8_t i = 0; i < sn_len; i++) {
            sn_x[i] = (int8_t)(12 - i);
            sn_y[i] = 4;
        }
        sn_dx = 1; sn_dy = 0;
        sn_last_dx = 1; sn_last_dy = 0;
        spawn_food();
    } else if (id == GAME_JUMP) {
        jmp_y = 6; jmp_vy = 0;
        obs_x = 39; obs_h = 2;
    } else if (id == GAME_BREAKOUT) {
        brk_py = 3;
        brk_bx_q8 = 8 * 256; brk_by_q8 = 4 * 256;
        brk_dx_q8 = 110; brk_dy_q8 = 70;
        brk_stage = 0; brk_charge_cnt = 0; brk_blaster_armed = false; brk_bolt_x = -1;
        brk_load_stage(0);
        memset(g_mod_flash, 6, sizeof(g_mod_flash));
    } else if (id == GAME_SPACE) {
        sp_ship_y = 4;
        for (int i = 0; i < 4; i++) sp_bolt_x[i] = -1;
        for (int i = 0; i < 6; i++) sp_en_type[i] = 0;
        sp_spawn_ms = 0;
        memset(g_mod_flash, 5, sizeof(g_mod_flash));
    } else if (id == GAME_DINO) {
        dino_y_q8 = 6 * 256; dino_vy_q8 = 0; dino_duck = false;
        for (int i = 0; i < 3; i++) dino_otype[i] = 0;
        dino_spawn_ms = 0; dino_last_100 = 0;
        memset(g_mod_flash, 5, sizeof(g_mod_flash));
    } else {
        p1_y = 3; p2_y = 3;
        ball_x = 20; ball_y = 4;
        ball_dx = 1; ball_dy = 1;
    }
}

// Advance the active game by one frame; returns false on game over.
bool mini_games_step(game_btn_t btn, bool down_held, uint32_t now_ms,
                     uint16_t *out_score, bool *eat_chirp) {
    *eat_chirp = false;
    if (btn == GB_BACK) { *out_score = g_score; return false; }

    if (g_game_over) {
        char buf[16];
        snprintf(buf, sizeof(buf), "SC:%03u", g_score);
        max7219_draw_text(buf);
        if (btn == GB_OK) {
            mini_games_start(g_game, now_ms ^ 0x55AAu);
        }
        *out_score = g_score;
        return true;
    }

    // Immediate input handling (guard against 180-deg reversal between ticks)
    if (g_game == GAME_SNAKE) {
        if (btn == GB_UP && sn_last_dy != 1)         { sn_dx = 0;  sn_dy = -1; }
        else if (btn == GB_DOWN && sn_last_dy != -1) { sn_dx = 0;  sn_dy = 1;  }
        else if (btn == GB_LEFT && sn_last_dx != 1)  { sn_dx = -1; sn_dy = 0;  }
        else if (btn == GB_RIGHT && sn_last_dx != -1){ sn_dx = 1;  sn_dy = 0;  }
    } else if (g_game == GAME_JUMP) {
        if ((btn == GB_UP || btn == GB_OK) && jmp_y == 6) {
            jmp_vy = -2;
        }
    } else if (g_game == GAME_PONG) {
        if (btn == GB_UP && p1_y > 0) p1_y--;
        else if (btn == GB_DOWN && p1_y < 5) p1_y++;
    } else if (g_game == GAME_BREAKOUT) {
        if (btn == GB_UP && brk_py > 0) brk_py--;
        else if (btn == GB_DOWN && brk_py < 5) brk_py++;
        else if (btn == GB_OK && brk_blaster_armed && brk_bolt_x < 0) {
            brk_blaster_armed = false;
            brk_bolt_x = 2; brk_bolt_y = (int8_t)(brk_py + 1);
            flash_trigger(1, 12);
        }
    } else if (g_game == GAME_SPACE) {
        if (btn == GB_UP && sp_ship_y > 1) sp_ship_y--;
        else if (btn == GB_DOWN && sp_ship_y < 6) sp_ship_y++;
        else if (btn == GB_OK) {
            for (int i = 0; i < 4; i++) {
                if (sp_bolt_x[i] < 0) {
                    sp_bolt_x[i] = 3; sp_bolt_y[i] = sp_ship_y;
                    flash_trigger(0, 10);
                    break;
                }
            }
        }
    } else if (g_game == GAME_DINO) {
        dino_duck = down_held;
        if ((btn == GB_UP || btn == GB_OK) && dino_y_q8 >= 6 * 256) {
            dino_vy_q8 = -310;
        } else if (btn == GB_DOWN && dino_y_q8 < 6 * 256) {
            dino_vy_q8 += 180; // fast drop
        }
    }

    if (!g_tick_init) {
        g_tick_init = true;
        g_next_tick_ms = now_ms;
        g_flash_decay_ms = now_ms;
        sp_spawn_ms = now_ms;
        dino_spawn_ms = now_ms;
        g_ai_p_ms = now_ms;
        g_ai_s_ms = now_ms;
    }

    if ((int32_t)(now_ms - g_next_tick_ms) < 0) {
        *out_score = g_score;
        return true;
    }

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    if (g_game == GAME_SNAKE) {
        uint32_t spd = (g_score < 20) ? (150u - (uint32_t)g_score * 3u) : 90u;
        g_next_tick_ms = now_ms + spd;

        int8_t nx = (int8_t)((sn_x[0] + sn_dx + ARENA_W) % ARENA_W);
        int8_t ny = (int8_t)((sn_y[0] + sn_dy + ARENA_H) % ARENA_H);
        sn_last_dx = sn_dx;
        sn_last_dy = sn_dy;

        for (uint8_t i = 0; i < sn_len; i++) {
            if (sn_x[i] == nx && sn_y[i] == ny) {
                g_game_over = true;
                *out_score = g_score;
                return true;
            }
        }

        bool ate = (nx == food_x && ny == food_y);
        if (ate && sn_len < SNAKE_MAX) sn_len++;
        for (int i = (int)sn_len - 1; i > 0; i--) {
            sn_x[i] = sn_x[i - 1];
            sn_y[i] = sn_y[i - 1];
        }
        sn_x[0] = nx; sn_y[0] = ny;

        if (ate) {
            g_score++;
            *eat_chirp = true;
            spawn_food();
        }

        for (uint8_t i = 0; i < sn_len; i++) fb_set(fb, sn_x[i], sn_y[i]);
        if ((now_ms / 150u) & 1u) fb_set(fb, food_x, food_y);
    } else if (g_game == GAME_JUMP) {
        g_next_tick_ms = now_ms + 75u;

        jmp_y += jmp_vy;
        if (jmp_y < 6) jmp_vy++;
        if (jmp_y >= 6) { jmp_y = 6; jmp_vy = 0; }

        if (--obs_x < 0) {
            obs_x = 39;
            obs_h = (int8_t)(1 + (rng_next() % 3));
            g_score++;
            *eat_chirp = true;
        }

        if (obs_x == 5 && jmp_y > (7 - obs_h)) {
            g_game_over = true;
            *out_score = g_score;
            return true;
        }

        for (int x = 0; x < ARENA_W; x++) fb_set(fb, x, 7);
        fb_set(fb, 5, jmp_y);
        fb_set(fb, 5, jmp_y - 1);
        for (int h = 0; h < obs_h; h++) fb_set(fb, obs_x, 6 - h);
    } else if (g_game == GAME_BREAKOUT) {
        g_next_tick_ms = now_ms + 8u; // 120 Hz Q8 physics
        flash_tick(now_ms, 6);
        brk_bx_q8 += brk_dx_q8;
        brk_by_q8 += brk_dy_q8;
        int bx = (int)(brk_bx_q8 >> 8);
        int by = (int)(brk_by_q8 >> 8);
        if (by <= 0) { brk_by_q8 = 0; brk_dy_q8 = (brk_dy_q8 < 0) ? -brk_dy_q8 : brk_dy_q8; }
        if (by >= 7) { brk_by_q8 = 7 * 256; brk_dy_q8 = (brk_dy_q8 > 0) ? -brk_dy_q8 : brk_dy_q8; }
        if (bx >= 39) { brk_bx_q8 = 39 * 256; brk_dx_q8 = -brk_dx_q8; }

        if (bx <= 1) {
            if (by >= brk_py && by <= brk_py + 2) {
                brk_bx_q8 = 2 * 256;
                brk_dx_q8 = (brk_dx_q8 < 0) ? -brk_dx_q8 : brk_dx_q8;
                if (by == brk_py) brk_dy_q8 = -180;
                else if (by == brk_py + 2) brk_dy_q8 = 180;
                else brk_dy_q8 = (brk_dy_q8 >= 0) ? 70 : -70;
                flash_trigger(1, 12);
            } else if (bx < 0) {
                g_game_over = true; *out_score = g_score; return true;
            }
        }
        if (bx >= 24 && bx <= 38 && by >= 0 && by < 8) {
            int bi = bx - 24;
            if (brk_bricks[bi] & (1u << by)) {
                brk_bricks[bi] &= (uint8_t)~(1u << by);
                brk_dx_q8 = -brk_dx_q8;
                g_score++; *eat_chirp = true;
                flash_trigger(bx, 15);
                if (++brk_charge_cnt >= 5) { brk_charge_cnt = 0; brk_blaster_armed = true; }
            }
        }
        if (brk_bolt_x >= 0) {
            brk_bolt_x += 1;
            if (brk_bolt_x >= 24 && brk_bolt_x <= 38) {
                int bi = brk_bolt_x - 24;
                if (brk_bricks[bi] & (1u << brk_bolt_y)) {
                    brk_bricks[bi] &= (uint8_t)~(1u << brk_bolt_y);
                    brk_bolt_x = -1;
                    g_score++; *eat_chirp = true;
                    flash_trigger(24 + bi, 15);
                }
            }
            if (brk_bolt_x > 39) brk_bolt_x = -1;
        }
        bool any = false;
        for (int i = 0; i < 15; i++) if (brk_bricks[i]) { any = true; break; }
        if (!any) { brk_stage++; brk_load_stage(brk_stage); brk_bx_q8 = 8 * 256; brk_dx_q8 = 120 + brk_stage * 10; }
        for (int r = 0; r < 3; r++) {
            if (r == 1 && brk_blaster_armed && ((now_ms / 83u) & 1u)) continue;
            fb_set(fb, 1, brk_py + r);
        }
        for (int i = 0; i < 15; i++) {
            for (int y = 0; y < 8; y++) if (brk_bricks[i] & (1u << y)) fb_set(fb, 24 + i, y);
        }
        if (brk_bolt_x >= 0) fb_set(fb, brk_bolt_x, brk_bolt_y);
        fb_set(fb, bx, by);
    } else if (g_game == GAME_SPACE) {
        g_next_tick_ms = now_ms + 8u;
        flash_tick(now_ms, 5);
        if ((int32_t)(now_ms - sp_spawn_ms) >= 0) {
            sp_spawn_ms = now_ms + (g_score < 30 ? (900u - g_score * 15u) : 450u);
            for (int i = 0; i < 6; i++) {
                if (sp_en_type[i] == 0) {
                    sp_en_type[i] = (uint8_t)(1 + (rng_next() % 3));
                    sp_en_x_q8[i] = 39 * 256;
                    sp_en_y[i] = (int8_t)(1 + (rng_next() % 6));
                    break;
                }
            }
        }
        for (int i = 0; i < 4; i++) {
            if (sp_bolt_x[i] >= 0) {
                sp_bolt_x[i] += 2;
                if (sp_bolt_x[i] > 39) sp_bolt_x[i] = -1;
            }
        }
        int32_t espd = 45 + (int32_t)(g_score > 40 ? 40 : g_score);
        for (int i = 0; i < 6; i++) {
            if (!sp_en_type[i]) continue;
            sp_en_x_q8[i] -= espd;
            int ex = (int)(sp_en_x_q8[i] >> 8);
            int ey = sp_en_y[i];
            if (ex < 0) { sp_en_type[i] = 0; continue; }
            for (int b = 0; b < 4; b++) {
                if (sp_bolt_x[b] >= 0 && sp_bolt_x[b] >= ex - 1 && sp_bolt_x[b] <= ex + 1 &&
                    sp_bolt_y[b] >= ey - 1 && sp_bolt_y[b] <= ey + 1) {
                    sp_bolt_x[b] = -1; sp_en_type[i] = 0;
                    g_score += 2; *eat_chirp = true;
                    flash_trigger(ex, 15);
                    break;
                }
            }
            if (!sp_en_type[i]) continue;
            if (ex <= 2 && ey >= sp_ship_y - 1 && ey <= sp_ship_y + 1) {
                g_game_over = true; *out_score = g_score; return true;
            }
            if (sp_en_type[i] == 1) fb_set(fb, ex, ey);
            else if (sp_en_type[i] == 2) { fb_set(fb, ex, ey); fb_set(fb, ex + 1, ey); fb_set(fb, ex, ey + 1); fb_set(fb, ex + 1, ey + 1); }
            else { fb_set(fb, ex, ey - 1); fb_set(fb, ex, ey); fb_set(fb, ex, ey + 1); }
        }
        fb_set(fb, 1, sp_ship_y - 1); fb_set(fb, 1, sp_ship_y + 1); fb_set(fb, 2, sp_ship_y);
        for (int i = 0; i < 4; i++) if (sp_bolt_x[i] >= 0) fb_set(fb, sp_bolt_x[i], sp_bolt_y[i]);
    } else if (g_game == GAME_DINO) {
        g_next_tick_ms = now_ms + 8u;
        flash_tick(now_ms, 5);
        dino_y_q8 += dino_vy_q8;
        if (dino_y_q8 < 6 * 256) dino_vy_q8 += 16;
        else { dino_y_q8 = 6 * 256; dino_vy_q8 = 0; }
        int dy = (int)(dino_y_q8 >> 8);
        if ((int32_t)(now_ms - dino_spawn_ms) >= 0) {
            dino_spawn_ms = now_ms + 850u + (rng_next() % 650u);
            for (int i = 0; i < 3; i++) {
                if (!dino_otype[i]) {
                    uint8_t mx = (g_score >= 25) ? 4u : 2u;
                    dino_otype[i] = (uint8_t)(1 + (rng_next() % mx));
                    dino_ox_q8[i] = 39 * 256;
                    break;
                }
            }
        }
        int32_t dspd = 70 + (int32_t)(g_score > 60 ? 60 : g_score);
        for (int i = 0; i < 3; i++) {
            if (!dino_otype[i]) continue;
            dino_ox_q8[i] -= dspd;
            int ox = (int)(dino_ox_q8[i] >> 8);
            if (ox < -2) {
                dino_otype[i] = 0; g_score++;
                if (g_score / 100u > dino_last_100) {
                    dino_last_100 = (uint16_t)(g_score / 100u);
                    *eat_chirp = true;
                    for (int m = 0; m < MAX7219_NUM_MODULES; m++) g_mod_flash[m] = 14;
                }
                continue;
            }
            if (dino_otype[i] == 1) { fb_set(fb, ox, 6); fb_set(fb, ox, 5); if (ox >= 4 && ox <= 6 && dy >= 5) { g_game_over = true; *out_score = g_score; return true; } }
            else if (dino_otype[i] == 2) { for (int r = 4; r <= 6; r++) { fb_set(fb, ox, r); fb_set(fb, ox + 1, r); } if (ox >= 3 && ox <= 6 && dy >= 4) { g_game_over = true; *out_score = g_score; return true; } }
            else {
                int py = (dino_otype[i] == 3) ? 3 : 5;
                int f = ((now_ms / 140u) & 1u);
                fb_set(fb, ox, py); fb_set(fb, ox + 1, py + f); fb_set(fb, ox + 2, py);
                if (ox >= 2 && ox <= 6) {
                    if (dino_otype[i] == 3 && !dino_duck) { g_game_over = true; *out_score = g_score; return true; }
                    if (dino_otype[i] == 4 && dy >= 4) { g_game_over = true; *out_score = g_score; return true; }
                }
            }
        }
        int scroll = (int)(now_ms / 35u);
        for (int x = 0; x < ARENA_W; x++) if (((x + scroll) & 3) != 0) fb_set(fb, x, 7);
        if (dino_duck && dy == 6) {
            fb_set(fb, 4, 5); fb_set(fb, 5, 5); fb_set(fb, 6, 5); fb_set(fb, 7, 5);
            fb_set(fb, 4, 6); fb_set(fb, 6, 6);
        } else {
            fb_set(fb, 5, dy - 3); fb_set(fb, 6, dy - 3);
            fb_set(fb, 4, dy - 2); fb_set(fb, 5, dy - 2);
            fb_set(fb, 4, dy - 1); fb_set(fb, 5, dy - 1);
            int leg = ((now_ms / 90u) & 1u);
            fb_set(fb, 4 + leg, dy);
        }
    } else {
        g_next_tick_ms = now_ms + 70u;

        ball_x += ball_dx;
        ball_y += ball_dy;
        if (ball_y <= 0) { ball_y = 0; ball_dy = 1; }
        if (ball_y >= 7) { ball_y = 7; ball_dy = -1; }

        // Simple AI for right paddle
        if (ball_y > p2_y + 1 && p2_y < 5) p2_y++;
        else if (ball_y < p2_y + 1 && p2_y > 0) p2_y--;

        if (ball_x <= 2) {
            if (ball_y >= p1_y && ball_y <= p1_y + 2) {
                ball_dx = 1;
                g_score++;
                *eat_chirp = true;
            } else {
                g_game_over = true;
                *out_score = g_score;
                return true;
            }
        } else if (ball_x >= 37) {
            if (ball_y >= p2_y && ball_y <= p2_y + 2) {
                ball_dx = -1;
            } else {
                ball_x = 20; ball_y = 4; ball_dx = -1;
                g_score += 3;
                *eat_chirp = true;
            }
        }

        for (int i = 0; i < 3; i++) {
            fb_set(fb, 1, p1_y + i);
            fb_set(fb, 38, p2_y + i);
        }
        fb_set(fb, ball_x, ball_y);
    }

    max7219_flush(fb);
    *out_score = g_score;
    return true;
}

static uint32_t g_ai_restart_ms = 0;

static bool snake_ai_safe(int8_t dx, int8_t dy) {
    // Reject 180-deg reversal
    if (dx == -sn_last_dx && dy == -sn_last_dy) return false;
    int8_t nx = (int8_t)((sn_x[0] + dx + ARENA_W) % ARENA_W);
    int8_t ny = (int8_t)((sn_y[0] + dy + ARENA_H) % ARENA_H);
    for (uint8_t i = 0; i < sn_len; i++) {
        if (sn_x[i] == nx && sn_y[i] == ny) return false;
    }
    return true;
}

// Drive one frame of the active game with an autonomous AI player (ambient shows).
void mini_games_ai_step(uint32_t now_ms) {
    if (g_game_over) {
        if (g_ai_restart_ms == 0) {
            g_ai_restart_ms = now_ms + 800u;
        } else if ((int32_t)(now_ms - g_ai_restart_ms) >= 0) {
            g_ai_restart_ms = 0;
            mini_games_start(g_game, now_ms ^ 0xA53Cu);
        }
        return;
    }
    g_ai_restart_ms = 0;

    game_btn_t btn = GB_NONE;
    bool down_held = false;

    if (g_game == GAME_SNAKE) {
        static const int8_t DIRS[4][2] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
        static const game_btn_t DBTN[4] = {GB_UP, GB_DOWN, GB_LEFT, GB_RIGHT};
        int best_dist = 9999;
        int best_i = -1;
        for (int i = 0; i < 4; i++) {
            if (!snake_ai_safe(DIRS[i][0], DIRS[i][1])) continue;
            int nx = (sn_x[0] + DIRS[i][0] + ARENA_W) % ARENA_W;
            int ny = (sn_y[0] + DIRS[i][1] + ARENA_H) % ARENA_H;
            int dx = nx - food_x; if (dx < 0) dx = -dx;
            int dy = ny - food_y; if (dy < 0) dy = -dy;
            if (dx > ARENA_W / 2) dx = ARENA_W - dx;
            if (dy > ARENA_H / 2) dy = ARENA_H - dy;
            int dist = dx + dy;
            if (dist < best_dist) { best_dist = dist; best_i = i; }
        }
        if (best_i >= 0) btn = DBTN[best_i];
    } else if (g_game == GAME_JUMP) {
        if (obs_x >= 7 && obs_x <= 9 && jmp_y == 6) {
            btn = GB_UP;
        }
    } else if (g_game == GAME_PONG) {
        if (!g_tick_init) g_ai_p_ms = now_ms;
        if ((int32_t)(now_ms - g_ai_p_ms) >= 0) {
            g_ai_p_ms = now_ms + 45u;
            int target = ball_y - 1;
            if (target < 0) target = 0;
            if (target > 5) target = 5;
            if (p1_y < target) btn = GB_DOWN;
            else if (p1_y > target) btn = GB_UP;
        }
    } else if (g_game == GAME_SPACE) {
        if (!g_tick_init) g_ai_s_ms = now_ms;
        int best_x = 999, tgt_y = sp_ship_y;
        for (int i = 0; i < 6; i++) {
            if (!sp_en_type[i]) continue;
            int ex = (int)(sp_en_x_q8[i] >> 8);
            if (ex >= 0 && ex < best_x) { best_x = ex; tgt_y = sp_en_y[i]; }
        }
        if ((int32_t)(now_ms - g_ai_s_ms) >= 0) {
            g_ai_s_ms = now_ms + 55u;
            if (best_x < 999) {
                if (sp_ship_y < tgt_y) btn = GB_DOWN;
                else if (sp_ship_y > tgt_y) btn = GB_UP;
                else btn = GB_OK;
            }
        }
    } else if (g_game == GAME_DINO) {
        for (int i = 0; i < 3; i++) {
            if (!dino_otype[i]) continue;
            int ox = (int)(dino_ox_q8[i] >> 8);
            if (ox >= 6 && ox <= 13) {
                if (dino_otype[i] == 3) {
                    down_held = true;
                    btn = GB_DOWN;
                } else if (dino_y_q8 >= 6 * 256) {
                    btn = GB_UP;
                }
                break;
            }
        }
    }

    uint16_t dummy_sc = 0;
    bool dummy_eat = false;
    (void)mini_games_step(btn, down_held, now_ms, &dummy_sc, &dummy_eat);
}
