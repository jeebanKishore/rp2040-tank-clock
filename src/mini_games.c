#include "mini_games.h"
#include "config.h"
#include "max7219.h"
#include <stdio.h>
#include <string.h>

#define ARENA_W 40
#define ARENA_H 8
#define SNAKE_MAX 64

static uint32_t g_rng = 0x12345678u;
static uint32_t rng_next(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < ARENA_W && y >= 0 && y < ARENA_H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static game_id_t g_game = GAME_SNAKE;
static bool g_game_over = false;
static uint16_t g_score = 0;
static uint32_t g_next_tick_ms = 0;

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

void mini_games_start(game_id_t id, uint32_t seed) {
    g_game = id;
    g_rng = seed ? seed : 0xA5A55A5Au;
    g_game_over = false;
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
    } else {
        p1_y = 3; p2_y = 3;
        ball_x = 20; ball_y = 4;
        ball_dx = 1; ball_dy = 1;
    }
}

bool mini_games_step(game_btn_t btn, uint32_t now_ms, uint16_t *out_score, bool *eat_chirp) {
    *eat_chirp = false;
    if (btn == GB_BACK) return false;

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
