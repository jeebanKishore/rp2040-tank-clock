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

// Pong state (Q8 real bounce physics + independent AI reaction)
static int8_t  p1_y, p2_y;
static int32_t pong_bx_q8, pong_by_q8, pong_vx_q8, pong_vy_q8;
static int8_t  pong_p1_aim, pong_p2_aim;
static uint32_t pong_p2_ms;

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

// ES-132T Brick Game Classics shared union (only 1 game active at a time)
typedef union {
    struct {
        uint8_t lane;       // 0 = top (rows 1..3), 1 = bot (rows 4..6)
        uint8_t road_ph;
        int8_t  obs_x[3];
        uint8_t obs_lane[3];
        uint8_t obs_on[3];
    } race;
    struct {
        uint8_t col[40];    // bit y = row 0..7
        uint8_t type, rot, tgt_rot;
        int8_t  px, py, tgt_y;
        uint8_t clear_cnt;
        uint8_t clear_cols[4];
        uint32_t clear_until_ms;
        bool    ai_planned;
    } tet;
    struct {
        int8_t  px, py, pdir;
        int8_t  ex[3], ey[3], edir[3];
        uint8_t eon[3];
        int8_t  bx[4], by[4], bdx[4], bdy[4];
        uint8_t bon[4];     // 1 = player, 2 = enemy
        uint8_t bnk_x[4], bnk_y[4], bnk_hp[4]; // 4x 2x2 destructible bunkers
    } tank;
    struct {
        uint8_t wall[40];
        int8_t  ty;         // turret top y (0..5)
        int8_t  shot_x, shot_y;
        bool    shot_on;
        uint8_t adv_cnt;
        uint8_t clear_col;
        uint32_t clear_until_ms;
    } gap;
    struct {
        int8_t  fx, fy;
        uint8_t lane_pos[9];
        int8_t  lane_dir[9];
        uint8_t lane_len[9];
        uint8_t tick_cnt;
    } frog;
} bg_u_t;

static bg_u_t bg;

static void draw_brick_car(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y0, bool face_right) {
    int w0 = face_right ? 0 : 1;
    int w1 = face_right ? 2 : 3;
    fb_set(fb, x + w0, y0);     fb_set(fb, x + w1, y0);
    for (int c = 0; c < 4; c++) fb_set(fb, x + c, y0 + 1);
    fb_set(fb, x + w0, y0 + 2); fb_set(fb, x + w1, y0 + 2);
}

// 7 standard tetrominoes x 4 rotations (4x4 row-major, bit 15 = (0,0))
static uint16_t tet_mask(uint8_t t, uint8_t r) {
    static const uint16_t T[7][4] = {
        {0x0F00, 0x2222, 0x00F0, 0x4444}, // I
        {0x6600, 0x6600, 0x6600, 0x6600}, // O
        {0x4E00, 0x4640, 0x0E40, 0x4C40}, // T
        {0x2E00, 0x4460, 0x0E80, 0xC440}, // L
        {0x8E00, 0x6440, 0x0E20, 0x44C0}, // J
        {0x6C00, 0x4620, 0x06C0, 0x8C40}, // S
        {0xC600, 0x2640, 0x0C60, 0x4C80}  // Z
    };
    return T[t % 7u][r & 3u];
}

static bool tet_fits(const uint8_t col[40], uint8_t t, uint8_t r, int x, int y) {
    uint16_t m = tet_mask(t, r);
    for (int dy = 0; dy < 4; dy++) {
        for (int dx = 0; dx < 4; dx++) {
            if (!(m & (0x8000u >> (dy * 4 + dx)))) continue;
            int gx = x + dx, gy = y + dy;
            if (gx < 0 || gy < 0 || gy >= 8) return false;
            if (gx < 40 && (col[gx] & (1u << gy))) return false;
        }
    }
    return true;
}

static void tet_ai_plan(void) {
    int32_t best_sc = -999999;
    uint8_t best_r = 0;
    int8_t best_y = 2;
    for (uint8_t r = 0; r < 4; r++) {
        for (int8_t y = -2; y < 8; y++) {
            if (!tet_fits(bg.tet.col, bg.tet.type, r, bg.tet.px, y)) continue;
            int x = bg.tet.px;
            while (tet_fits(bg.tet.col, bg.tet.type, r, x - 1, y)) x--;
            uint8_t sim[40];
            memcpy(sim, bg.tet.col, 40);
            uint16_t m = tet_mask(bg.tet.type, r);
            int max_x = 0;
            for (int dy = 0; dy < 4; dy++) {
                for (int dx = 0; dx < 4; dx++) {
                    if (m & (0x8000u >> (dy * 4 + dx))) {
                        int gx = x + dx, gy = y + dy;
                        if (gx >= 0 && gx < 40 && gy >= 0 && gy < 8) {
                            sim[gx] |= (uint8_t)(1u << gy);
                            if (gx > max_x) max_x = gx;
                        }
                    }
                }
            }
            int clears = 0, holes = 0;
            for (int cx = 0; cx < 40; cx++) {
                if (sim[cx] == 0xFFu) clears++;
            }
            for (int row = 0; row < 8; row++) {
                bool seen = false;
                for (int cx = 39; cx >= 0; cx--) {
                    if (sim[cx] & (1u << row)) seen = true;
                    else if (seen) holes++;
                }
            }
            int32_t sc = clears * 200 - max_x * 12 - holes * 35;
            if (sc > best_sc) { best_sc = sc; best_r = r; best_y = y; }
        }
    }
    bg.tet.tgt_rot = best_r;
    bg.tet.tgt_y = best_y;
    bg.tet.ai_planned = true;
}

