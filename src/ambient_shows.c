// ============================================================================
// ambient_shows.c — 42 full-screen 120 Hz 5-zone ambient & AI demo shows
// ============================================================================
// Includes classic ambient effects, Hindu iconography, Q16 physics simulations
// (LAVA, WATER, SAND, CRADLE, ORBIT, STRING), HEART/ECG, and AI auto-play demos
// for all 6 arcade games. Uses switch(id) jump tables and zero heap allocation.
// ============================================================================

#include "ambient_shows.h"
#include "moon_phase.h"
#include "anim_engine.h"
#include "config.h"
#include "max7219.h"
#include "mini_games.h"
#include <string.h>

#define W 40
#define H 8

static uint32_t s_rng = 0xCAFEBABEu;
// Advance xorshift32 PRNG and return a pseudo-random 32-bit value.
static uint32_t next_rng(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

// Safely set pixel (x, y) inside the 40x8 ambient show framebuffer.
static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < W && y >= 0 && y < H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static uint32_t s_next_ms = 0;
static bool     s_started = false;
static uint16_t s_tick = 0;
static audio_cue_t s_pending_sfx = AUDIO_CUE_NONE;
static uint8_t  s_sfx_latch = 0;

audio_cue_t ambient_shows_take_cue(void) {
    audio_cue_t c = s_pending_sfx;
    s_pending_sfx = AUDIO_CUE_NONE;
    return c;
}
#define STAR_N 18
static uint8_t star_x[STAR_N], star_y[STAR_N], star_ph[STAR_N];

// New shows state (P12)
static uint8_t fire_h[H + 1][W];
static int16_t mtx_y[W];
static uint8_t mtx_spd[W], mtx_len[W];
static uint8_t ant_g[H][W];
static uint8_t ant_x, ant_y, ant_dir, ant_stall;
static uint16_t ant_moves, ant_last_pop;
#define MZ_W 19
#define MZ_H 3
static uint8_t mz_walls[H][W];
static uint8_t mz_vis[MZ_W * MZ_H];
static uint8_t mz_stk[MZ_W * MZ_H];
static uint8_t mz_prev[MZ_W * MZ_H];
static uint8_t mz_path[MZ_W * MZ_H];
static int8_t  mz_sp, mz_plen, mz_pidx;
static uint8_t mz_phase;
static uint32_t mz_hold_ms;
static uint8_t srt_v[W];
static uint8_t srt_alg, srt_i, srt_j, srt_lo, srt_hi, srt_dir, srt_phase;
static uint32_t srt_hold_ms;

static void mz_reset(void) {
    memset(mz_walls, 1, sizeof(mz_walls));
    memset(mz_vis, 0, sizeof(mz_vis));
    mz_stk[0] = 0; mz_sp = 0; mz_vis[0] = 1;
    mz_walls[1][1] = 0;
    mz_phase = 0; mz_plen = 0; mz_pidx = 0;
}

static void srt_reset(void) {
    for (int i = 0; i < W; i++) srt_v[i] = (uint8_t)((i % H) + 1);
    for (int i = W - 1; i > 0; i--) {
        int j = (int)(next_rng() % (uint32_t)(i + 1));
        uint8_t t = srt_v[i]; srt_v[i] = srt_v[j]; srt_v[j] = t;
    }
    srt_i = 0; srt_j = 0; srt_lo = 0; srt_hi = W - 1; srt_dir = 1; srt_phase = 0;
}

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

// Bounce (Single-LED DVD corner-hit)
static int8_t  bnc_x = 0, bnc_y = 0, bnc_dx = 1, bnc_dy = 1;
static uint8_t bnc_shade_idx = 0;
static uint32_t bnc_corner_until_ms = 0;
static const uint8_t BNC_SHADES[6] = {0x01, 0x04, 0x08, 0x02, 0x06, 0x0C};

// Breakout demo state
static int32_t sb_bx_q8 = 8 * 256, sb_by_q8 = 4 * 256, sb_dx_q8 = 100, sb_dy_q8 = 65;
static int8_t  sb_py = 3;
static uint8_t sb_bricks[15];
static uint8_t sb_stage = 0;
static uint8_t sb_charge_cnt = 0;
static bool    sb_blaster = false;
static int8_t  sb_bolt_x = -1, sb_bolt_y = 0;
static uint8_t sb_flash[MAX7219_NUM_MODULES] = {3, 3, 3, 3, 3};
static uint32_t sb_flash_ms = 0;

static void sb_load_stage(uint8_t stg) {
    uint8_t s = stg & 3u;
    for (int i = 0; i < 15; i++) {
        if (s == 0)      sb_bricks[i] = (i & 1) ? 0xAAu : 0x55u;         // Checkerboard
        else if (s == 1) sb_bricks[i] = (i % 2 == 0) ? 0xFFu : 0x00u;    // Vertical walls
        else if (s == 2) sb_bricks[i] = (i < 8) ? (uint8_t)(0xFFu >> i) : 0x3Cu; // Chevron
        else             sb_bricks[i] = 0xFFu;                           // Full solid wall
    }
}

// Equalizer state
static uint8_t eq_peak[13];

// Fireworks state (2 rockets)
static int32_t fw_x[2], fw_y_q8[2], fw_vy_q8[2];
static uint8_t fw_state[2]; // 0=idle, 1=rise, 2=burst
static uint32_t fw_burst_ms[2];

// Warp state (18 stars)
static int32_t wrp_x_q8[18], wrp_y_q8[18];
static int16_t wrp_vx_q8[18], wrp_vy_q8[18];

// Ripples (3 rings)
static int8_t  rip_x[3], rip_y[3], rip_r[3];
static bool    rip_act[3];

// Fireflies (12 boids)
static int32_t ff_x_q8[12], ff_y_q8[12];
static int16_t ff_vx_q8[12], ff_vy_q8[12];

// Lava (4 metaballs)
static int32_t lv_x[4], lv_y[4];
static int16_t lv_vx[4], lv_vy[4];

// Water (40 coupled columns)
static int16_t wt_h[W], wt_v[W];

// Sand hourglass (40x8)
static uint8_t sand_grid[H][W];
static bool    sand_drain = false;

// Orbit (3 comets)
static int32_t ob_x[3], ob_y[3], ob_vx[3], ob_vy[3];

// Plucked string (40 nodes)
static int16_t st_y[W], st_v[W];

// Precomputed (v * 5) / 7 lookup for v in 0..7 (avoids Cortex-M0+ division)
static const uint8_t SCALE_7_TO_5[8] = {0, 0, 1, 2, 2, 3, 4, 5};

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

// Aquarium state: 4 swimming fish + 4 rising air bubbles
typedef struct {
    int16_t x_q8;
    int16_t vx_q8;
    uint8_t base_y;
    uint8_t phase;
    uint8_t big;
} aq_fish_t;

typedef struct {
    uint8_t base_x;
    int16_t y_q8;
    uint8_t spd_q8;
    uint8_t phase;
} aq_bubble_t;

static aq_fish_t   aq_fish[4];
static aq_bubble_t aq_bub[4];

// Winter-night shows state (compact static, zero heap)
// SHOW_TRAIN: Q8 x position + 5 smoke puffs
static int16_t  trn_x_q8;
static int16_t  trn_smk_x[5], trn_smk_y[5];
static uint8_t  trn_smk_life[5];

// SHOW_HEARTH: center fire + 6 rising Q8 embers
static uint8_t  hrt_h[16];
static int16_t  hrt_ex[6], hrt_ey[6];
static uint8_t  hrt_elife[6];

// SHOW_SNOW: 14 Q8 flakes + 40-col snowbank heightmap (0..3 px)
#define SNOW_N 14
static int16_t  snw_x[SNOW_N], snw_y[SNOW_N];
static uint8_t  snw_spd[SNOW_N];
static uint8_t  snw_bank[W];

// SHOW_LIGHTHOUSE: sweep phase
static uint8_t  lh_pos;
static int8_t   lh_dir;

// SHOW_METEORS: 6 stars + 1 diagonal Q8 shooting star
static uint8_t  met_sx[6], met_sy[6], met_sph[6];
static int16_t  met_x_q8, met_y_q8;
static uint8_t  met_act;
static uint16_t met_wait;

// SHOW_BOIDS: 10 single-pixel Q8 boids
#define BOID_N 10
static int16_t  bd_x[BOID_N], bd_y[BOID_N];
static int16_t  bd_vx[BOID_N], bd_vy[BOID_N];

// SHOW_SONAR: sweep column + 4 hidden blips with decay age
static uint8_t  snr_col;
static uint8_t  snr_bx[4], snr_by[4], snr_age[4];

// Winter-night batch 2 state (compact static, zero heap)
// SHOW_LANTERNS: 5 rising 2x3 lanterns (Q8)
static int16_t  lnt_x[5], lnt_y[5];
static uint8_t  lnt_spd[5], lnt_ph[5];

// SHOW_CANDLE: 5 candle flicker levels
static uint8_t  cnd_flk[5];

// SHOW_CITY: rooftop heights + apartment windows + crossing plane
static uint8_t  cty_h[W], cty_win[W];
static int16_t  cty_px_q8;

// SHOW_STORM: lightning strike state
static uint8_t  stm_mod, stm_flash, stm_bx;
static uint16_t stm_wait;

// SHOW_DANDELION: 6 Q8 seed parachutes
static int16_t  dnd_x[6], dnd_y[6];
static uint8_t  dnd_act[6], dnd_ph[6];
static uint16_t dnd_gust;

// SHOW_PULSAR: 8 quiet stars + drifting probe
static uint8_t  pls_sx[8], pls_sy[8];
static int16_t  pls_px_q8;
static uint8_t  pls_py;

// SHOW_EMBERS: 10 rising coal embers (Q8)
static int16_t  emb_x[10], emb_y[10];
static uint8_t  emb_life[10], emb_ph[10];

// SHOW_POND: top-down 2D wave-equation double buffer (zero heap)
static int16_t  pond_h[2][H][W];
static uint8_t  pond_idx;
static uint16_t pond_drop_wait;

// SHOW_FOUNTAIN: 24 parabolic water droplets (zero heap)
#define FNT_N 24
static int16_t  fnt_x[FNT_N], fnt_y[FNT_N], fnt_vx[FNT_N], fnt_vy[FNT_N];
static uint8_t  fnt_splash[FNT_N];

// SHOW_HIGHWAY: Q8 parallax scroll offsets
static uint16_t hw_road_q8, hw_lamp_q8, hw_bg_q8;

static void draw_8x8_at(uint8_t fb[MAX7219_NUM_MODULES][8], int x_off, const uint8_t rows[8]) {
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (rows[r] & (0x80u >> c)) fb_set(fb, x_off + c, r);
        }
    }
}

// Seed Conway's Game of Life grid with pseudo-random live cells.
static void seed_life(void) {
    life_gen = 0;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            life_grid[y][x] = (next_rng() & 3u) == 0 ? 1u : 0u;
        }
    }
}