static void draw_brick_tank(uint8_t fb[MAX7219_NUM_MODULES][8], int cx, int cy, int dir) {
    // 3x3 '+' minus rear pixel (dir: 0=R, 1=L, 2=U, 3=D)
    fb_set(fb, cx, cy);
    if (dir != 1) fb_set(fb, cx + 1, cy);
    if (dir != 0) fb_set(fb, cx - 1, cy);
    if (dir != 3) fb_set(fb, cx, cy - 1);
    if (dir != 2) fb_set(fb, cx, cy + 1);
}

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
    max7219_set_intensity(5);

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
    } else if (id == GAME_CAR_RACE) {
        memset(&bg, 0, sizeof(bg));
        bg.race.obs_x[0] = 39; bg.race.obs_lane[0] = 1; bg.race.obs_on[0] = 1;
        bg.race.obs_x[1] = 24; bg.race.obs_lane[1] = 0; bg.race.obs_on[1] = 1;
    } else if (id == GAME_TETRIS) {
        memset(&bg, 0, sizeof(bg));
        bg.tet.type = (uint8_t)(rng_next() % 7u);
        bg.tet.px = 36; bg.tet.py = 2;
    } else if (id == GAME_TANK) {
        memset(&bg, 0, sizeof(bg));
        bg.tank.px = 3; bg.tank.py = 4; bg.tank.pdir = 0;
        for (int i = 0; i < 4; i++) {
            bg.tank.bnk_x[i] = (uint8_t)(10 + i * 7);
            bg.tank.bnk_y[i] = (uint8_t)((i & 1) ? 5 : 1);
            bg.tank.bnk_hp[i] = 0x0Fu;
        }
        for (int i = 0; i < 3; i++) {
            bg.tank.ex[i] = (int8_t)(22 + i * 7);
            bg.tank.ey[i] = (int8_t)(1 + (i * 2) % 6);
            bg.tank.edir[i] = 1;
            bg.tank.eon[i] = 1;
        }
    } else if (id == GAME_GAP_FILL) {
        memset(&bg, 0, sizeof(bg));
        bg.gap.ty = 2;
        for (int x = 32; x < 40; x++) {
            uint8_t m = (uint8_t)(rng_next() & 0xFFu);
            if (m == 0xFFu) m = 0xFEu;
            bg.gap.wall[x] = m;
        }
    } else if (id == GAME_FROGGER) {
        memset(&bg, 0, sizeof(bg));
        bg.frog.fx = 0; bg.frog.fy = 4;
        for (int l = 0; l < 9; l++) {
            bg.frog.lane_pos[l] = (uint8_t)(rng_next() % 8u);
            bg.frog.lane_dir[l] = (l & 1) ? -1 : 1;
            bg.frog.lane_len[l] = (uint8_t)(2u + (l & 1u));
        }
    } else {
        p1_y = 2; p2_y = 3;
        pong_bx_q8 = 20 * 256;
        pong_by_q8 = (int32_t)((1u + (rng_next() % 6u)) * 256u);
        pong_vx_q8 = (rng_next() & 1u) ? (int32_t)(48u + (rng_next() % 18u))
                                       : -(int32_t)(48u + (rng_next() % 18u));
        pong_vy_q8 = (rng_next() & 2u) ? (int32_t)(22u + (rng_next() % 20u))
                                       : -(int32_t)(22u + (rng_next() % 20u));
        pong_p1_aim = 0;
        pong_p2_aim = 0;
        pong_p2_ms  = 0;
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
            // Compact ducking dino (3x2)
            fb_set(fb, 4, 5); fb_set(fb, 5, 5); fb_set(fb, 6, 5);
            int leg = ((now_ms / 90u) & 1u);
            fb_set(fb, 4 + leg, 6);
        } else {
            // Compact standing/running dino (3x3)
            fb_set(fb, 5, dy - 2); fb_set(fb, 6, dy - 2);
            fb_set(fb, 4, dy - 1); fb_set(fb, 5, dy - 1);
            int leg = ((now_ms / 90u) & 1u);
            fb_set(fb, 4 + leg, dy);
        }
    } else if (g_game == GAME_PONG) {
        g_next_tick_ms = now_ms + 16u; // ~60 Hz Q8 bounce physics

        pong_bx_q8 += pong_vx_q8;
        pong_by_q8 += pong_vy_q8;
        if (pong_by_q8 <= 0) {
            pong_by_q8 = 0;
            if (pong_vy_q8 < 0) pong_vy_q8 = -pong_vy_q8;
        }
        if (pong_by_q8 >= 7 * 256) {
            pong_by_q8 = 7 * 256;
            if (pong_vy_q8 > 0) pong_vy_q8 = -pong_vy_q8;
        }

        int bx = (int)((pong_bx_q8 + 128) >> 8);
        int by = (int)((pong_by_q8 + 128) >> 8);
        if (by < 0) by = 0;
        if (by > 7) by = 7;

        // Independent Right AI: only tracks when ball heads right; idles toward center otherwise
        if ((int32_t)(now_ms - pong_p2_ms) >= 0) {
            pong_p2_ms = now_ms + 58u;
            int tgt = (pong_vx_q8 > 0) ? (by - 1 + pong_p2_aim) : 2;
            if (tgt < 0) tgt = 0;
            if (tgt > 5) tgt = 5;
            if (p2_y < tgt) p2_y++;
            else if (p2_y > tgt) p2_y--;
        }

        if (bx <= 2 && pong_vx_q8 < 0) {
            if (by >= p1_y && by <= p1_y + 2) {
                pong_bx_q8 = 2 * 256;
                int32_t spd = -pong_vx_q8 + 5;
                if (spd > 125) spd = 125;
                pong_vx_q8 = spd;
                int hit = by - p1_y;
                if (hit == 0)      pong_vy_q8 -= (int32_t)(20u + (rng_next() % 16u));
                else if (hit == 2) pong_vy_q8 += (int32_t)(20u + (rng_next() % 16u));
                else               pong_vy_q8 += (int32_t)(rng_next() % 17u) - 8;
                if (pong_vy_q8 > 82) pong_vy_q8 = 82;
                if (pong_vy_q8 < -82) pong_vy_q8 = -82;
                if (pong_vy_q8 >= 0 && pong_vy_q8 < 14) pong_vy_q8 = 14;
                if (pong_vy_q8 < 0 && pong_vy_q8 > -14) pong_vy_q8 = -14;
                pong_p2_aim = (int8_t)((int)(rng_next() % 3u) - 1);
                g_score++;
                *eat_chirp = true;
            } else if (bx <= 0) {
                g_game_over = true;
                *out_score = g_score;
                return true;
            }
        } else if (bx >= 37 && pong_vx_q8 > 0) {
            if (by >= p2_y && by <= p2_y + 2) {
                pong_bx_q8 = 37 * 256;
                int32_t spd = pong_vx_q8 + 5;
                if (spd > 125) spd = 125;
                pong_vx_q8 = -spd;
                int hit = by - p2_y;
                if (hit == 0)      pong_vy_q8 -= (int32_t)(20u + (rng_next() % 16u));
                else if (hit == 2) pong_vy_q8 += (int32_t)(20u + (rng_next() % 16u));
                else               pong_vy_q8 += (int32_t)(rng_next() % 17u) - 8;
                if (pong_vy_q8 > 82) pong_vy_q8 = 82;
                if (pong_vy_q8 < -82) pong_vy_q8 = -82;
                if (pong_vy_q8 >= 0 && pong_vy_q8 < 14) pong_vy_q8 = 14;
                if (pong_vy_q8 < 0 && pong_vy_q8 > -14) pong_vy_q8 = -14;
                pong_p1_aim = (int8_t)((int)(rng_next() % 3u) - 1);
            } else if (bx >= 39) {
                pong_bx_q8 = 20 * 256;
                pong_by_q8 = (int32_t)((1u + (rng_next() % 6u)) * 256u);
                pong_vx_q8 = -(int32_t)(48u + (rng_next() % 18u));
                pong_vy_q8 = (rng_next() & 1u) ? 26 : -26;
                g_score += 3;
                *eat_chirp = true;
            }
        }

        for (int i = 0; i < 3; i++) {
            fb_set(fb, 1, p1_y + i);
            fb_set(fb, 38, p2_y + i);
        }
        fb_set(fb, bx, by);
    } else if (g_game == GAME_CAR_RACE) {
        if (btn == GB_UP) bg.race.lane = 0;
        else if (btn == GB_DOWN) bg.race.lane = 1;
        uint32_t step_ms = (btn == GB_OK || btn == GB_RIGHT) ? 45u :
                           (g_score >= 30u ? 65u : (uint32_t)(105u - g_score));
        if (!g_tick_init) { g_next_tick_ms = now_ms + step_ms; g_tick_init = true; }
        if ((int32_t)(now_ms - g_next_tick_ms) >= 0) {
            g_next_tick_ms = now_ms + step_ms;
            bg.race.road_ph = (uint8_t)((bg.race.road_ph + 1u) % 3u);
            for (int i = 0; i < 3; i++) {
                if (!bg.race.obs_on[i]) continue;
                bg.race.obs_x[i]--;
                if (bg.race.obs_x[i] < -4) {
                    bg.race.obs_on[i] = 0;
                    g_score++; *eat_chirp = true;
                } else if (bg.race.obs_lane[i] == bg.race.lane &&
                           bg.race.obs_x[i] <= 5 && bg.race.obs_x[i] + 3 >= 2) {
                    g_game_over = true;
                }
            }
            int max_x = -10, free_slot = -1;
            for (int i = 0; i < 3; i++) {
                if (!bg.race.obs_on[i]) free_slot = i;
                else if (bg.race.obs_x[i] > max_x) max_x = bg.race.obs_x[i];
            }
            if (free_slot >= 0 && max_x <= 25) {
                bg.race.obs_on[free_slot] = 1;
                bg.race.obs_x[free_slot] = 39;
                bg.race.obs_lane[free_slot] = (uint8_t)(rng_next() & 1u);
            }
        }
        for (int x = 0; x < ARENA_W; x++) {
            if (((x + bg.race.road_ph) % 3) != 0) { fb_set(fb, x, 0); fb_set(fb, x, 7); }
        }
        draw_brick_car(fb, 2, bg.race.lane ? 4 : 1, true);
        for (int i = 0; i < 3; i++) {
            if (bg.race.obs_on[i]) draw_brick_car(fb, bg.race.obs_x[i], bg.race.obs_lane[i] ? 4 : 1, false);
        }
    } else if (g_game == GAME_TETRIS) {
        if (bg.tet.clear_cnt > 0) {
            if ((int32_t)(now_ms - bg.tet.clear_until_ms) >= 0) {
                for (int c = bg.tet.clear_cnt - 1; c >= 0; c--) {
                    int cx = bg.tet.clear_cols[c];
                    for (int x = cx; x < 39; x++) bg.tet.col[x] = bg.tet.col[x + 1];
                    bg.tet.col[39] = 0;
                }
                g_score += (uint16_t)(bg.tet.clear_cnt * 5u);
                bg.tet.clear_cnt = 0;
                *eat_chirp = true;
            }
        } else {
            if (btn == GB_UP && tet_fits(bg.tet.col, bg.tet.type, bg.tet.rot, bg.tet.px, bg.tet.py - 1)) bg.tet.py--;
            else if (btn == GB_DOWN && tet_fits(bg.tet.col, bg.tet.type, bg.tet.rot, bg.tet.px, bg.tet.py + 1)) bg.tet.py++;
            else if (btn == GB_OK) {
                uint8_t nr = (uint8_t)((bg.tet.rot + 1u) & 3u);
                if (tet_fits(bg.tet.col, bg.tet.type, nr, bg.tet.px, bg.tet.py)) bg.tet.rot = nr;
            } else if (btn == GB_LEFT) {
                while (tet_fits(bg.tet.col, bg.tet.type, bg.tet.rot, bg.tet.px - 1, bg.tet.py)) bg.tet.px--;
            }
            uint32_t step_ms = down_held ? 45u : (g_score >= 60u ? 80u : 130u);
            if (!g_tick_init) { g_next_tick_ms = now_ms + step_ms; g_tick_init = true; }
            if ((int32_t)(now_ms - g_next_tick_ms) >= 0) {
                g_next_tick_ms = now_ms + step_ms;
                if (tet_fits(bg.tet.col, bg.tet.type, bg.tet.rot, bg.tet.px - 1, bg.tet.py)) {
                    bg.tet.px--;
                } else {
                    uint16_t m = tet_mask(bg.tet.type, bg.tet.rot);
                    for (int dy = 0; dy < 4; dy++) {
                        for (int dx = 0; dx < 4; dx++) {
                            if (m & (0x8000u >> (dy * 4 + dx))) {
                                int gx = bg.tet.px + dx, gy = bg.tet.py + dy;
                                if (gx >= 0 && gx < 40 && gy >= 0 && gy < 8) bg.tet.col[gx] |= (uint8_t)(1u << gy);
                            }
                        }
                    }
                    for (int x = 0; x < 40 && bg.tet.clear_cnt < 4; x++) {
                        if (bg.tet.col[x] == 0xFFu) bg.tet.clear_cols[bg.tet.clear_cnt++] = (uint8_t)x;
                    }
                    if (bg.tet.clear_cnt > 0) bg.tet.clear_until_ms = now_ms + 300u;
                    bg.tet.type = (uint8_t)(rng_next() % 7u);
                    bg.tet.rot = 0; bg.tet.px = 36; bg.tet.py = 2; bg.tet.ai_planned = false;
                    if (!tet_fits(bg.tet.col, bg.tet.type, bg.tet.rot, bg.tet.px, bg.tet.py)) {
                        g_game_over = true;
                    }
                }
            }
        }
        bool blink7 = ((now_ms / 75u) & 1u) == 0;
        for (int x = 0; x < 40; x++) {
            bool is_clr = false;
            for (int c = 0; c < bg.tet.clear_cnt; c++) if (bg.tet.clear_cols[c] == x) is_clr = true;
            if (is_clr && !blink7) continue;
            for (int y = 0; y < 8; y++) if (bg.tet.col[x] & (1u << y)) fb_set(fb, x, y);
        }
        if (bg.tet.clear_cnt == 0) {
            uint16_t m = tet_mask(bg.tet.type, bg.tet.rot);
            for (int dy = 0; dy < 4; dy++) for (int dx = 0; dx < 4; dx++)
                if (m & (0x8000u >> (dy * 4 + dx))) fb_set(fb, bg.tet.px + dx, bg.tet.py + dy);
        }
    } else if (g_game == GAME_TANK) {
        if (btn == GB_UP && bg.tank.py > 1)         { bg.tank.py--; bg.tank.pdir = 2; }
        else if (btn == GB_DOWN && bg.tank.py < 6)   { bg.tank.py++; bg.tank.pdir = 3; }
        else if (btn == GB_LEFT && bg.tank.px > 1)   { bg.tank.px--; bg.tank.pdir = 1; }
        else if (btn == GB_RIGHT && bg.tank.px < 38) { bg.tank.px++; bg.tank.pdir = 0; }
        else if (btn == GB_OK && !bg.tank.bon[0]) {
            bg.tank.bon[0] = 1; bg.tank.bx[0] = bg.tank.px; bg.tank.by[0] = bg.tank.py;
            bg.tank.bdx[0] = (bg.tank.pdir == 0) ? 1 : (bg.tank.pdir == 1 ? -1 : 0);
            bg.tank.bdy[0] = (bg.tank.pdir == 3) ? 1 : (bg.tank.pdir == 2 ? -1 : 0);
        }
        if (!g_tick_init) { g_next_tick_ms = now_ms + 90u; g_tick_init = true; }
        if ((int32_t)(now_ms - g_next_tick_ms) >= 0) {
            g_next_tick_ms = now_ms + 90u;
            for (int b = 0; b < 4; b++) {
                if (!bg.tank.bon[b]) continue;
                bg.tank.bx[b] += bg.tank.bdx[b]; bg.tank.by[b] += bg.tank.bdy[b];
                if (bg.tank.bx[b] < 0 || bg.tank.bx[b] >= 40 || bg.tank.by[b] < 0 || bg.tank.by[b] >= 8) {
                    bg.tank.bon[b] = 0; continue;
                }
                for (int k = 0; k < 4 && bg.tank.bon[b]; k++) {
                    int rx = bg.tank.bx[b] - bg.tank.bnk_x[k], ry = bg.tank.by[b] - bg.tank.bnk_y[k];
                    if (rx >= 0 && rx < 2 && ry >= 0 && ry < 2) {
                        uint8_t bit = (uint8_t)(1u << (ry * 2 + rx));
                        if (bg.tank.bnk_hp[k] & bit) { bg.tank.bnk_hp[k] &= (uint8_t)~bit; bg.tank.bon[b] = 0; }
                    }
                }
                if (bg.tank.bon[b] == 1) {
                    for (int e = 0; e < 3; e++) {
                        if (bg.tank.eon[e] && bg.tank.bx[b] >= bg.tank.ex[e] - 1 && bg.tank.bx[b] <= bg.tank.ex[e] + 1 &&
                            bg.tank.by[b] >= bg.tank.ey[e] - 1 && bg.tank.by[b] <= bg.tank.ey[e] + 1) {
                            bg.tank.bon[b] = 0; g_score++; *eat_chirp = true;
                            bg.tank.ex[e] = (int8_t)(28 + (rng_next() % 10u));
                            bg.tank.ey[e] = (int8_t)(1 + (rng_next() % 6u));
                            break;
                        }
                    }
                } else if (bg.tank.bon[b] == 2) {
                    if (bg.tank.bx[b] >= bg.tank.px - 1 && bg.tank.bx[b] <= bg.tank.px + 1 &&
                        bg.tank.by[b] >= bg.tank.py - 1 && bg.tank.by[b] <= bg.tank.py + 1) {
                        g_game_over = true;
                    }
                }
            }
            for (int e = 0; e < 3; e++) {
                if (!bg.tank.eon[e]) continue;
                if ((rng_next() & 3u) == 0) bg.tank.edir[e] = (int8_t)(rng_next() & 3u);
                int nx = bg.tank.ex[e] + ((bg.tank.edir[e] == 0) ? 1 : (bg.tank.edir[e] == 1 ? -1 : 0));
                int ny = bg.tank.ey[e] + ((bg.tank.edir[e] == 3) ? 1 : (bg.tank.edir[e] == 2 ? -1 : 0));
                if (nx >= 1 && nx <= 38) bg.tank.ex[e] = (int8_t)nx;
                if (ny >= 1 && ny <= 6)  bg.tank.ey[e] = (int8_t)ny;
                if (!bg.tank.bon[e + 1] && (rng_next() % 10u) == 0) {
                    bg.tank.bon[e + 1] = 2; bg.tank.bx[e + 1] = bg.tank.ex[e]; bg.tank.by[e + 1] = bg.tank.ey[e];
                    bg.tank.bdx[e + 1] = (bg.tank.edir[e] == 0) ? 1 : (bg.tank.edir[e] == 1 ? -1 : 0);
                    bg.tank.bdy[e + 1] = (bg.tank.edir[e] == 3) ? 1 : (bg.tank.edir[e] == 2 ? -1 : 0);
                }
            }
        }
        bool blink7 = ((now_ms / 75u) & 1u) == 0;
        for (int k = 0; k < 4; k++) {
            for (int i = 0; i < 4; i++) if (bg.tank.bnk_hp[k] & (1u << i))
                fb_set(fb, bg.tank.bnk_x[k] + (i & 1), bg.tank.bnk_y[k] + (i >> 1));
        }
        draw_brick_tank(fb, bg.tank.px, bg.tank.py, bg.tank.pdir);
        for (int e = 0; e < 3; e++) if (bg.tank.eon[e]) draw_brick_tank(fb, bg.tank.ex[e], bg.tank.ey[e], bg.tank.edir[e]);
        if (blink7) for (int b = 0; b < 4; b++) if (bg.tank.bon[b]) fb_set(fb, bg.tank.bx[b], bg.tank.by[b]);
    } else if (g_game == GAME_GAP_FILL) {
        if (bg.gap.clear_col) {
            if ((int32_t)(now_ms - bg.gap.clear_until_ms) >= 0) {
                for (int x = bg.gap.clear_col; x < 39; x++) bg.gap.wall[x] = bg.gap.wall[x + 1];
                bg.gap.wall[39] = 0; bg.gap.clear_col = 0;
                g_score += 5; *eat_chirp = true;
            }
        } else {
            if (btn == GB_UP && bg.gap.ty > -1) bg.gap.ty--;
            else if (btn == GB_DOWN && bg.gap.ty < 6) bg.gap.ty++;
            else if (btn == GB_OK && !bg.gap.shot_on) {
                bg.gap.shot_on = true; bg.gap.shot_x = 2; bg.gap.shot_y = (int8_t)(bg.gap.ty + 1);
            }
            if (!g_tick_init) { g_next_tick_ms = now_ms + 24u; g_tick_init = true; }
            if ((int32_t)(now_ms - g_next_tick_ms) >= 0) {
                g_next_tick_ms = now_ms + 24u;
                if (bg.gap.shot_on) {
                    int nx = bg.gap.shot_x + 1;
                    if (nx >= 40 || (bg.gap.wall[nx] & (1u << bg.gap.shot_y))) {
                        bg.gap.wall[bg.gap.shot_x] |= (uint8_t)(1u << bg.gap.shot_y);
                        bg.gap.shot_on = false;
                        if (bg.gap.wall[bg.gap.shot_x] == 0xFFu) {
                            bg.gap.clear_col = (uint8_t)bg.gap.shot_x;
                            bg.gap.clear_until_ms = now_ms + 260u;
                        }
                    } else {
                        bg.gap.shot_x = (int8_t)nx;
                    }
                }
                if (++bg.gap.adv_cnt >= 65u) {
                    bg.gap.adv_cnt = 0;
                    for (int x = 1; x < 39; x++) bg.gap.wall[x] = bg.gap.wall[x + 1];
                    uint8_t m = (uint8_t)(rng_next() & 0xFFu);
                    bg.gap.wall[39] = (m == 0xFFu) ? 0xFEu : m;
                    if (bg.gap.wall[2] != 0) g_game_over = true;
                }
            }
        }
        bool blink7 = ((now_ms / 75u) & 1u) == 0;
        fb_set(fb, 0, bg.gap.ty); fb_set(fb, 0, bg.gap.ty + 1); fb_set(fb, 1, bg.gap.ty + 1); fb_set(fb, 0, bg.gap.ty + 2);
        if (bg.gap.shot_on) fb_set(fb, bg.gap.shot_x, bg.gap.shot_y);
        for (int x = 0; x < 40; x++) {
            if (bg.gap.clear_col == x && !blink7) continue;
            for (int y = 0; y < 8; y++) if (bg.gap.wall[x] & (1u << y)) fb_set(fb, x, y);
        }
    } else if (g_game == GAME_FROGGER) {
        if (btn == GB_UP && bg.frog.fy > 0)          bg.frog.fy--;
        else if (btn == GB_DOWN && bg.frog.fy < 7)   bg.frog.fy++;
        else if (btn == GB_LEFT && bg.frog.fx > 0)   bg.frog.fx--;
        else if (btn == GB_RIGHT && bg.frog.fx < 39) bg.frog.fx++;
        if (bg.frog.fx == 39) {
            g_score += 5; *eat_chirp = true;
            bg.frog.fx = 0;
            bg.frog.fy = (int8_t)(2 + (rng_next() % 4u));
        }
        if (!g_tick_init) { g_next_tick_ms = now_ms + 160u; g_tick_init = true; }
        if ((int32_t)(now_ms - g_next_tick_ms) >= 0) {
            g_next_tick_ms = now_ms + 160u;
            bg.frog.tick_cnt++;
            for (int l = 0; l < 9; l++) {
                if ((l % 2 == 0) || (bg.frog.tick_cnt & 1u)) {
                    bg.frog.lane_pos[l] = (uint8_t)((bg.frog.lane_pos[l] + bg.frog.lane_dir[l] + 8) % 8);
                }
            }
            if (bg.frog.fx >= 4 && bg.frog.fx <= 36 && ((bg.frog.fx - 4) % 4) == 0) {
                int l = (bg.frog.fx - 4) / 4;
                for (int c = 0; c < bg.frog.lane_len[l]; c++) {
                    if (((bg.frog.lane_pos[l] + c) % 8) == bg.frog.fy) g_game_over = true;
                }
            }
        }
        for (int l = 0; l < 9; l++) {
            int lx = 4 + l * 4;
            for (int c = 0; c < bg.frog.lane_len[l]; c++) {
                fb_set(fb, lx, (bg.frog.lane_pos[l] + c) % 8);
            }
        }
        if (((now_ms / 75u) & 1u) == 0) fb_set(fb, bg.frog.fx, bg.frog.fy);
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
        if (g_ai_restart_ms == 0) g_ai_restart_ms = now_ms;
        uint32_t el = now_ms - g_ai_restart_ms;
        if (el < 720u) {
            // Signature 90s Brick Game curtain wipe: sweep ON then sweep OFF
            uint8_t cfb[MAX7219_NUM_MODULES][8] = {0};
            if (el < 360u) {
                int lim = (int)((el * 40u) / 360u);
                for (int x = 0; x <= lim && x < 40; x++) for (int y = 0; y < 8; y++) fb_set(cfb, x, y);
            } else {
                int start = (int)(((el - 360u) * 40u) / 360u);
                for (int x = start; x < 40; x++) for (int y = 0; y < 8; y++) fb_set(cfb, x, y);
            }
            max7219_flush(cfb);
        } else {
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
            g_ai_p_ms = now_ms + 68u;
            int by = (int)((pong_by_q8 + 128) >> 8);
            int target = (pong_vx_q8 < 0) ? (by - 1 + pong_p1_aim) : 3;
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
        // React to the closest oncoming obstacle (stay ducked until bird clears x=2)
        int best_ox = 99;
        uint8_t best_type = 0;
        for (int i = 0; i < 3; i++) {
            if (!dino_otype[i]) continue;
            int ox = (int)(dino_ox_q8[i] >> 8);
            int min_x = (dino_otype[i] == 3) ? 2 : 5;
            if (ox >= min_x && ox <= 13 && ox < best_ox) {
                best_ox = ox;
                best_type = dino_otype[i];
            }
        }
        if (best_type == 3) {
            down_held = true;
            btn = GB_DOWN;
        } else if (best_type != 0 && dino_y_q8 >= 6 * 256) {
            btn = GB_UP;
        }
    } else if (g_game == GAME_CAR_RACE) {
        for (int i = 0; i < 3; i++) {
            if (bg.race.obs_on[i] && bg.race.obs_lane[i] == bg.race.lane &&
                bg.race.obs_x[i] >= 2 && bg.race.obs_x[i] <= 12) {
                btn = bg.race.lane ? GB_UP : GB_DOWN;
                break;
            }
        }
    } else if (g_game == GAME_TETRIS && bg.tet.clear_cnt == 0) {
        if (!bg.tet.ai_planned) tet_ai_plan();
        if (!g_tick_init) g_ai_p_ms = now_ms;
        if ((int32_t)(now_ms - g_ai_p_ms) >= 0) {
            g_ai_p_ms = now_ms + 70u;
            if (bg.tet.rot != bg.tet.tgt_rot) btn = GB_OK;
            else if (bg.tet.py < bg.tet.tgt_y) btn = GB_DOWN;
            else if (bg.tet.py > bg.tet.tgt_y) btn = GB_UP;
            else down_held = true;
        }
    } else if (g_game == GAME_TANK) {
        if (!g_tick_init) g_ai_p_ms = now_ms;
        if ((int32_t)(now_ms - g_ai_p_ms) >= 0) {
            g_ai_p_ms = now_ms + 90u;

            // Evaluate bullet threat for candidate 3x3 tank position (nx, ny)
            int cur_danger = 0;
            for (int b = 1; b < 4; b++) {
                if (!bg.tank.bon[b]) continue;
                int bx = bg.tank.bx[b], by = bg.tank.by[b];
                for (int t = 1; t <= 8; t++) {
                    bx += bg.tank.bdx[b];
                    by += bg.tank.bdy[b];
                    if (bx < 0 || bx >= 40 || by < 0 || by >= 8) break;
                    if (bx >= bg.tank.px - 1 && bx <= bg.tank.px + 1 &&
                        by >= bg.tank.py - 1 && by <= bg.tank.py + 1) {
                        cur_danger += (t <= 2) ? 1000 : ((t <= 5) ? 300 : 80);
                        break;
                    }
                }
            }

            // Pick closest active enemy
            int best_e = 0, best_d = 999;
            for (int e = 0; e < 3; e++) {
                if (!bg.tank.eon[e]) continue;
                int dx = bg.tank.ex[e] - bg.tank.px; if (dx < 0) dx = -dx;
                int dy = bg.tank.ey[e] - bg.tank.py; if (dy < 0) dy = -dy;
                if (dx + dy < best_d) { best_d = dx + dy; best_e = e; }
            }
            int ex = bg.tank.ex[best_e], ey = bg.tank.ey[best_e];

            // Fire if safe and aligned (horizontally or vertically) with enemy
            bool h_aligned = (bg.tank.py >= ey - 1 && bg.tank.py <= ey + 1);
            bool v_aligned = (bg.tank.px >= ex - 1 && bg.tank.px <= ex + 1);
            int want_dir = -1;
            if (h_aligned)      want_dir = (ex >= bg.tank.px) ? 0 : 1;
            else if (v_aligned) want_dir = (ey >= bg.tank.py) ? 3 : 2;

            if (cur_danger == 0 && want_dir >= 0 && bg.tank.pdir == want_dir && !bg.tank.bon[0]) {
                btn = GB_OK;
            } else {
                // Score 4 movement directions (RIGHT, LEFT, UP, DOWN) for safety + tactical positioning
                static const int8_t MDX[4] = {1, -1, 0, 0};
                static const int8_t MDY[4] = {0, 0, -1, 1};
                static const game_btn_t MBTN[4] = {GB_RIGHT, GB_LEFT, GB_UP, GB_DOWN};
                int best_score = 999999;
                game_btn_t best_btn = GB_NONE;

                // If staying put is safe and we just need to turn toward aligned enemy, allow turning
                if (cur_danger == 0 && want_dir >= 0 && bg.tank.pdir != want_dir) {
                    best_btn = MBTN[want_dir];
                } else {
                    for (int m = 0; m < 4; m++) {
                        int nx = bg.tank.px + MDX[m];
                        int ny = bg.tank.py + MDY[m];
                        if (nx < 1 || nx > 38 || ny < 1 || ny > 6) continue;
                        int sc = 0;
                        for (int b = 1; b < 4; b++) {
                            if (!bg.tank.bon[b]) continue;
                            int bx = bg.tank.bx[b], by = bg.tank.by[b];
                            for (int t = 1; t <= 8; t++) {
                                bx += bg.tank.bdx[b];
                                by += bg.tank.bdy[b];
                                if (bx < 0 || bx >= 40 || by < 0 || by >= 8) break;
                                if (bx >= nx - 1 && bx <= nx + 1 && by >= ny - 1 && by <= ny + 1) {
                                    sc += (t <= 2) ? 1000 : ((t <= 5) ? 300 : 80);
                                    break;
                                }
                            }
                        }
                        // Tactical positioning: align vertically with enemy and keep 6..14px range
                        int ady = ey - ny; if (ady < 0) ady = -ady;
                        int adx = ex - nx; if (adx < 0) adx = -adx;
                        sc += ady * 12;
                        if (adx < 6)       sc += (6 - adx) * 15;
                        else if (adx > 16) sc += (adx - 16) * 4;
                        if (sc < best_score) {
                            best_score = sc;
                            best_btn = MBTN[m];
                        }
                    }
                    if (cur_danger == 0 && best_score > 15 && !bg.tank.bon[0] && want_dir >= 0) {
                        best_btn = MBTN[want_dir];
                    }
                }
                btn = best_btn;
            }
        }
    } else if (g_game == GAME_GAP_FILL && bg.gap.clear_col == 0) {
        if (!g_tick_init) g_ai_p_ms = now_ms;
        if ((int32_t)(now_ms - g_ai_p_ms) >= 0) {
            g_ai_p_ms = now_ms + 24u;
            int tgt_y = bg.gap.ty + 1;
            for (int x = 3; x < 40; x++) {
                if (bg.gap.wall[x] != 0) {
                    for (int y = 0; y < 8; y++) {
                        if (!(bg.gap.wall[x] & (1u << y))) { tgt_y = y; break; }
                    }
                    break;
                }
            }
            int cy = bg.gap.ty + 1;
            if (cy < tgt_y) btn = GB_DOWN;
            else if (cy > tgt_y) btn = GB_UP;
            else if (!bg.gap.shot_on) btn = GB_OK;
        }
    } else if (g_game == GAME_FROGGER) {
        if (!g_tick_init) g_ai_p_ms = now_ms;
        if ((int32_t)(now_ms - g_ai_p_ms) >= 0) {
            g_ai_p_ms = now_ms + 120u;
            int nx = bg.frog.fx + 1;
            bool safe_right = true;
            if (nx >= 4 && nx <= 36 && ((nx - 4) % 4) == 0) {
                int l = (nx - 4) / 4;
                int cur_p = bg.frog.lane_pos[l];
                int nxt_p = (cur_p + bg.frog.lane_dir[l] + 8) % 8;
                for (int c = 0; c < bg.frog.lane_len[l]; c++) {
                    if (((cur_p + c) % 8) == bg.frog.fy || ((nxt_p + c) % 8) == bg.frog.fy) {
                        safe_right = false;
                        break;
                    }
                }
            }
            if (safe_right) {
                btn = GB_RIGHT;
            } else if (bg.frog.fy > 0 && (bg.frog.fy >= 4 || bg.frog.fx == 0)) {
                btn = GB_UP;
            } else if (bg.frog.fy < 7) {
                btn = GB_DOWN;
            }
        }
    }

    uint16_t dummy_sc = 0;
    bool dummy_eat = false;
    (void)mini_games_step(btn, down_held, now_ms, &dummy_sc, &dummy_eat);
}