// Initialize internal state for ambient show id with deterministic seed.
void ambient_shows_start(show_id_t id, uint32_t seed) {
    s_rng = seed ? seed : 0xCAFEBABEu;
    s_next_ms = 0;
    s_started = false;
    s_tick = 0;

    switch (id) {
    case SHOW_RAIN: {
        for (int x = 0; x < W; x++) {
            rain_y_q8[x]   = (int32_t)(-(int)(next_rng() % 12) * 256);
            rain_spd_q8[x] = (uint8_t)(11 + (next_rng() % 12));
        }
    } break;
    case SHOW_LIFE: {
        seed_life();
    } break;
    case SHOW_SAKURA: {
        for (int i = 0; i < SAKURA_PETALS; i++) {
            sak_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            sak_y_q8[i] = (int32_t)((next_rng() % H) * 256);
        }
    } break;
    case SHOW_NEKO: {
        neko_x_q8 = -8 * 256;
    } break;
    case SHOW_AI_SNAKE: {
        mini_games_start(GAME_SNAKE, seed);
    } break;
    case SHOW_AI_JUMP: {
        mini_games_start(GAME_JUMP, seed);
    } break;
    case SHOW_AI_PONG: {
        mini_games_start(GAME_PONG, seed);
    } break;
    case SHOW_AI_SPACE: {
        mini_games_start(GAME_SPACE, seed);
    } break;
    case SHOW_AI_DINO: {
        mini_games_start(GAME_DINO, seed);
    } break;
    case SHOW_AI_RACE: {
        mini_games_start(GAME_CAR_RACE, seed);
    } break;
    case SHOW_AI_TETRIS: {
        mini_games_start(GAME_TETRIS, seed);
    } break;
    case SHOW_AI_TANK: {
        mini_games_start(GAME_TANK, seed);
    } break;
    case SHOW_AI_GAP: {
        mini_games_start(GAME_GAP_FILL, seed);
    } break;
    case SHOW_AI_FROGGER: {
        mini_games_start(GAME_FROGGER, seed);
    } break;
    case SHOW_BOUNCE: {
        bnc_x = 0; bnc_y = 0; bnc_dx = 1; bnc_dy = 1; bnc_shade_idx = 0; bnc_corner_until_ms = 0;
        max7219_set_intensity(BNC_SHADES[0]);
    } break;
    case SHOW_BREAKOUT: {
        sb_bx_q8 = 6 * 256; sb_by_q8 = 4 * 256;
        sb_dx_q8 = 54; sb_dy_q8 = 36;
        sb_py = 3; sb_stage = 0; sb_charge_cnt = 0;
        sb_blaster = false; sb_bolt_x = -1;
        sb_load_stage(0);
        memset(sb_flash, 3, sizeof(sb_flash));
        sb_flash_ms = 0;
    } break;
    case SHOW_EQUALIZER: {
        memset(eq_peak, 0, sizeof(eq_peak));
    } break;
    case SHOW_FIREWORKS: {
        fw_state[0] = 0; fw_state[1] = 0;
    } break;
    case SHOW_WARP: {
        for (int i = 0; i < 18; i++) {
            wrp_x_q8[i] = 20 * 256; wrp_y_q8[i] = 4 * 256;
            wrp_vx_q8[i] = (int16_t)((int)(next_rng() % 80) - 40);
            wrp_vy_q8[i] = (int16_t)((int)(next_rng() % 30) - 15);
            if (wrp_vx_q8[i] == 0 && wrp_vy_q8[i] == 0) wrp_vx_q8[i] = 20;
        }
    } break;
    case SHOW_RIPPLES: {
        memset(rip_act, 0, sizeof(rip_act));
    } break;
    case SHOW_FIREFLIES: {
        for (int i = 0; i < 12; i++) {
            ff_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            ff_y_q8[i] = (int32_t)((next_rng() % H) * 256);
            ff_vx_q8[i] = (int16_t)((int)(next_rng() % 30) - 15);
            ff_vy_q8[i] = (int16_t)((int)(next_rng() % 18) - 9);
        }
    } break;
    case SHOW_LAVA: {
        for (int i = 0; i < 4; i++) {
            lv_x[i] = (int32_t)((6 + i * 9) * 256);
            lv_y[i] = (int32_t)((2 + (i & 1) * 3) * 256);
            lv_vx[i] = (int16_t)((i & 1) ? 24 : -20);
            lv_vy[i] = (int16_t)((i & 1) ? -14 : 16);
        }
    } break;
    case SHOW_WATER: {
        memset(wt_h, 0, sizeof(wt_h));
        memset(wt_v, 0, sizeof(wt_v));
        wt_h[20] = 600;
    } break;
    case SHOW_SAND: {
        memset(sand_grid, 0, sizeof(sand_grid));
        sand_drain = false;
    } break;
    case SHOW_ORBIT: {
        ob_x[0] = 8 * 256;  ob_y[0] = 4 * 256; ob_vx[0] = 0;  ob_vy[0] = 16;
        ob_x[1] = 32 * 256; ob_y[1] = 4 * 256; ob_vx[1] = 0;  ob_vy[1] = -15;
        ob_x[2] = 20 * 256; ob_y[2] = 1 * 256; ob_vx[2] = 36; ob_vy[2] = 0;
    } break;
    case SHOW_STRING: {
        memset(st_y, 0, sizeof(st_y));
        memset(st_v, 0, sizeof(st_v));
        st_y[20] = 600;
    } break;
    case SHOW_STARS: {
        for (int i = 0; i < STAR_N; i++) {
            star_x[i] = (uint8_t)(next_rng() % W);
            star_y[i] = (uint8_t)(next_rng() % H);
            star_ph[i] = (uint8_t)(next_rng() & 63u);
        }
    } break;
    case SHOW_FIRE: {
        memset(fire_h, 0, sizeof(fire_h));
    } break;
    case SHOW_MATRIX: {
        for (int x = 0; x < W; x++) {
            mtx_y[x] = -(int16_t)(next_rng() % (8 * 256));
            mtx_spd[x] = (uint8_t)(40u + (next_rng() % 101u));
            mtx_len[x] = (uint8_t)(2u + (next_rng() % 4u));
        }
    } break;
    case SHOW_ANT: {
        memset(ant_g, 0, sizeof(ant_g));
        ant_x = W / 2; ant_y = H / 2; ant_dir = 0;
        ant_moves = 0; ant_last_pop = 0; ant_stall = 0;
    } break;
    case SHOW_MAZE: {
        mz_reset();
    } break;
    case SHOW_SORT: {
        srt_alg = 0; srt_reset();
    } break;
    case SHOW_AQUARIUM: {
        aq_fish[0] = (aq_fish_t){  4 * 256,  42, 2,  0, 1 };
        aq_fish[1] = (aq_fish_t){ 30 * 256, -34, 4, 11, 1 };
        aq_fish[2] = (aq_fish_t){ 14 * 256,  56, 1,  5, 0 };
        aq_fish[3] = (aq_fish_t){ 24 * 256, -50, 5, 21, 0 };
        aq_bub[0]  = (aq_bubble_t){ 14, 7 * 256, 26,  0 };
        aq_bub[1]  = (aq_bubble_t){ 15, 3 * 256, 32,  8 };
        aq_bub[2]  = (aq_bubble_t){ 27, 5 * 256, 22, 16 };
        aq_bub[3]  = (aq_bubble_t){  4, 2 * 256, 28, 24 };
    } break;
    case SHOW_TRAIN: {
        trn_x_q8 = -(28 * 256);
        memset(trn_smk_life, 0, sizeof(trn_smk_life));
    } break;
    case SHOW_HEARTH: {
        memset(hrt_h, 0, sizeof(hrt_h));
        memset(hrt_elife, 0, sizeof(hrt_elife));
    } break;
    case SHOW_SNOW: {
        memset(snw_bank, 0, sizeof(snw_bank));
        for (int i = 0; i < SNOW_N; i++) {
            snw_x[i]   = (int16_t)((next_rng() % W) * 256);
            snw_y[i]   = (int16_t)(-((int)(next_rng() % 8) * 256));
            snw_spd[i] = (uint8_t)(10u + (next_rng() % 14u));
        }
    } break;
    case SHOW_LIGHTHOUSE: {
        lh_pos = 0;
        lh_dir = 1;
    } break;
    case SHOW_METEORS: {
        for (int i = 0; i < 6; i++) {
            met_sx[i]  = (uint8_t)(next_rng() % W);
            met_sy[i]  = (uint8_t)(next_rng() % 6u);
            met_sph[i] = (uint8_t)(next_rng() & 31u);
        }
        met_act = 0;
        met_wait = (uint16_t)(90u + (next_rng() % 90u));
    } break;
    case SHOW_BOIDS: {
        for (int i = 0; i < BOID_N; i++) {
            bd_x[i]  = (int16_t)((next_rng() % W) * 256);
            bd_y[i]  = (int16_t)((next_rng() % H) * 256);
            bd_vx[i] = (int16_t)((int)(next_rng() % 65u) - 32);
            bd_vy[i] = (int16_t)((int)(next_rng() % 33u) - 16);
        }
    } break;
    case SHOW_SONAR: {
        snr_col = 0;
        for (int i = 0; i < 4; i++) {
            snr_bx[i]  = (uint8_t)(4u + (next_rng() % (W - 6u)));
            snr_by[i]  = (uint8_t)(1u + (next_rng() % (H - 2u)));
            snr_age[i] = 0;
        }
    } break;
    case SHOW_LANTERNS: {
        for (int i = 0; i < 5; i++) {
            lnt_x[i]   = (int16_t)((i * 8 + 2 + (int)(next_rng() % 4u)) * 256);
            lnt_y[i]   = (int16_t)((int)(next_rng() % (H + 4u)) * 256);
            lnt_spd[i] = (uint8_t)(10u + (next_rng() % 10u));
            lnt_ph[i]  = (uint8_t)(next_rng() & 31u);
        }
    } break;
    case SHOW_CANDLE: {
        for (int i = 0; i < 5; i++) cnd_flk[i] = (uint8_t)(2u + (next_rng() & 3u));
    } break;
    case SHOW_CITY: {
        static const uint8_t BASE_H[W] = {
            2,2,3,3,3,2,4,4,4,2, 3,3,5,5,5,3,2,2,6,6,
            6,3,3,4,4,2,2,3,3,5, 5,5,2,2,3,3,3,4,4,2
        };
        for (int x = 0; x < W; x++) {
            cty_h[x]   = BASE_H[x];
            cty_win[x] = (uint8_t)(next_rng() & 0x3Fu);
        }
        cty_px_q8 = 0;
    } break;
    case SHOW_STORM: {
        stm_mod   = 2u;
        stm_flash = 0u;
        stm_bx    = 19u;
        stm_wait  = (uint16_t)(180u + (next_rng() % 180u));
    } break;
    case SHOW_DANDELION: {
        memset(dnd_act, 0, sizeof(dnd_act));
        for (int i = 0; i < 6; i++) dnd_ph[i] = (uint8_t)(next_rng() & 31u);
        dnd_gust = 30u;
    } break;
    case SHOW_PULSAR: {
        for (int i = 0; i < 8; i++) {
            pls_sx[i] = (uint8_t)(next_rng() % W);
            pls_sy[i] = (uint8_t)(next_rng() % H);
        }
        pls_px_q8 = 4 * 256;
        pls_py    = 3u;
    } break;
    case SHOW_EMBERS: {
        memset(emb_life, 0, sizeof(emb_life));
        for (int i = 0; i < 10; i++) emb_ph[i] = (uint8_t)(next_rng() & 31u);
    } break;
    case SHOW_POND: {
        memset(pond_h, 0, sizeof(pond_h));
        pond_idx = 0u;
        pond_drop_wait = 10u;
    } break;
    case SHOW_FOUNTAIN: {
        for (int i = 0; i < FNT_N; i++) {
            fnt_x[i]      = (int16_t)((19 + (i & 1)) * 256);
            fnt_y[i]      = 7 * 256;
            fnt_vx[i]     = 0;
            fnt_vy[i]     = 0;
            fnt_splash[i] = (uint8_t)(i + 1u); // stagger initial spawns
        }
    } break;
    case SHOW_HIGHWAY: {
        hw_road_q8 = 0u;
        hw_lamp_q8 = 0u;
        hw_bg_q8   = 0u;
    } break;
    default:
        break;
    }
}

static void fb_set_cb(int x, int y, void *ctx) {
    uint8_t (*buf)[8] = (uint8_t (*)[8])ctx;
    fb_set(buf, x, y);
}

// Advance and render one frame of ambient show id at timestamp now_ms.
void ambient_shows_step(show_id_t id, uint32_t now_ms) {
    if ((id >= SHOW_AI_SNAKE && id <= SHOW_AI_DINO) ||
        (id >= SHOW_AI_RACE && id <= SHOW_AI_FROGGER)) {
        mini_games_ai_step(now_ms);
        return;
    }
    if (!s_started) {
        s_started = true;
        s_next_ms = now_ms;
        sb_flash_ms = now_ms;
    }
    if ((int32_t)(now_ms - s_next_ms) < 0) return;

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    s_tick++;

    switch (id) {
    case SHOW_RAIN: {
        s_next_ms = now_ms + 8u; // 120 FPS Q8 fluid rain
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + SCALE_7_TO_5[SINE_32[((s_tick >> 3) + m * 5u) & 31u]]);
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
    } break;
    case SHOW_WAVE: {
        s_next_ms = now_ms + 8u; // 120 FPS silky dual-sine ribbon
        uint8_t ph = (uint8_t)(s_tick >> 2);
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + SCALE_7_TO_5[SINE_32[(ph + m * 6u) & 31u]]);
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            uint8_t y1 = SINE_32[(x + ph) & 31u];
            uint8_t y2 = SINE_32[(x * 2 + ph + 8) & 31u];
            fb_set(fb, x, y1);
            fb_set(fb, x, y2);
        }
    } break;
    case SHOW_LIFE: {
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
    } break;
    case SHOW_SAKURA: {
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
    } break;
    case SHOW_KAMEH: {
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
    } break;
    case SHOW_NEKO: {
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
    } break;
    case SHOW_SWASTK: {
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
    } break;
    case SHOW_OM: {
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
    } break;
    case SHOW_JAGNT: {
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
    } break;
    case SHOW_TRISHL: {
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
    } break;
    case SHOW_DIYA: {
        s_next_ms = now_ms + 40u;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + (SINE_32[((s_tick >> 2) + (uint16_t)m * 6u) & 31u] >> 1));
            draw_8x8_at(fb, m * 8, SPRITE_DIYA[((s_tick / 3u) + m) & 3u]);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_BREATHE: {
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
    } break;
    case SHOW_BREAKOUT: {
        s_next_ms = now_ms + 8u;
        // Smooth decaying 5-zone impact flash
        if ((int32_t)(now_ms - sb_flash_ms) >= 0) {
            sb_flash_ms = now_ms + 16u;
            for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
                if (sb_flash[m] > 3u) sb_flash[m]--;
            }
            max7219_set_module_intensities(sb_flash);
        }

        int prev_bx = (int)(sb_bx_q8 >> 8);
        sb_bx_q8 += sb_dx_q8;
        sb_by_q8 += sb_dy_q8;
        int bx = (int)(sb_bx_q8 >> 8);
        int by = (int)(sb_by_q8 >> 8);

        // Top, bottom, and right wall bounces
        if (sb_by_q8 <= 0) {
            sb_by_q8 = 0;
            sb_dy_q8 = (sb_dy_q8 < 0) ? -sb_dy_q8 : sb_dy_q8;
            if (sb_dy_q8 < 18) sb_dy_q8 = 18;
        } else if (sb_by_q8 >= 7 * 256) {
            sb_by_q8 = 7 * 256;
            sb_dy_q8 = (sb_dy_q8 > 0) ? -sb_dy_q8 : sb_dy_q8;
            if (sb_dy_q8 > -18) sb_dy_q8 = -18;
        }
        if (sb_bx_q8 >= 39 * 256) {
            sb_bx_q8 = 39 * 256;
            sb_dx_q8 = (sb_dx_q8 > 0) ? -sb_dx_q8 : sb_dx_q8;
        }
        bx = (int)(sb_bx_q8 >> 8);
        by = (int)(sb_by_q8 >> 8);

        // Predictive AI paddle tracking with oscillating aim offset (hits all 3 zones)
        if ((s_tick % 4u) == 0) {
            int aim = by - 1;
            if (sb_dx_q8 < 0) {
                int off = (int)((s_tick >> 6) % 3u) - 1; // -1, 0, +1
                aim = by - 1 + off;
            }
            if (aim < 0) aim = 0;
            if (aim > 5) aim = 5;
            if (sb_py < aim) sb_py++;
            else if (sb_py > aim) sb_py--;
        }

        // Paddle bounce with realistic variable deflection angles
        if (bx <= 1) {
            sb_bx_q8 = 2 * 256;
            sb_dx_q8 = 46 + (int32_t)(next_rng() % 16u);
            if (by <= sb_py) {
                sb_dy_q8 = -(56 + (int32_t)(next_rng() % 26u));
            } else if (by >= sb_py + 2) {
                sb_dy_q8 = (56 + (int32_t)(next_rng() % 26u));
            } else {
                int32_t mag = 22 + (int32_t)(next_rng() % 26u);
                sb_dy_q8 = (next_rng() & 1u) ? mag : -mag;
            }
            sb_flash[0] = 12u;
            s_pending_sfx = AUDIO_CUE_SFX_PLIP;
        }

        // Brick collision (handles horizontal & vertical faces + jitter to prevent loops)
        if (bx >= 24 && bx <= 38 && by >= 0 && by < 8 && (sb_bricks[bx - 24] & (1u << by))) {
            sb_bricks[bx - 24] &= (uint8_t)~(1u << by);
            s_pending_sfx = AUDIO_CUE_SFX_PLIP;
            if (prev_bx != bx) sb_dx_q8 = -sb_dx_q8;
            else               sb_dy_q8 = -sb_dy_q8;
            sb_dy_q8 += (int32_t)((int)(next_rng() % 11u) - 5);
            if (sb_dy_q8 > 85) sb_dy_q8 = 85;
            if (sb_dy_q8 < -85) sb_dy_q8 = -85;
            if (sb_dy_q8 >= 0 && sb_dy_q8 < 18) sb_dy_q8 = 18;
            if (sb_dy_q8 < 0 && sb_dy_q8 > -18) sb_dy_q8 = -18;
            sb_flash[bx / 8] = 0x0Fu;
            if (++sb_charge_cnt >= 5u) {
                sb_charge_cnt = 0;
                sb_blaster = true;
            }
        }

        // Auto-fire charged blaster at a row containing bricks
        if (sb_blaster && sb_bolt_x < 0) {
            int row = sb_py + 1;
            bool row_has_brick = false;
            for (int i = 0; i < 15; i++) {
                if (sb_bricks[i] & (1u << row)) { row_has_brick = true; break; }
            }
            if (row_has_brick) {
                sb_blaster = false;
                sb_bolt_x = 2;
                sb_bolt_y = (int8_t)row;
                sb_flash[0] = 11u;
            }
        }
        if (sb_bolt_x >= 0) {
            if ((s_tick & 1u) == 0) sb_bolt_x += 1; // Smooth readable bolt, every col 24..38
            if (sb_bolt_x >= 24 && sb_bolt_x <= 38) {
                int bi = sb_bolt_x - 24;
                if (sb_bricks[bi] & (1u << sb_bolt_y)) {
                    sb_bricks[bi] &= (uint8_t)~(1u << sb_bolt_y);
                    sb_flash[sb_bolt_x / 8] = 0x0Fu;
                    sb_bolt_x = -1;
                }
            }
            if (sb_bolt_x > 39) sb_bolt_x = -1;
        }

        // Stage clear -> celebrate flash & load next layout
        bool any = false;
        for (int i = 0; i < 15; i++) if (sb_bricks[i]) { any = true; break; }
        if (!any) {
            sb_stage++;
            sb_load_stage(sb_stage);
            sb_bx_q8 = 6 * 256;
            sb_by_q8 = (int32_t)((1 + (next_rng() % 6u)) * 256);
            sb_dx_q8 = 54;
            sb_dy_q8 = (next_rng() & 1u) ? 38 : -38;
            sb_bolt_x = -1;
            for (int m = 0; m < MAX7219_NUM_MODULES; m++) sb_flash[m] = 14u;
        }

        // Draw paddle (center blinks when blaster armed), bricks, bolt, ball
        for (int r = 0; r < 3; r++) {
            if (r == 1 && sb_blaster && ((now_ms / 83u) & 1u)) continue;
            fb_set(fb, 1, sb_py + r);
        }
        for (int i = 0; i < 15; i++) {
            for (int y = 0; y < 8; y++) if (sb_bricks[i] & (1u << y)) fb_set(fb, 24 + i, y);
        }
        if (sb_bolt_x >= 0) fb_set(fb, sb_bolt_x, sb_bolt_y);
        fb_set(fb, bx, by);
    } break;
    case SHOW_BOUNCE: {
        s_next_ms = now_ms + 8u;
        if (bnc_corner_until_ms != 0 && (int32_t)(now_ms - bnc_corner_until_ms) < 0) {
            uint8_t pulse = (((now_ms / 80u) & 1u) == 0) ? 0x0Fu : 0x00u;
            max7219_set_intensity(pulse);
        } else {
            if (bnc_corner_until_ms != 0) {
                bnc_corner_until_ms = 0;
                max7219_set_intensity(BNC_SHADES[bnc_shade_idx]);
            }
            if ((s_tick % 5u) == 0) {
                bnc_x = (int8_t)(bnc_x + bnc_dx);
                bnc_y = (int8_t)(bnc_y + bnc_dy);
                bool hx = (bnc_x <= 0 || bnc_x >= W - 1);
                bool hy = (bnc_y <= 0 || bnc_y >= H - 1);
                if (bnc_x <= 0) { bnc_x = 0; bnc_dx = 1; }
                else if (bnc_x >= W - 1) { bnc_x = W - 1; bnc_dx = -1; }
                if (bnc_y <= 0) { bnc_y = 0; bnc_dy = 1; }
                else if (bnc_y >= H - 1) { bnc_y = H - 1; bnc_dy = -1; }
                if (hx && hy) {
                    bnc_corner_until_ms = now_ms + 400u;
                    s_pending_sfx = AUDIO_CUE_SFX_PLIP;
                } else if (hx || hy) {
                    bnc_shade_idx = (uint8_t)((bnc_shade_idx + 1u) % 6u);
                    max7219_set_intensity(BNC_SHADES[bnc_shade_idx]);
                    s_pending_sfx = AUDIO_CUE_SFX_PLIP;
                }
            }
        }
        fb_set(fb, bnc_x, bnc_y); // Strictly 1 LED lit
    } break;
    case SHOW_HORIZON: {
        s_next_ms = now_ms + 8u;
        // Static hill silhouettes on Mod[0] (left) and Mod[4] (right)
        for (int x = 0; x <= 12; x++) {
            int top = (x * 7) / 12;
            for (int y = top; y < H; y++) fb_set(fb, x, y);
        }
        for (int x = 27; x < W; x++) {
            int top = ((39 - x) * 7) / 12;
            for (int y = top; y < H; y++) fb_set(fb, x, y);
        }
        uint32_t ph = now_ms % 24000u;
        bool is_day = (ph < 12000u);
        uint32_t t = is_day ? ph : (ph - 12000u);
        int cx = 6 + (int)((t * 28u) / 12000u);
        uint8_t arc = SINE_32[(t * 16u) / 12000u];
        int cy = 6 - (int)((arc * 5u) / 7u);
        int cm = cx / 8;
        if (cm >= MAX7219_NUM_MODULES) cm = MAX7219_NUM_MODULES - 1;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int d = m - cm; if (d < 0) d = -d;
            if (is_day) z[m] = (d == 0) ? 0x0Au : (d == 1 ? 0x04u : 0x01u);
            else        z[m] = (d == 0) ? 0x03u : (d == 1 ? 0x01u : 0x00u);
        }
        max7219_set_module_intensities(z);
        if (is_day) {
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if (dx == 0 || dy == 0) fb_set(fb, cx + dx, cy + dy);
        } else {
            // Crescent moon + twinkling stars
            fb_set(fb, cx, cy - 1); fb_set(fb, cx - 1, cy); fb_set(fb, cx, cy + 1);
            if (((now_ms / 400u) & 1u) == 0) fb_set(fb, 15, 1);
            if (((now_ms / 550u) & 1u) == 0) fb_set(fb, 22, 2);
            if (((now_ms / 700u) & 1u) == 0) fb_set(fb, 18, 0);
            if (((now_ms / 500u) & 1u) == 0) fb_set(fb, 25, 1);
        }
    } break;
    case SHOW_SCANNER: {
        s_next_ms = now_ms + 8u;
        uint8_t ph = (uint8_t)((s_tick >> 2) & 31u);
        int hx = (int)((SINE_32[ph] * (W - 1)) / 7);
        int hm = hx / 8;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int d = m - hm; if (d < 0) d = -d;
            z[m] = (d == 0) ? 0x0Fu : (d == 1 ? 0x05u : 0x01u);
        }
        max7219_set_module_intensities(z);
        for (int t = -2; t <= 2; t++) for (int y = 2; y <= 5; y++) fb_set(fb, hx + t, y);
    } break;
    case SHOW_EQUALIZER: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {0};
        for (int b = 0; b < 13; b++) {
            uint8_t h = (uint8_t)(1u + SINE_32[((s_tick >> 2) + (uint16_t)b * 5u) & 31u]);
            if (h > eq_peak[b]) eq_peak[b] = h;
            else if ((s_tick & 7u) == 0 && eq_peak[b] > 0) eq_peak[b]--;
            int x0 = b * 3;
            for (int r = 0; r < h && r < 8; r++) {
                fb_set(fb, x0, 7 - r); fb_set(fb, x0 + 1, 7 - r);
            }
            if (eq_peak[b] > 0 && eq_peak[b] <= 8) fb_set(fb, x0, 8 - eq_peak[b]);
            int m = x0 / 8;
            if (m < MAX7219_NUM_MODULES && h > z[m]) z[m] = h;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_FIREWORKS: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int i = 0; i < 2; i++) {
            if (fw_state[i] == 0 && (next_rng() & 63u) == 0) {
                fw_state[i] = 1;
                fw_x[i] = (int32_t)(4 + (next_rng() % 32));
                fw_y_q8[i] = 7 * 256;
                fw_vy_q8[i] = -70;
            } else if (fw_state[i] == 1) {
                fw_y_q8[i] += fw_vy_q8[i];
                int fy = (int)(fw_y_q8[i] >> 8);
                fb_set(fb, fw_x[i], fy);
                if (fy <= 2) { fw_state[i] = 2; fw_burst_ms[i] = now_ms; }
            } else if (fw_state[i] == 2) {
                uint32_t el = now_ms - fw_burst_ms[i];
                int r = (int)(el / 60u);
                int m = fw_x[i] / 8;
                if (m >= 0 && m < MAX7219_NUM_MODULES) z[m] = (uint8_t)(r < 6 ? (15 - r * 2) : 1);
                fb_set(fb, fw_x[i] + r, 2); fb_set(fb, fw_x[i] - r, 2);
                fb_set(fb, fw_x[i], 2 + r); fb_set(fb, fw_x[i], 2 - r);
                fb_set(fb, fw_x[i] + r, 2 + r); fb_set(fb, fw_x[i] - r, 2 + r);
                if (el > 420u) fw_state[i] = 0;
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_WARP: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {0x0B, 0x04, 0x01, 0x04, 0x0B};
        max7219_set_module_intensities(z);
        for (int i = 0; i < 18; i++) {
            wrp_x_q8[i] += wrp_vx_q8[i]; wrp_y_q8[i] += wrp_vy_q8[i];
            int sx = (int)(wrp_x_q8[i] >> 8), sy = (int)(wrp_y_q8[i] >> 8);
            if (sx < 0 || sx >= W || sy < 0 || sy >= H) {
                wrp_x_q8[i] = 20 * 256; wrp_y_q8[i] = 4 * 256;
                wrp_vx_q8[i] = (int16_t)((int)(next_rng() % 80) - 40);
                wrp_vy_q8[i] = (int16_t)((int)(next_rng() % 30) - 15);
                if (wrp_vx_q8[i] == 0 && wrp_vy_q8[i] == 0) wrp_vx_q8[i] = 24;
            } else {
                fb_set(fb, sx, sy);
            }
        }
    } break;
    case SHOW_PENDULUM: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + (SINE_32[((s_tick >> 3) + (uint16_t)m * 6u) & 31u] >> 1));
        }
        max7219_set_module_intensities(z);
        for (int i = 0; i < 10; i++) {
            int y = SINE_32[((s_tick * (10u + (uint16_t)i)) >> 5) & 31u];
            fb_set(fb, 2 + i * 4, y);
        }
    } break;
    case SHOW_HELIX: {
        s_next_ms = now_ms + 8u;
        uint8_t ph = (uint8_t)(s_tick >> 2);
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + (SINE_32[(ph + (uint16_t)m * 6u) & 31u]));
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            uint8_t y1 = SINE_32[(x + ph) & 31u];
            uint8_t y2 = SINE_32[(x + ph + 16u) & 31u];
            fb_set(fb, x, y1); fb_set(fb, x, y2);
            if ((x & 3) == 0) {
                int lo = (y1 < y2) ? y1 : y2, hi = (y1 < y2) ? y2 : y1;
                for (int r = lo; r <= hi; r++) fb_set(fb, x, r);
            }
        }
    } break;
    case SHOW_RIPPLES: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int i = 0; i < 3; i++) {
            if (!rip_act[i] && (next_rng() & 63u) == 0) {
                rip_act[i] = true; rip_x[i] = (int8_t)(next_rng() % W);
                rip_y[i] = (int8_t)(next_rng() % H); rip_r[i] = 0;
            } else if (rip_act[i]) {
                if ((s_tick & 7u) == 0) rip_r[i]++;
                int m = rip_x[i] / 8;
                if (m >= 0 && m < MAX7219_NUM_MODULES && z[m] < 10) z[m] = 10;
                for (int y = 0; y < H; y++) {
                    for (int x = 0; x < W; x++) {
                        int d = (x > rip_x[i] ? x - rip_x[i] : rip_x[i] - x) +
                                (y > rip_y[i] ? y - rip_y[i] : rip_y[i] - y);
                        if (d == rip_r[i]) fb_set(fb, x, y);
                    }
                }
                if (rip_r[i] > 10) rip_act[i] = false;
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_FIREFLIES: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int i = 0; i < 12; i++) {
            ff_x_q8[i] += ff_vx_q8[i]; ff_y_q8[i] += ff_vy_q8[i];
            if (ff_x_q8[i] < 0) { ff_x_q8[i] = 0; ff_vx_q8[i] = (int16_t)-ff_vx_q8[i]; }
            if (ff_x_q8[i] >= W * 256) { ff_x_q8[i] = (W - 1) * 256; ff_vx_q8[i] = (int16_t)-ff_vx_q8[i]; }
            if (ff_y_q8[i] < 0) { ff_y_q8[i] = 0; ff_vy_q8[i] = (int16_t)-ff_vy_q8[i]; }
            if (ff_y_q8[i] >= H * 256) { ff_y_q8[i] = (H - 1) * 256; ff_vy_q8[i] = (int16_t)-ff_vy_q8[i]; }
            int fx = (int)(ff_x_q8[i] >> 8), fy = (int)(ff_y_q8[i] >> 8);
            fb_set(fb, fx, fy);
            int m = fx / 8;
            if (m >= 0 && m < MAX7219_NUM_MODULES && z[m] < 13) z[m] = (uint8_t)(z[m] + 2u);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_LAVA: {
        s_next_ms = now_ms + 8u;
        uint16_t sf = anim_speed_q8_factor();
        for (int i = 0; i < 4; i++) {
            lv_x[i] += ((int32_t)lv_vx[i] * (int32_t)sf) >> 8;
            lv_y[i] += ((int32_t)lv_vy[i] * (int32_t)sf) >> 8;
            if (lv_x[i] < 2 * 256 || lv_x[i] > 37 * 256) lv_vx[i] = (int16_t)-lv_vx[i];
            if (lv_y[i] < 1 * 256 || lv_y[i] > 6 * 256)  lv_vy[i] = (int16_t)-lv_vy[i];
        }
        uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int32_t field = 0;
                for (int i = 0; i < 4; i++) {
                    int32_t dx = x - (lv_x[i] >> 8);
                    int32_t dy = y - (lv_y[i] >> 8);
                    field += 200 / (dx * dx + dy * dy + 1);
                }
                if (field >= 65) {
                    fb_set(fb, x, y);
                    int m = x / 8;
                    if (field > 140 && z[m] < 12) z[m] = 12;
                }
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_WATER: {
        s_next_ms = now_ms + 8u;
        if ((s_tick % 300u) == 0) wt_h[2 + (next_rng() % 36)] = 700;
        for (int x = 0; x < W; x++) {
            int16_t hl = (x > 0) ? wt_h[x - 1] : wt_h[0];
            int16_t hr = (x < W - 1) ? wt_h[x + 1] : wt_h[W - 1];
            int32_t acc = ((int32_t)hl + hr - 2 * wt_h[x]) / 12 - wt_v[x] / 28 - wt_h[x] / 64;
            wt_v[x] = (int16_t)(wt_v[x] + acc);
        }
        uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
        for (int x = 0; x < W; x++) {
            wt_h[x] = (int16_t)(wt_h[x] + wt_v[x]);
            int sy = 4 - (wt_h[x] / 200);
            if (sy < 0) sy = 0;
            if (sy > 7) sy = 7;
            for (int r = sy; r < H; r++) fb_set(fb, x, r);
            int m = x / 8;
            uint8_t e = (uint8_t)(2 + (7 - sy));
            if (e > z[m]) z[m] = e;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_SAND: {
        s_next_ms = now_ms + 16u;
        int ex = (int)(SINE_32[(s_tick >> 4) & 31u] * 5u + 2u);
        if (!sand_drain && sand_grid[0][ex] == 0) sand_grid[0][ex] = 1;
        if (sand_drain) {
            for (int x = 0; x < W; x++) if ((x & 3) == 0) sand_grid[H - 1][x] = 0;
        }
        uint16_t cnt = 0;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int y = H - 2; y >= 0; y--) {
            for (int x = 0; x < W; x++) {
                if (!sand_grid[y][x]) continue;
                if (!sand_grid[y + 1][x]) { sand_grid[y][x] = 0; sand_grid[y + 1][x] = 1; }
                else if (x > 0 && !sand_grid[y + 1][x - 1]) { sand_grid[y][x] = 0; sand_grid[y + 1][x - 1] = 1; }
                else if (x < W - 1 && !sand_grid[y + 1][x + 1]) { sand_grid[y][x] = 0; sand_grid[y + 1][x + 1] = 1; }
            }
        }
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                if (sand_grid[y][x]) {
                    cnt++;
                    fb_set(fb, x, y);
                    int m = x / 8;
                    if (z[m] < 10) z[m]++;
                }
            }
        }
        if (cnt > 208) sand_drain = true;
        else if (cnt < 20) sand_drain = false;
        max7219_set_module_intensities(z);
    } break;
    case SHOW_CRADLE: {
        s_next_ms = now_ms + 8u;
        static const uint8_t SWING_16[16] = {0, 1, 2, 2, 3, 3, 4, 4, 4, 4, 3, 3, 2, 2, 1, 0};
        uint16_t ph = (uint16_t)((s_tick >> 1) % 64u);
        uint8_t z[MAX7219_NUM_MODULES] = {3, 3, 3, 3, 3};
        int off_l = 0, off_r = 0;
        if (ph < 16) off_l = (int)SWING_16[ph];
        else if (ph < 32) { int s = (ph - 16) / 3; if (s < 5) z[s] = 0x0F; }
        else if (ph < 48) { int r = (int)SWING_16[ph - 32]; off_r = (r > 3) ? 3 : r; }
        else { int s = 4 - (ph - 48) / 3; if (s >= 0 && s < 5) z[s] = 0x0F; }
        max7219_set_module_intensities(z);
        for (int m = 0; m < 5; m++) {
            int bx = 4 + m * 8 + (m == 0 ? -off_l : (m == 4 ? off_r : 0));
            int by = (m == 0 && off_l > 3) || (m == 4 && off_r > 3) ? 4 : 6;
            if (bx >= 0 && bx < W) {
                fb_set(fb, 4 + m * 8, 0);
                fb_set(fb, bx, by); fb_set(fb, bx, by - 1);
            }
        }
    } break;
    case SHOW_ORBIT: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {2, 3, 7, 3, 2};
        fb_set(fb, 20, 4); fb_set(fb, 19, 4); fb_set(fb, 21, 4); fb_set(fb, 20, 3); fb_set(fb, 20, 5);
        for (int i = 0; i < 3; i++) {
            int32_t dx = 20 * 256 - ob_x[i];
            int32_t dy = 4 * 256 - ob_y[i];
            int32_t r2 = ((dx >> 8) * (dx >> 8)) + ((dy >> 8) * (dy >> 8)) + 4;
            ob_vx[i] += (dx / r2) >> 3;
            ob_vy[i] += (dy / r2) >> 3;
            ob_x[i] += ob_vx[i];
            ob_y[i] += ob_vy[i];
            int cx = (int)(ob_x[i] >> 8), cy = (int)(ob_y[i] >> 8);
            if (cx < -4 || cx > W + 3 || cy < -4 || cy > H + 3) {
                ob_x[i] = (i == 0) ? 8 * 256 : (i == 1 ? 32 * 256 : 20 * 256);
                ob_y[i] = (i == 2) ? 1 * 256 : 4 * 256;
                ob_vx[i] = (i == 2) ? 36 : 0;
                ob_vy[i] = (i == 0) ? 16 : (i == 1 ? -15 : 0);
                continue;
            }
            if (cx >= 0 && cx < W && cy >= 0 && cy < H) {
                fb_set(fb, cx, cy);
                int m = cx / 8;
                if (m == 2) z[2] = 0x0F;
                else if (z[m] < 10) z[m] = 10;
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_STRING: {
        s_next_ms = now_ms + 8u;
        if ((s_tick % 360u) == 0) st_y[4 + (next_rng() % 32)] = 650;
        for (int x = 1; x < W - 1; x++) {
            int32_t acc = ((int32_t)st_y[x - 1] + st_y[x + 1] - 2 * st_y[x]) / 10 - st_v[x] / 36;
            st_v[x] = (int16_t)(st_v[x] + acc);
        }
        uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
        for (int x = 0; x < W; x++) {
            st_y[x] = (int16_t)(st_y[x] + st_v[x]);
            int sy = 4 - (st_y[x] / 220);
            if (sy < 0) sy = 0;
            if (sy > 7) sy = 7;
            fb_set(fb, x, sy);
            int m = x / 8;
            int e = 2 + (st_y[x] >= 0 ? st_y[x] : -st_y[x]) / 80;
            if (e > z[m]) z[m] = (uint8_t)(e > 15 ? 15 : e);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_STARS: {
        s_next_ms = now_ms + 40u;
        max7219_set_intensity(3);
        for (int i = 0; i < STAR_N; i++) {
            uint8_t p = (uint8_t)((s_tick + star_ph[i]) & 63u);
            if (p < 40u) fb_set(fb, star_x[i], star_y[i]);
            if (p == 63u) { star_x[i] = (uint8_t)(next_rng() % W); star_y[i] = (uint8_t)(next_rng() % H); }
        }
    } break;
    case SHOW_FIRE: {
        s_next_ms = now_ms + 33u;
        if ((next_rng() % 45u) == 0u) s_pending_sfx = AUDIO_CUE_SFX_CRACKLE;
        max7219_set_intensity(6);
        for (int x = 0; x < W; x++) fire_h[H][x] = ((next_rng() % 10u) < 9u) ? 7u : 5u;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int sx = x + (int)(next_rng() % 3u) - 1;
                if (sx < 0) sx = 0; else if (sx >= W) sx = W - 1;
                uint8_t src = fire_h[y + 1][sx];
                uint8_t dec = (uint8_t)((next_rng() & 1u) + ((y < 3) ? 1u : 0u));
                fire_h[y][x] = (src > dec) ? (uint8_t)(src - dec) : 0u;
                uint8_t h = fire_h[y][x];
                if (h >= 4u || (h >= 2u && ((s_tick + x + y) & 1u))) fb_set(fb, x, y);
            }
        }
    } break;
    case SHOW_MATRIX: {
        s_next_ms = now_ms + 16u;
        max7219_set_intensity(6);
        for (int x = 0; x < W; x++) {
            mtx_y[x] = (int16_t)(mtx_y[x] + mtx_spd[x]);
            int hy = mtx_y[x] >> 8;
            if (hy - (int)mtx_len[x] >= H) {
                mtx_y[x] = -(int16_t)(1 + (next_rng() % 4)) * 256;
                mtx_spd[x] = (uint8_t)(40u + (next_rng() % 101u));
                mtx_len[x] = (uint8_t)(2u + (next_rng() % 4u));
                hy = mtx_y[x] >> 8;
            }
            for (int k = 0; k <= (int)mtx_len[x]; k++) {
                int py = hy - k;
                if (k == 0 && ((s_tick + x) & 7u) == 0u) continue;
                if (py >= 0 && py < H) fb_set(fb, x, py);
            }
        }
    } break;
    case SHOW_ANT: {
        s_next_ms = now_ms + 16u;
        max7219_set_intensity(5);
        static const int8_t DX[4] = {0, 1, 0, -1}, DY[4] = {-1, 0, 1, 0};
        for (int m = 0; m < 6; m++) {
            if (ant_g[ant_y][ant_x]) { ant_dir = (uint8_t)((ant_dir + 3u) & 3u); ant_g[ant_y][ant_x] = 0; }
            else { ant_dir = (uint8_t)((ant_dir + 1u) & 3u); ant_g[ant_y][ant_x] = 1; }
            ant_x = (uint8_t)((ant_x + W + DX[ant_dir]) % W);
            ant_y = (uint8_t)((ant_y + H + DY[ant_dir]) % H);
            ant_moves++;
        }
        uint16_t pop = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (ant_g[y][x]) { fb_set(fb, x, y); pop++; }
        if (pop == ant_last_pop) ant_stall++; else { ant_stall = 0; ant_last_pop = pop; }
        if ((now_ms / 125u) & 1u) fb_set(fb, ant_x, ant_y);
        if (ant_moves >= 3000u || ant_stall >= 34u) {
            memset(ant_g, 0, sizeof(ant_g)); ant_x = W / 2; ant_y = H / 2; ant_dir = 0;
            ant_moves = 0; ant_last_pop = 0; ant_stall = 0;
        }
    } break;
    case SHOW_MAZE: {
        max7219_set_intensity(5);
        static const int8_t CDX[4] = {1, -1, 0, 0}, CDY[4] = {0, 0, 1, -1};
        if (mz_phase == 0) {
            s_next_ms = now_ms + 40u;
            if (mz_sp >= 0) {
                uint8_t cur = mz_stk[mz_sp];
                int cx = cur % MZ_W, cy = cur / MZ_W;
                uint8_t nbr[4]; int nn = 0;
                for (int d = 0; d < 4; d++) {
                    int nx = cx + CDX[d], ny = cy + CDY[d];
                    if (nx >= 0 && nx < MZ_W && ny >= 0 && ny < MZ_H && !mz_vis[ny * MZ_W + nx]) nbr[nn++] = (uint8_t)d;
                }
                if (nn > 0) {
                    int d = nbr[next_rng() % (uint32_t)nn];
                    int nx = cx + CDX[d], ny = cy + CDY[d];
                    mz_walls[cy * 2 + 1 + CDY[d]][cx * 2 + 1 + CDX[d]] = 0;
                    mz_walls[ny * 2 + 1][nx * 2 + 1] = 0;
                    uint8_t ni = (uint8_t)(ny * MZ_W + nx);
                    mz_vis[ni] = 1; mz_stk[++mz_sp] = ni;
                } else mz_sp--;
            } else {
                // BFS from 0 to (MZ_W-1, MZ_H-1)
                uint8_t q[MZ_W * MZ_H], qh = 0, qt = 0;
                memset(mz_vis, 0, sizeof(mz_vis));
                memset(mz_prev, 0xFF, sizeof(mz_prev));
                q[qt++] = 0; mz_vis[0] = 1;
                uint8_t goal = (uint8_t)(MZ_W * MZ_H - 1);
                while (qh < qt) {
                    uint8_t cur = q[qh++];
                    if (cur == goal) break;
                    int cx = cur % MZ_W, cy = cur / MZ_W;
                    for (int d = 0; d < 4; d++) {
                        int nx = cx + CDX[d], ny = cy + CDY[d];
                        if (nx >= 0 && nx < MZ_W && ny >= 0 && ny < MZ_H &&
                            !mz_walls[cy * 2 + 1 + CDY[d]][cx * 2 + 1 + CDX[d]]) {
                            uint8_t ni = (uint8_t)(ny * MZ_W + nx);
                            if (!mz_vis[ni]) { mz_vis[ni] = 1; mz_prev[ni] = cur; q[qt++] = ni; }
                        }
                    }
                }
                mz_plen = 0;
                for (uint8_t u = goal; u != 0xFF && mz_plen < MZ_W * MZ_H; u = mz_prev[u]) mz_path[mz_plen++] = u;
                mz_pidx = mz_plen - 1;
                mz_phase = 1;
            }
        } else if (mz_phase == 1) {
            s_next_ms = now_ms + 60u;
            if (mz_pidx > 0) mz_pidx--; else { mz_phase = 2; mz_hold_ms = now_ms + 2000u; }
        } else {
            s_next_ms = now_ms + 60u;
            if ((int32_t)(now_ms - mz_hold_ms) >= 0) mz_reset();
        }
        for (int y = 0; y < H; y++) for (int x = 0; x < 39; x++) if (mz_walls[y][x]) fb_set(fb, x, y);
        if (mz_phase >= 1 && ((now_ms / 150u) & 1u)) {
            for (int k = mz_plen - 1; k >= mz_pidx; k--) {
                uint8_t u = mz_path[k];
                fb_set(fb, (u % MZ_W) * 2 + 1, (u / MZ_W) * 2 + 1);
            }
        }
    } break;
    case SHOW_SORT: {
        max7219_set_intensity(6);
        int ca = -1, cb = -1;
        if (srt_phase == 0) {
            s_next_ms = now_ms + 12u;
            if (srt_alg == 0) { // bubble
                if (srt_i < W - 1) {
                    ca = srt_j; cb = srt_j + 1;
                    if (srt_v[srt_j] > srt_v[srt_j + 1]) { uint8_t t = srt_v[srt_j]; srt_v[srt_j] = srt_v[srt_j + 1]; srt_v[srt_j + 1] = t; }
                    if (++srt_j >= W - 1 - srt_i) { srt_j = 0; srt_i++; }
                } else { srt_phase = 1; srt_i = 0; }
            } else if (srt_alg == 1) { // insertion
                if (srt_i == 0) { srt_i = 1; srt_j = 1; }
                if (srt_i < W) {
                    if (srt_j > 0 && srt_v[srt_j - 1] > srt_v[srt_j]) {
                        ca = srt_j - 1; cb = srt_j;
                        uint8_t t = srt_v[srt_j - 1]; srt_v[srt_j - 1] = srt_v[srt_j]; srt_v[srt_j] = t;
                        srt_j--;
                    } else { srt_i++; srt_j = srt_i; }
                } else { srt_phase = 1; srt_i = 0; }
            } else { // cocktail
                if (srt_lo < srt_hi) {
                    if (srt_dir) {
                        ca = srt_j; cb = srt_j + 1;
                        if (srt_v[srt_j] > srt_v[srt_j + 1]) { uint8_t t = srt_v[srt_j]; srt_v[srt_j] = srt_v[srt_j + 1]; srt_v[srt_j + 1] = t; }
                        if (++srt_j >= srt_hi) { srt_hi--; srt_dir = 0; srt_j = srt_hi; }
                    } else {
                        if (srt_j > srt_lo) {
                            ca = srt_j - 1; cb = srt_j;
                            if (srt_v[srt_j - 1] > srt_v[srt_j]) { uint8_t t = srt_v[srt_j - 1]; srt_v[srt_j - 1] = srt_v[srt_j]; srt_v[srt_j] = t; }
                            srt_j--;
                        } else { srt_lo++; srt_dir = 1; srt_j = srt_lo; }
                    }
                } else { srt_phase = 1; srt_i = 0; }
            }
        } else if (srt_phase == 1) {
            s_next_ms = now_ms + 10u;
            if (srt_i < W) srt_i++; else { srt_phase = 2; srt_hold_ms = now_ms + 1000u; }
        } else {
            s_next_ms = now_ms + 20u;
            if ((int32_t)(now_ms - srt_hold_ms) >= 0) { srt_alg = (uint8_t)((srt_alg + 1u) % 3u); srt_reset(); }
        }
        bool hi_on = ((now_ms / 50u) & 1u) == 0u;
        for (int x = 0; x < W; x++) {
            if ((x == ca || x == cb) && !hi_on) continue;
            int bh = (srt_phase == 1 && x == (int)srt_i) ? H : (int)srt_v[x];
            for (int y = H - bh; y < H; y++) fb_set(fb, x, y);
        }
    } break;
    case SHOW_HEART: {
        // Classic betel-leaf heart with lub-dub heartbeat pulse + radiating waves
        s_next_ms = now_ms + 16u;
        static const uint8_t HEART_BIG[8] = {
            0x66, 0xFF, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00
        };
        static const uint8_t HEART_SML[8] = {
            0x00, 0x66, 0x7E, 0x7E, 0x3C, 0x18, 0x00, 0x00
        };
        uint32_t hb = now_ms % 1000u;
        bool beat = (hb < 110u) || (hb >= 210u && hb < 320u); // lub-dub double pulse
        if (hb < 110u && !s_sfx_latch) { s_pending_sfx = AUDIO_CUE_SFX_HEART; s_sfx_latch = 1; }
        else if (hb >= 500u) { s_sfx_latch = 0; }
        uint8_t c_brt = beat ? 0x0Bu : (uint8_t)(2u + (SINE_32[(hb * 32u / 1000u) & 31u] >> 1));
        uint8_t mid_b = (c_brt > 3u) ? (uint8_t)(c_brt - 3u) : 1u;
        uint8_t out_b = (c_brt > 6u) ? (uint8_t)(c_brt - 6u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {out_b, mid_b, c_brt, mid_b, out_b};
        max7219_set_module_intensities(z);

        draw_8x8_at(fb, 16, beat ? HEART_BIG : HEART_SML);
        // Radiating side pulse arcs across [1|0] and [3|4]
        int w = (int)((hb * 14u) / 1000u);
        if (w < 14) {
            fb_set(fb, 14 - w, 3); fb_set(fb, 14 - w, 4);
            fb_set(fb, 25 + w, 3); fb_set(fb, 25 + w, 4);
            if (w >= 2 && w < 12) {
                fb_set(fb, 15 - w, 2); fb_set(fb, 15 - w, 5);
                fb_set(fb, 24 + w, 2); fb_set(fb, 24 + w, 5);
            }
        }
    } break;
    case SHOW_ECG: {
        // Live cardiac monitor P-Q-R-S-T sweep with erase gap & bright R-wave spotlight
        s_next_ms = now_ms + 8u;
        // 20-column repeating P-Q-R-S-T waveform (row 0 = top, row 7 = bottom)
        static const uint8_t ECG_WAVE[20] = {
            5, 5, 4, 4, 5, 5, 6, 1, 7, 5, 5, 4, 3, 4, 5, 5, 5, 5, 5, 5
        };
        int head = (int)((now_ms / 48u) % W);
        int hm = head / 8;
        uint8_t head_y = ECG_WAVE[head % 20];
        if (head_y <= 2 && !s_sfx_latch) { s_pending_sfx = AUDIO_CUE_SFX_HEART; s_sfx_latch = 1; }
        else if (head_y > 4) { s_sfx_latch = 0; }
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            if (m == hm) z[m] = (head_y <= 2) ? 0x0Fu : 0x0Au; // Flash bright on R-peak
            else {
                int dist = (hm - m + MAX7219_NUM_MODULES) % MAX7219_NUM_MODULES;
                z[m] = (dist == 1) ? 0x06u : (dist == 2 ? 0x04u : (dist == 3 ? 0x02u : 0x01u));
            }
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            // 5-pixel moving erase gap just ahead of the stylus
            int ahead = (x - head + W) % W;
            if (ahead >= 1 && ahead <= 5) continue;
            uint8_t y = ECG_WAVE[x % 20];
            uint8_t yp = ECG_WAVE[(x + 19) % 20];
            fb_set(fb, x, y);
            // Connect steep QRS vertical strokes cleanly
            int lo = (y < yp) ? y : yp;
            int hi = (y < yp) ? yp : y;
            if (ahead != 6 && hi - lo > 1) {
                for (int r = lo; r <= hi; r++) fb_set(fb, x, r);
            }
        }
    } break;
    case SHOW_AQUARIUM: {
        // 5-module underwater tank: swaying kelp, rising bubbles, 4 wagging fish
        s_next_ms = now_ms + 24u;

        // Subtle underwater caustic shimmer across the 5 modules
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            uint8_t wave = SINE_32[((s_tick >> 2) + (uint32_t)(m * 6)) & 31u];
            z[m] = (uint8_t)(2u + (wave >> 2)); // 2..5 intensity
        }
        max7219_set_module_intensities(z);

        // 4 swaying seaweed/kelp stalks along the tank floor
        static const uint8_t KELP_X[4] = { 3, 13, 27, 36 };
        static const uint8_t KELP_H[4] = { 3,  4,  3,  4 };
        for (int k = 0; k < 4; k++) {
            int sway = (SINE_32[((s_tick >> 3) + (uint32_t)(k * 9)) & 31u] >= 8u) ? 1 : 0;
            if (k & 1) sway = -sway;
            int kx = KELP_X[k];
            int kh = KELP_H[k];
            for (int r = 0; r < kh; r++) {
                int off = (r >= 2) ? sway : 0;
                fb_set(fb, kx + off, 7 - r);
            }
        }
        // Small bubbler stone at x=14..15, y=7
        fb_set(fb, 14, 7);
        fb_set(fb, 15, 7);

        // 4 rising air bubbles with gentle horizontal wobble
        for (int b = 0; b < 4; b++) {
            aq_bub[b].y_q8 -= (int16_t)aq_bub[b].spd_q8;
            if (aq_bub[b].y_q8 < -256) {
                aq_bub[b].y_q8 = 6 * 256 + (int16_t)(next_rng() & 0x7Fu);
            }
            int by = aq_bub[b].y_q8 >> 8;
            if (by >= 0 && by < H) {
                int wob = (SINE_32[((s_tick >> 2) + aq_bub[b].phase) & 31u] >= 8u) ? 1 : 0;
                fb_set(fb, (int)aq_bub[b].base_x + wob, by);
            }
        }

        // 4 swimming fish (2 big 5x3, 2 small 3x3) with wagging tails and gentle bob
        for (int f = 0; f < 4; f++) {
            aq_fish[f].x_q8 += aq_fish[f].vx_q8;
            if (aq_fish[f].vx_q8 > 0 && aq_fish[f].x_q8 > (W + 4) * 256) {
                aq_fish[f].vx_q8 = (int16_t)(-aq_fish[f].vx_q8);
            } else if (aq_fish[f].vx_q8 < 0 && aq_fish[f].x_q8 < -6 * 256) {
                aq_fish[f].vx_q8 = (int16_t)(-aq_fish[f].vx_q8);
            }

            int fx = aq_fish[f].x_q8 >> 8;
            int bob = (SINE_32[((s_tick >> 3) + aq_fish[f].phase) & 31u] >= 11u) ? 1 :
                      (SINE_32[((s_tick >> 3) + aq_fish[f].phase) & 31u] <= 4u)  ? -1 : 0;
            int fy = (int)aq_fish[f].base_y + bob;
            if (fy < 1) fy = 1;
            if (fy > 6) fy = 6;

            int dir = (aq_fish[f].vx_q8 >= 0) ? 1 : -1;
            bool wag = (((s_tick >> 2) + (uint32_t)f) & 1u) != 0;

            if (aq_fish[f].big) {
                // 5x3 big fish: nose at +2*dir, body at 0/+1*dir, peduncle at -1*dir, wagging tail at -2*dir
                fb_set(fb, fx + 2 * dir, fy);
                for (int dy = -1; dy <= 1; dy++) {
                    fb_set(fb, fx + 1 * dir, fy + dy);
                    fb_set(fb, fx,           fy + dy);
                }
                fb_set(fb, fx - 1 * dir, fy);
                if (wag) {
                    fb_set(fb, fx - 2 * dir, fy - 1);
                    fb_set(fb, fx - 2 * dir, fy + 1);
                } else {
                    fb_set(fb, fx - 2 * dir, fy);
                }
            } else {
                // 3x3 minnow: nose at +1*dir, body at 0, wagging tail at -1*dir
                fb_set(fb, fx + 1 * dir, fy);
                fb_set(fb, fx, fy - 1);
                fb_set(fb, fx, fy);
                fb_set(fb, fx, fy + 1);
                if (wag) {
                    fb_set(fb, fx - 1 * dir, fy - 1);
                    fb_set(fb, fx - 1 * dir, fy + 1);
                } else {
                    fb_set(fb, fx - 1 * dir, fy);
                }
            }
        }
    } break;
    case SHOW_MOON: {
        s_next_ms = now_ms + 75u;
        max7219_set_intensity(4);
        /* Gentle twinkling stars in left (0..13) and right (26..39) wings */
        static const uint8_t SX[10] = {1, 4, 7, 10, 12, 27, 30, 33, 36, 38};
        static const uint8_t SY[10] = {1, 5, 2, 6, 3, 2, 6, 1, 4, 6};
        for (int i = 0; i < 10; i++) {
            uint8_t ph = (uint8_t)((s_tick + (uint16_t)i * 7u) & 31u);
            if (ph < 22u) fb_set(fb, SX[i], SY[i]);
        }
        /* Full lunar cycle timelapse (256 phases -> ~19.2 s per full synodic cycle) */
        uint8_t phase = (uint8_t)(s_tick & 0xFFu);
        moon_draw_disc(phase, 16, (moon_put_fn)fb_set_cb, fb);
        /* Subtle rim cue at New Moon so the disc position stays readable */
        if (phase < 10u || phase > 246u) {
            fb_set(fb, 18, 0); fb_set(fb, 21, 0);
            fb_set(fb, 18, 7); fb_set(fb, 21, 7);
        }
    } break;
    case SHOW_TRAIN: {
        s_next_ms = now_ms + 16u;
        if ((s_tick % 75u) == 0u) s_pending_sfx = AUDIO_CUE_SFX_TRAIN;
        trn_x_q8 += 42;
        if (trn_x_q8 > (W + 4) * 256) trn_x_q8 = -(28 * 256);
        int lx = trn_x_q8 >> 8;

        // Track rail dots along row 7
        for (int x = 0; x < W; x += 2) fb_set(fb, x, 7);

        // Steam locomotive (cols lx+18..lx+25, rows 4..7)
        for (int c = 18; c <= 23; c++) { fb_set(fb, lx + c, 5); fb_set(fb, lx + c, 6); }
        fb_set(fb, lx + 24, 5); fb_set(fb, lx + 24, 6); // boiler nose
        fb_set(fb, lx + 23, 4);                          // smokestack
        fb_set(fb, lx + 18, 4); fb_set(fb, lx + 19, 4); // cab roof
        fb_set(fb, lx + 25, 6);                          // cowcatcher / headlight
        fb_set(fb, lx + 19, 7); fb_set(fb, lx + 22, 7); // wheels

        // 3 lit-window passenger cars (cols 0..4, 6..10, 12..16)
        for (int k = 0; k < 3; k++) {
            int cx = lx + k * 6;
            for (int c = 0; c < 5; c++) fb_set(fb, cx + c, 5);
            fb_set(fb, cx, 6); fb_set(fb, cx + 2, 6); fb_set(fb, cx + 4, 6); // lit windows
            fb_set(fb, cx + 1, 7); fb_set(fb, cx + 3, 7);                    // wheels
            fb_set(fb, cx + 5, 6);                                           // coupler
        }

        // Drifting smoke puffs from smokestack
        if ((s_tick % 9u) == 0u) {
            for (int i = 0; i < 5; i++) {
                if (trn_smk_life[i] == 0u) {
                    trn_smk_x[i] = (int16_t)((lx + 23) * 256);
                    trn_smk_y[i] = 3 * 256;
                    trn_smk_life[i] = 28u;
                    break;
                }
            }
        }
        for (int i = 0; i < 5; i++) {
            if (trn_smk_life[i] > 0u) {
                trn_smk_x[i] -= 20;
                trn_smk_y[i] -= 14;
                trn_smk_life[i]--;
                fb_set(fb, trn_smk_x[i] >> 8, trn_smk_y[i] >> 8);
            }
        }

        // 5-zone intensity follows headlight across modules 0..4 (0x00..0x07)
        int head_x = lx + 26;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int mc = m * 8 + 4;
            int d = mc - head_x;
            if (d < 0) d = -d;
            int v = 7 - (d / 4);
            if (v < 0) v = 0;
            z[m] = (uint8_t)v;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_HEARTH: {
        s_next_ms = now_ms + 24u;
        if ((next_rng() % 45u) == 0u) s_pending_sfx = AUDIO_CUE_SFX_CRACKLE;
        // Update cozy flame heights on cols 12..27 (indices 0..15)
        for (int i = 0; i < 16; i++) {
            int dist = (i < 8) ? (7 - i) : (i - 8);
            int maxh = 6 - (dist / 2);
            if (maxh < 2) maxh = 2;
            uint8_t target = (uint8_t)(1u + (next_rng() % (uint32_t)maxh));
            if ((s_tick & 1u) == 0u) {
                if (hrt_h[i] < target) hrt_h[i]++;
                else if (hrt_h[i] > target && hrt_h[i] > 1u) hrt_h[i]--;
            }
            for (uint8_t r = 0; r < hrt_h[i]; r++) {
                fb_set(fb, 12 + i, (H - 1) - (int)r);
            }
        }
        // Subtle hearth log base glow
        for (int x = 11; x <= 28; x++) fb_set(fb, x, 7);

        // Sparse rising embers with gentle wind drift
        if ((s_tick % 11u) == 0u) {
            for (int i = 0; i < 6; i++) {
                if (hrt_elife[i] == 0u) {
                    hrt_ex[i] = (int16_t)((14 + (int)(next_rng() % 12u)) * 256);
                    hrt_ey[i] = 5 * 256;
                    hrt_elife[i] = (uint8_t)(18u + (next_rng() % 18u));
                    break;
                }
            }
        }
        int wind = (int)SINE_32[(s_tick >> 4) & 31u] - 3;
        for (int i = 0; i < 6; i++) {
            if (hrt_elife[i] > 0u) {
                hrt_ex[i] = (int16_t)(hrt_ex[i] + wind * 6);
                hrt_ey[i] = (int16_t)(hrt_ey[i] - 28);
                hrt_elife[i]--;
                fb_set(fb, hrt_ex[i] >> 8, hrt_ey[i] >> 8);
            }
        }

        // Low-glare warm flicker: outer wings 0x00..0x01, center 0x02..0x07
        uint8_t flk = (uint8_t)(next_rng() & 3u);
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(flk & 1u),
            (uint8_t)(2u + (flk >> 1)),
            (uint8_t)(4u + flk),
            (uint8_t)(2u + ((flk + 1u) & 1u)),
            (uint8_t)((flk >> 1) & 1u)
        };
        max7219_set_module_intensities(z);
    } break;
    case SHOW_SNOW: {
        s_next_ms = now_ms + 24u;
        uint8_t br = (uint8_t)(1u + (SINE_32[(s_tick >> 5) & 31u] / 3u)); // 0x01..0x03
        max7219_set_intensity(br);

        int breeze = (int)SINE_32[(s_tick >> 4) & 31u] - 3;
        for (int i = 0; i < SNOW_N; i++) {
            snw_x[i] = (int16_t)(snw_x[i] + breeze * 4);
            snw_y[i] = (int16_t)(snw_y[i] + snw_spd[i]);
            if (snw_x[i] < 0) snw_x[i] = (int16_t)(snw_x[i] + W * 256);
            if (snw_x[i] >= W * 256) snw_x[i] = (int16_t)(snw_x[i] - W * 256);
            int fx = snw_x[i] >> 8;
            int fy = snw_y[i] >> 8;
            int ground = H - 1 - (int)snw_bank[fx];
            if (fy >= ground) {
                if (snw_bank[fx] < 3u) snw_bank[fx]++;
                snw_x[i]   = (int16_t)((next_rng() % W) * 256);
                snw_y[i]   = 0;
                snw_spd[i] = (uint8_t)(10u + (next_rng() % 14u));
            } else if (fy >= 0) {
                fb_set(fb, fx, fy);
            }
        }
        // Slow melt once deep
        if ((s_tick % 24u) == 0u) {
            int mx = (int)(next_rng() % W);
            if (snw_bank[mx] >= 2u) snw_bank[mx]--;
        }
        for (int x = 0; x < W; x++) {
            for (uint8_t r = 0; r < snw_bank[x]; r++) {
                fb_set(fb, x, (H - 1) - (int)r);
            }
        }
    } break;
    case SHOW_LIGHTHOUSE: {
        s_next_ms = now_ms + 24u;
        // Sweep beam position 0..39 -> 39..0
        if ((s_tick & 1u) == 0u) {
            int np = (int)lh_pos + (int)lh_dir;
            if (np >= W - 1) { np = W - 1; lh_dir = -1; }
            else if (np <= 0) { np = 0; lh_dir = 1; }
            lh_pos = (uint8_t)np;
        }
        // Tower at cols 1..3
        fb_set(fb, 2, 1);
        fb_set(fb, 1, 2); fb_set(fb, 2, 2); fb_set(fb, 3, 2);
        fb_set(fb, 2, 3);
        fb_set(fb, 1, 4); fb_set(fb, 2, 4); fb_set(fb, 3, 4);
        fb_set(fb, 1, 5); fb_set(fb, 2, 5); fb_set(fb, 3, 5);
        fb_set(fb, 1, 6); fb_set(fb, 2, 6); fb_set(fb, 3, 6);

        // Shimmering sea on row 7
        for (int x = 0; x < W; x++) {
            if (((x + (s_tick >> 3)) & 1u) == 0u) fb_set(fb, x, 7);
        }

        // Beam cone emanating from lantern (3,2)
        int bx = (int)lh_pos;
        if (bx > 3) {
            for (int x = 4; x <= bx; x++) {
                fb_set(fb, x, 2);
                if (x > 10 && x >= bx - 8) fb_set(fb, x, 1);
                if (x > 14 && x >= bx - 6) fb_set(fb, x, 3);
            }
        }

        // 5-zone Fresnel intensity falloff (0x00..0x07)
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int mc = m * 8 + 4;
            int d = mc - bx;
            if (d < 0) d = -d;
            int v = 7 - (d / 5);
            if (v < 0) v = 0;
            z[m] = (uint8_t)v;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_METEORS: {
        s_next_ms = now_ms + 16u;
        // 6 dim static/twinkling stars
        for (int i = 0; i < 6; i++) {
            uint8_t ph = (uint8_t)((s_tick >> 2) + met_sph[i]);
            if ((ph & 31u) < 26u) fb_set(fb, met_sx[i], met_sy[i]);
        }
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        if (!met_act) {
            if (met_wait > 0u) met_wait--;
            else {
                met_act = 1u;
                met_x_q8 = (int16_t)((12u + (next_rng() % 28u)) * 256);
                met_y_q8 = 0;
            }
        } else {
            met_x_q8 = (int16_t)(met_x_q8 - 110);
            met_y_q8 = (int16_t)(met_y_q8 + 52);
            int mx = met_x_q8 >> 8;
            int my = met_y_q8 >> 8;
            if (my >= H + 2 || mx < -5) {
                met_act = 0u;
                met_wait = (uint16_t)(120u + (next_rng() % 130u)); // ~2..4 s
            } else {
                for (int t = 0; t < 4; t++) fb_set(fb, mx + t, my - (t >> 1));
                int mod = mx / 8;
                if (mod >= 0 && mod < MAX7219_NUM_MODULES) z[mod] = 0x08u; // brief flare
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_AURORA: {
        s_next_ms = now_ms + 24u;
        uint8_t p1 = (uint8_t)(s_tick >> 2);
        uint8_t p2 = (uint8_t)(s_tick >> 3);
        for (int x = 0; x < W; x++) {
            uint8_t w1 = SINE_32[(x + p1) & 31u];
            uint8_t w2 = SINE_32[((x * 2) + 32 - (p2 & 31u)) & 31u];
            int h = 1 + (int)((w1 + w2) / 3); // 1..5 px
            if (h > 6) h = 6;
            for (int r = 0; r < h; r++) {
                if (((r + (s_tick >> 3)) & 1u) == 0u || r == h - 1) {
                    fb_set(fb, x, (H - 1) - r);
                }
            }
        }
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(1u + (SINE_32[(p2 + (uint8_t)(m * 6)) & 31u] >> 1)); // 0x01..0x04
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_PLASMA: {
        s_next_ms = now_ms + 24u;
        static const uint8_t BAYER2[2][2] = {{4, 14}, {10, 7}};
        uint8_t p = (uint8_t)(s_tick >> 2);
        for (int y = 0; y < H; y++) {
            uint8_t wy = SINE_32[(y * 3 + p) & 31u];
            for (int x = 0; x < W; x++) {
                uint8_t wx = SINE_32[(x * 2 + p) & 31u];
                uint8_t wd = SINE_32[((x + y) + (p >> 1)) & 31u];
                uint8_t val = (uint8_t)(wx + wy + wd); // 0..21
                if (val > BAYER2[y & 1][x & 1]) fb_set(fb, x, y);
            }
        }
        max7219_set_intensity((uint8_t)(2u + (SINE_32[(s_tick >> 5) & 31u] / 3u))); // 0x02..0x04
    } break;
    case SHOW_BOIDS: {
        s_next_ms = now_ms + 16u;
        int32_t cx = 0, cy = 0, avx = 0, avy = 0;
        for (int i = 0; i < BOID_N; i++) {
            cx += bd_x[i]; cy += bd_y[i];
            avx += bd_vx[i]; avy += bd_vy[i];
        }
        cx /= BOID_N; cy /= BOID_N;
        avx /= BOID_N; avy /= BOID_N;

        uint8_t mcnt[MAX7219_NUM_MODULES] = {0};
        for (int i = 0; i < BOID_N; i++) {
            // Lightweight integer cohesion + alignment
            bd_vx[i] = (int16_t)(bd_vx[i] + ((cx - bd_x[i]) >> 8) + ((avx - bd_vx[i]) >> 4));
            bd_vy[i] = (int16_t)(bd_vy[i] + ((cy - bd_y[i]) >> 8) + ((avy - bd_vy[i]) >> 4));
            // Soft wall steering
            if (bd_x[i] < 3 * 256)      bd_vx[i] = (int16_t)(bd_vx[i] + 6);
            if (bd_x[i] > (W - 4) * 256) bd_vx[i] = (int16_t)(bd_vx[i] - 6);
            if (bd_y[i] < 1 * 256)      bd_vy[i] = (int16_t)(bd_vy[i] + 4);
            if (bd_y[i] > (H - 2) * 256) bd_vy[i] = (int16_t)(bd_vy[i] - 4);
            // Clamp speed
            if (bd_vx[i] > 64)  bd_vx[i] = 64;
            if (bd_vx[i] < -64) bd_vx[i] = -64;
            if (bd_vy[i] > 36)  bd_vy[i] = 36;
            if (bd_vy[i] < -36) bd_vy[i] = -36;

            bd_x[i] = (int16_t)(bd_x[i] + bd_vx[i]);
            bd_y[i] = (int16_t)(bd_y[i] + bd_vy[i]);
            int px = bd_x[i] >> 8;
            int py = bd_y[i] >> 8;
            fb_set(fb, px, py);
            int mod = px / 8;
            if (mod >= 0 && mod < MAX7219_NUM_MODULES) mcnt[mod]++;
        }
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            uint8_t v = (uint8_t)(1u + mcnt[m]);
            z[m] = (v > 6u) ? 6u : v;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_SONAR: {
        s_next_ms = now_ms + 24u;
        if ((s_tick & 1u) == 0u) snr_col = (uint8_t)((snr_col + 1u) % W);
        // Sweep vertical line
        for (int y = 0; y < H; y++) fb_set(fb, snr_col, y);
        // Reveal hidden blips that decay over ~2s (~84 ticks at 24ms)
        for (int i = 0; i < 4; i++) {
            if (snr_col == snr_bx[i] && (s_tick & 1u) == 0u) {
                snr_age[i] = 84u;
                s_pending_sfx = AUDIO_CUE_SFX_PING;
            }
            if (snr_age[i] > 0u) {
                snr_age[i]--;
                if (snr_age[i] > 28u || (snr_age[i] & 2u) == 0u) {
                    fb_set(fb, snr_bx[i], snr_by[i]);
                }
            }
        }
        // Trailing phosphor fade behind sweep across modules 0..4 (0x00..0x06)
        int sm = snr_col / 8;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int behind = (sm - m + MAX7219_NUM_MODULES) % MAX7219_NUM_MODULES;
            int v = 6 - behind * 2;
            z[m] = (uint8_t)((v < 0) ? 0 : v);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_LANTERNS: {
        s_next_ms = now_ms + 24u;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int i = 0; i < 5; i++) {
            int sway = (int)SINE_32[((s_tick >> 4) + lnt_ph[i]) & 31u] - 3;
            lnt_x[i] = (int16_t)(lnt_x[i] + sway * 3);
            lnt_y[i] = (int16_t)(lnt_y[i] - lnt_spd[i]);
            if (lnt_y[i] < -(3 * 256)) {
                lnt_y[i]   = (int16_t)((H + 1) * 256);
                lnt_x[i]   = (int16_t)((next_rng() % (W - 2u)) * 256);
                lnt_spd[i] = (uint8_t)(10u + (next_rng() % 10u));
            }
            if (lnt_x[i] < 0) lnt_x[i] = (int16_t)(lnt_x[i] + W * 256);
            if (lnt_x[i] >= W * 256) lnt_x[i] = (int16_t)(lnt_x[i] - W * 256);
            int lx = lnt_x[i] >> 8;
            int ly = lnt_y[i] >> 8;
            for (int r = 0; r < 3; r++) {
                fb_set(fb, lx, ly + r);
                fb_set(fb, (lx + 1) % W, ly + r);
            }
            int mod = lx / 8;
            if (mod >= 0 && mod < MAX7219_NUM_MODULES && z[mod] < 5u) z[mod] = (uint8_t)(z[mod] + 2u);
        }
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) if (z[m] > 5u) z[m] = 5u;
        max7219_set_module_intensities(z);
    } break;
    case SHOW_CANDLE: {
        s_next_ms = now_ms + 32u;
        static const uint8_t CX[5] = {4, 12, 20, 28, 35};
        static const uint8_t CH[5] = {3, 4, 2, 5, 3};
        uint8_t z[MAX7219_NUM_MODULES];
        for (int i = 0; i < 5; i++) {
            int x = CX[i];
            int h = CH[i];
            // Candle body
            for (int r = 0; r < h; r++) fb_set(fb, x, (H - 1) - r);
            // Independent low-freq draft flicker
            if ((s_tick & 3u) == (uint16_t)(i & 3)) {
                cnd_flk[i] = (uint8_t)(1u + (next_rng() % 6u)); // 0x01..0x06
            }
            int fy = (H - 1) - h;
            fb_set(fb, x, fy);
            if (cnd_flk[i] >= 3u) {
                int tilt = (cnd_flk[i] == 6u) ? 1 : (cnd_flk[i] == 3u ? -1 : 0);
                fb_set(fb, x + tilt, fy - 1);
            }
            z[i] = cnd_flk[i];
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_INCENSE: {
        s_next_ms = now_ms + 24u;
        // Glowing ember at bottom center
        fb_set(fb, 19, 7);
        uint8_t p = (uint8_t)(s_tick >> 3);
        for (int y = 6; y >= 0; y--) {
            int rise = 6 - y;
            int sway = (int)SINE_32[(p + (uint8_t)(rise * 3)) & 31u] - 3;
            int spread = (rise >= 4) ? ((sway * 3) / 2) : (sway / 2);
            int sx = 19 + spread;
            fb_set(fb, sx, y);
            if (rise >= 5 && ((s_tick >> 3) + (uint16_t)y) & 1u) {
                fb_set(fb, sx + ((sway >= 0) ? 1 : -1), y);
            }
        }
        uint8_t c = (uint8_t)(2u + (SINE_32[(s_tick >> 5) & 31u] / 3u)); // 0x02..0x04
        uint8_t z[MAX7219_NUM_MODULES] = {1, 2, c, 2, 1};
        max7219_set_module_intensities(z);
    } break;
    case SHOW_CITY: {
        s_next_ms = now_ms + 40u;
        // Slowly toggle a single apartment window
        if ((s_tick % 12u) == 0u) {
            int wx = (int)(next_rng() % W);
            uint8_t bit = (uint8_t)(1u << (next_rng() % 6u));
            cty_win[wx] ^= bit;
        }
        // Draw skyline silhouette & lit windows
        for (int x = 0; x < W; x++) {
            int top = H - (int)cty_h[x];
            fb_set(fb, x, top);
            for (int y = top + 1; y < H; y++) {
                if (cty_win[x] & (1u << (y & 5))) fb_set(fb, x, y);
            }
        }
        // Pulsing red beacon on tallest tower (x=19, y=1)
        if (((s_tick >> 4) & 3u) == 0u) fb_set(fb, 19, 1);
        // Tiny 1-px plane crossing row 0
        cty_px_q8 = (int16_t)(cty_px_q8 + 42);
        if (cty_px_q8 >= W * 256) cty_px_q8 = -(4 * 256);
        int px = cty_px_q8 >> 8;
        if (px >= 0 && px < W && ((s_tick >> 2) & 1u) == 0u) fb_set(fb, px, 0);

        uint8_t z[MAX7219_NUM_MODULES] = {1, 2, 3, 2, 1};
        max7219_set_module_intensities(z);
    } break;
    case SHOW_STORM: {
        s_next_ms = now_ms + 24u;
        // Dark cloud layer on rows 0..1
        for (int x = 0; x < W; x++) {
            if (((x + (s_tick >> 5)) & 3u) != 3u) fb_set(fb, x, 0);
            if (((x + (s_tick >> 4)) & 5u) < 3u) fb_set(fb, x, 1);
        }
        // Sparse rain
        for (int i = 0; i < 6; i++) {
            int rx = (int)((i * 7 + (s_tick >> 4)) % W);
            int ry = (int)(2u + (((s_tick >> 2) + (uint16_t)i * 3u) % 6u));
            fb_set(fb, rx, ry);
        }
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        if (stm_flash > 0u) {
            stm_flash--;
            uint8_t b = 1u;
            if (stm_flash >= 10u)     b = 0x0Eu;
            else if (stm_flash >= 6u) b = 0x07u;
            else if (stm_flash >= 3u) b = 0x03u;
            z[stm_mod] = b;
            // Jagged lightning bolt while flashing brightly
            if (stm_flash >= 6u) {
                int bx = (int)stm_bx;
                for (int y = 2; y < H; y++) {
                    fb_set(fb, bx, y);
                    bx += (((y + stm_flash) & 1u) ? 1 : -1);
                    if (bx < 0) bx = 0;
                    if (bx >= W) bx = W - 1;
                }
            }
        } else {
            if (stm_wait > 0u) stm_wait--;
            else {
                stm_mod   = (uint8_t)(next_rng() % MAX7219_NUM_MODULES);
                stm_bx    = (uint8_t)(stm_mod * 8u + 2u + (next_rng() % 4u));
                stm_flash = 12u;
                stm_wait  = (uint16_t)(210u + (next_rng() % 210u)); // ~5..10 s
                s_pending_sfx = AUDIO_CUE_SFX_THUNDER;
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_TIDE: {
        s_next_ms = now_ms + 24u;
        // 8s meditative wave cycle (~333 ticks at 24ms)
        uint8_t ph = (uint8_t)(((uint32_t)s_tick * 32u) / 333u);
        uint8_t lvl = SINE_32[ph & 31u]; // 0..7
        int reach = 6 + (int)lvl * 4;    // 6..34 cols from left
        if (reach > W) reach = W;
        for (int x = 0; x < reach; x++) {
            int row_off = (SINE_32[(x * 2 + (s_tick >> 3)) & 31u] > 4u) ? 1 : 0;
            fb_set(fb, x, 7 - row_off);
            if (x > reach - 5 && ((x + s_tick) & 1u) == 0u) fb_set(fb, x, 6 - row_off);
        }
        uint8_t z[MAX7219_NUM_MODULES];
        int crest_m = (reach > 0 ? reach - 1 : 0) / 8;
        uint8_t peak = (uint8_t)(1u + (lvl > 4u ? 5u : lvl)); // 0x01..0x06
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int d = m - crest_m;
            if (d < 0) d = -d;
            int v = (int)peak - d * 2;
            z[m] = (uint8_t)((v < 1) ? 1 : v);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_MOON_SEA: {
        s_next_ms = now_ms + 32u;
        // Calm crescent moon high center
        fb_set(fb, 19, 0); fb_set(fb, 20, 0);
        fb_set(fb, 20, 1);
        fb_set(fb, 19, 2); fb_set(fb, 20, 2);
        // Shimmering reflection column on rows 3..7 (widest at bottom)
        uint8_t p = (uint8_t)(s_tick >> 2);
        for (int y = 3; y < H; y++) {
            int half = 1 + (y - 3) * 2; // 1, 3, 5, 7, 9
            int sw = (int)SINE_32[(p + (uint8_t)(y * 5)) & 31u] - 3;
            int cx = 19 + (sw / 2);
            for (int dx = -half; dx <= half; dx++) {
                if ((((uint8_t)(dx + 16) + p + (uint8_t)(y * 3)) & 3u) != 0u) {
                    fb_set(fb, cx + dx, y);
                }
            }
        }
        uint8_t z[MAX7219_NUM_MODULES] = {1, 3, 5, 3, 1};
        max7219_set_module_intensities(z);
    } break;
    case SHOW_DANDELION: {
        s_next_ms = now_ms + 24u;
        // Delicate flower head on module 0 (stem col 3, puff cols 2..4 rows 2..4)
        fb_set(fb, 3, 7); fb_set(fb, 3, 6); fb_set(fb, 3, 5);
        fb_set(fb, 2, 3); fb_set(fb, 3, 3); fb_set(fb, 4, 3);
        fb_set(fb, 3, 2); fb_set(fb, 3, 4);
        if ((s_tick & 32u) == 0u) { fb_set(fb, 2, 2); fb_set(fb, 4, 4); }
        // Periodic gusts launch 6 Q8 seed parachutes
        if (dnd_gust > 0u) dnd_gust--;
        else {
            for (int i = 0; i < 6; i++) {
                if (!dnd_act[i]) {
                    dnd_act[i] = 1u;
                    dnd_x[i]   = 4 * 256;
                    dnd_y[i]   = (int16_t)((2u + (next_rng() % 3u)) * 256);
                    break;
                }
            }
            dnd_gust = (uint16_t)(28u + (next_rng() % 40u));
        }
        uint8_t z[MAX7219_NUM_MODULES] = {3, 2, 1, 1, 1};
        for (int i = 0; i < 6; i++) {
            if (!dnd_act[i]) continue;
            int dy = (int)SINE_32[((s_tick >> 4) + dnd_ph[i]) & 31u] - 3;
            dnd_x[i] = (int16_t)(dnd_x[i] + 22 + (int)(i & 1) * 6);
            dnd_y[i] = (int16_t)(dnd_y[i] + dy * 4);
            int sx = dnd_x[i] >> 8;
            int sy = dnd_y[i] >> 8;
            if (sx >= W) { dnd_act[i] = 0u; continue; }
            if (sy < 0) sy = 0;
            if (sy >= H) sy = H - 1;
            fb_set(fb, sx, sy);
            int mod = sx / 8;
            if (mod >= 0 && mod < MAX7219_NUM_MODULES && z[mod] < 4u) z[mod]++;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_PULSAR: {
        s_next_ms = now_ms + 24u;
        // 8 quiet stars
        for (int i = 0; i < 8; i++) {
            if ((((s_tick >> 3) + (uint16_t)i * 5u) & 15u) < 12u) {
                fb_set(fb, pls_sx[i], pls_sy[i]);
            }
        }
        // Slow drifting probe
        pls_px_q8 = (int16_t)(pls_px_q8 + 14);
        if (pls_px_q8 >= W * 256) {
            pls_px_q8 = 0;
            pls_py = (uint8_t)(1u + (next_rng() % (H - 2u)));
        }
        int px = pls_px_q8 >> 8;
        fb_set(fb, px, pls_py);
        // Beacon pulse on occupied module (0x01..0x06)
        int pm = px / 8;
        uint8_t pulse = (uint8_t)(1u + ((SINE_32[(s_tick >> 2) & 31u] * 5u) / 7u));
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        if (pm >= 0 && pm < MAX7219_NUM_MODULES) z[pm] = pulse;
        max7219_set_module_intensities(z);
    } break;
    case SHOW_EMBERS: {
        s_next_ms = now_ms + 24u;
        // Bed of glowing coals on row 7
        for (int x = 0; x < W; x++) {
            if (((x * 3 + (s_tick >> 4)) & 3u) != 0u) fb_set(fb, x, 7);
        }
        // Spawn up to 10 lifting embers
        if ((s_tick % 7u) == 0u) {
            for (int i = 0; i < 10; i++) {
                if (emb_life[i] == 0u) {
                    emb_x[i]    = (int16_t)((next_rng() % W) * 256);
                    emb_y[i]    = 6 * 256;
                    emb_life[i] = (uint8_t)(24u + (next_rng() % 28u));
                    break;
                }
            }
        }
        for (int i = 0; i < 10; i++) {
            if (emb_life[i] == 0u) continue;
            int swirl = (int)SINE_32[((s_tick >> 3) + emb_ph[i]) & 31u] - 3;
            emb_x[i] = (int16_t)(emb_x[i] + swirl * 6);
            emb_y[i] = (int16_t)(emb_y[i] - 24);
            emb_life[i]--;
            int ex = emb_x[i] >> 8;
            int ey = emb_y[i] >> 8;
            if (ey <= 0) { emb_life[i] = 0u; continue; }
            fb_set(fb, ex, ey);
        }
        uint8_t p = (uint8_t)(s_tick >> 4);
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(1u + (SINE_32[(p + (uint8_t)(m * 7)) & 31u] >> 1)); // 0x01..0x04
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_POND: {
        s_next_ms = now_ms + 24u;
        uint8_t ci = pond_idx;
        uint8_t pi = (uint8_t)(1u - pond_idx);
        // Drop a random raindrop impulse every ~1.2..2.5s
        if (pond_drop_wait > 0u) pond_drop_wait--;
        else {
            int dx = (int)(1u + (next_rng() % (W - 2u)));
            int dy = (int)(1u + (next_rng() % (H - 2u)));
            pond_h[ci][dy][dx] = 240;
            pond_drop_wait = (uint16_t)(50u + (next_rng() % 55u));
            s_pending_sfx = AUDIO_CUE_SFX_PLIP;
        }
        // 2D wave-equation update into pi buffer (no heap, no stack array)
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        int16_t mpeak[MAX7219_NUM_MODULES] = {0};
        for (int y = 0; y < H; y++) {
            int ym = (y > 0) ? y - 1 : 0;
            int yp = (y < H - 1) ? y + 1 : H - 1;
            for (int x = 0; x < W; x++) {
                int xm = (x > 0) ? x - 1 : 0;
                int xp = (x < W - 1) ? x + 1 : W - 1;
                int32_t avg = (int32_t)pond_h[ci][y][xm] + pond_h[ci][y][xp]
                            + (int32_t)pond_h[ci][ym][x] + pond_h[ci][yp][x];
                int32_t nxt = (avg >> 1) - (int32_t)pond_h[pi][y][x];
                nxt -= (nxt >> 4); // gentle damping
                if (nxt > 300) nxt = 300;
                if (nxt < -300) nxt = -300;
                pond_h[pi][y][x] = (int16_t)nxt;
                int16_t mag = (nxt < 0) ? (int16_t)(-nxt) : (int16_t)nxt;
                if (mag > 18) fb_set(fb, x, y);
                int mod = x / 8;
                if (mag > mpeak[mod]) mpeak[mod] = mag;
            }
        }
        pond_idx = pi;
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int v = 1 + (int)(mpeak[m] / 36); // 0x01..0x07
            if (v > 7) v = 7;
            z[m] = (uint8_t)v;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_FOUNTAIN: {
        s_next_ms = now_ms + 16u;
        // Slowly modulate jet power with SINE_32 (approx -28..+28)
        int16_t pwr = (int16_t)((int)SINE_32[(s_tick >> 4) & 31u] * 8 - 28);
        uint8_t mcnt[MAX7219_NUM_MODULES] = {0};

        // Basin water shimmer on row 7
        for (int x = 0; x < W; x++) {
            if (((x + (s_tick >> 3)) & 1u) == 0u) fb_set(fb, x, 7);
        }
        // Nozzle highlight at cols 19..20
        fb_set(fb, 19, 6); fb_set(fb, 20, 6);

        for (int i = 0; i < FNT_N; i++) {
            if (fnt_splash[i] > 0u) {
                fnt_splash[i]--;
                // Show brief 1-px splash at (x, 6) for active droplets, not initial stagger
                if (fnt_vy[i] != 0) {
                    int sx = fnt_x[i] >> 8;
                    if (sx >= 0 && sx < W) {
                        fb_set(fb, sx, 6);
                        mcnt[sx / 8]++;
                    }
                }
                if (fnt_splash[i] == 0u) {
                    fnt_x[i]  = (int16_t)((19 + (int)(next_rng() & 1u)) * 256);
                    fnt_y[i]  = 7 * 256;
                    fnt_vx[i] = (int16_t)((int)(next_rng() % 191u) - 95);          // -95..+95
                    fnt_vy[i] = (int16_t)(-130 - (int)(next_rng() % 61u) - pwr);   // -190..-130 mod pwr
                }
                continue;
            }
            fnt_vy[i] = (int16_t)(fnt_vy[i] + 14);
            fnt_x[i]  = (int16_t)(fnt_x[i] + fnt_vx[i]);
            fnt_y[i]  = (int16_t)(fnt_y[i] + fnt_vy[i]);
            int dx = fnt_x[i] >> 8;
            int dy = fnt_y[i] >> 8;
            if (dy >= 7) {
                fnt_y[i] = 7 * 256;
                fnt_splash[i] = 5u;
                if (dx >= 0 && dx < W) {
                    fb_set(fb, dx, 6);
                    mcnt[dx / 8]++;
                }
            } else if (dx >= 0 && dx < W && dy >= 0) {
                fb_set(fb, dx, dy);
                mcnt[dx / 8]++;
            }
        }

        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int v = 1 + (int)(mcnt[m] / 2) + ((m == 2) ? 1 : 0); // brightest at center
            if (v > 7) v = 7;
            z[m] = (uint8_t)v;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_HIGHWAY: {
        s_next_ms = now_ms + 16u;
        hw_road_q8 = (uint16_t)(hw_road_q8 + 140u);
        hw_lamp_q8 = (uint16_t)(hw_lamp_q8 + 110u);
        hw_bg_q8   = (uint16_t)(hw_bg_q8   + 18u);

        // 4 dim slow-scrolling parallax stars on rows 0..1
        static const uint8_t STX[4] = {3, 14, 25, 34};
        static const uint8_t STY[4] = {0,  1,  0,  1};
        int bg_off = hw_bg_q8 >> 8;
        for (int i = 0; i < 4; i++) {
            int sx = ((int)STX[i] - bg_off) % W;
            if (sx < 0) sx += W;
            fb_set(fb, sx, STY[i]);
        }

        // Dashed road markers on row 7 (3 px on, 5 px off) scrolling right-to-left
        int road_off = hw_road_q8 >> 8;
        for (int x = 0; x < W; x++) {
            if (((x + road_off) & 7) < 3) fb_set(fb, x, 7);
        }

        // Streetlight posts every 18 cols scrolling right-to-left
        uint8_t z[MAX7219_NUM_MODULES] = {1, 3, 3, 1, 1}; // base 0x01, mod 1..2 headlight warmth 0x03
        int lamp_off = (int)((hw_lamp_q8 >> 8) % 18u);
        for (int lx = 18 - lamp_off; lx < W; lx += 18) {
            if (lx >= 0 && lx < W) {
                for (int r = 1; r <= 6; r++) fb_set(fb, lx, r);
                fb_set(fb, lx - 1, 1); // 2-px lamp head
                // Smooth brightness swell up to 0x07 in module with overhead lamp
                int m = lx / 8;
                if (m >= 0 && m < MAX7219_NUM_MODULES) {
                    z[m] = 0x07u;
                    if (m > 0 && z[m - 1] < 0x04u) z[m - 1] = 0x04u;
                    if (m < MAX7219_NUM_MODULES - 1 && z[m + 1] < 0x04u) z[m + 1] = 0x04u;
                }
            }
        }

        // 7x3 car silhouette at cols 7..13, rows 4..6 with subtle 1-px bounce
        int by = ((s_tick & 31u) == 0u) ? -1 : 0;
        for (int c = 9; c <= 11; c++) fb_set(fb, c, 4 + by); // roof
        for (int c = 7; c <= 13; c++) fb_set(fb, c, 5 + by); // body
        fb_set(fb, 8, 6); fb_set(fb, 12, 6);                 // wheels
        // 3-px headlight cone at cols 14..16 row 5
        for (int c = 14; c <= 16; c++) fb_set(fb, c, 5 + by);

        max7219_set_module_intensities(z);
    } break;
    default: {
        s_next_ms = now_ms + 40u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
        for (int i = 0; i < 20; i++) fb_set(fb, (int)(next_rng() % W), (int)(next_rng() % H));
    } break;
    }

    max7219_flush(fb);
}
