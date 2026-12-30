// ============================================================================
// pet_engine.c — Desk-friendly 40x8 Tamagotchi Virtual Pet
// ============================================================================
#include "pet_engine.h"
#include "config.h"
#include "max7219.h"
#include <stdio.h>
#include <string.h>

static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < 40 && y >= 0 && y < 8) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

// 5x5 Baby, 6x6 Teen, 7x7 Adult (3 species) sprites (row-major, MSB = leftmost)
static const uint8_t SPR_EGG[2][5] = {
    {0x04, 0x0E, 0x1F, 0x1F, 0x0E},
    {0x04, 0x0E, 0x1B, 0x1F, 0x0E}
};
static const uint8_t SPR_BABY[2][5] = {
    {0x0E, 0x15, 0x1F, 0x11, 0x0E},
    {0x0E, 0x1B, 0x1F, 0x0E, 0x0A}
};
static const uint8_t SPR_TEEN[2][6] = {
    {0x12, 0x3F, 0x2D, 0x3F, 0x1E, 0x12},
    {0x24, 0x3F, 0x2D, 0x3F, 0x1E, 0x0C}
};
static const uint8_t SPR_ADULT[3][2][7] = {
    // 0: Care Star-Bear (top care)
    {{0x42, 0x7E, 0x5A, 0x7E, 0x3C, 0x7E, 0x24},
     {0x42, 0x7E, 0x66, 0x7E, 0x3C, 0x7E, 0x42}},
    // 1: Desk Cat (normal care)
    {{0x42, 0x66, 0x7E, 0x5A, 0x7E, 0x3C, 0x24},
     {0x42, 0x66, 0x7E, 0x66, 0x7E, 0x3C, 0x42}},
    // 2: Cozy Sloth (low care)
    {{0x3C, 0x7E, 0x5A, 0x7E, 0x7E, 0x3C, 0x24},
     {0x3C, 0x7E, 0x42, 0x7E, 0x7E, 0x3C, 0x18}}
};

static int8_t   s_x = 18;
static int8_t   s_dir = 1;
static uint32_t s_next_move_ms = 0;
static uint32_t s_feed_until_ms = 0;
static uint32_t s_wipe_start_ms = 0;
static uint32_t s_heart_until_ms = 0;
static uint32_t s_status_until_ms = 0;
static bool     s_play_active = false;
static uint32_t s_play_end_ms = 0;
static uint32_t s_play_tick_ms = 0;
static int8_t   s_play_px = 18;
static int8_t   s_treat_x = 20, s_treat_y = 0;
static uint32_t s_rng = 0x5A5A1234u;

static uint32_t pet_rng(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

bool pet_apply_rtc_decay(pet_state_t *pet, uint32_t now_epoch_s, uint8_t hour) {
    if (!pet || now_epoch_s == 0u) return false;
    bool changed = false;
    if (pet->birth_epoch_s == 0u || pet->birth_epoch_s > now_epoch_s) {
        pet->birth_epoch_s = now_epoch_s;
        pet->last_update_s = now_epoch_s;
        changed = true;
    }

    uint32_t age_s = now_epoch_s - pet->birth_epoch_s;
    uint8_t target_stage = 0;
    if (age_s >= 3u * 86400u)      target_stage = 3;
    else if (age_s >= 86400u)      target_stage = 2;
    else if (age_s >= 600u)        target_stage = 1;

    if (target_stage > pet->stage) {
        pet->stage = target_stage;
        if (target_stage == 3u) {
            if (pet->hunger >= 60u && pet->happiness >= 60u) pet->species = 0;
            else if (pet->hunger >= 30u && pet->happiness >= 30u) pet->species = 1;
            else pet->species = 2;
        }
        changed = true;
    }

    if (now_epoch_s > pet->last_update_s) {
        uint32_t el_min = (now_epoch_s - pet->last_update_s) / 60u;
        if (el_min >= 10u && pet->stage > 0u) {
            bool night_sleep = (hour >= 23u || hour < 6u) || ((pet->flags & PET_FLAG_SLEEP) != 0u);
            uint32_t h_drop = el_min / (night_sleep ? 25u : 12u);
            uint32_t j_drop = el_min / ((pet->poop_count > 0u) ? 8u : 16u);
            if (h_drop > 0u) {
                pet->hunger = (pet->hunger > h_drop) ? (uint8_t)(pet->hunger - h_drop) : 0u;
                changed = true;
            }
            if (j_drop > 0u) {
                pet->happiness = (pet->happiness > j_drop) ? (uint8_t)(pet->happiness - j_drop) : 0u;
                changed = true;
            }
            uint32_t new_poops = el_min / 180u;
            if (new_poops > 0u && !night_sleep) {
                uint8_t np = (uint8_t)(pet->poop_count + new_poops);
                if (np > 3u) np = 3u;
                if (np != pet->poop_count) { pet->poop_count = np; changed = true; }
            }
            if (pet->hunger < 15u && pet->poop_count >= 2u && !(pet->flags & PET_FLAG_SICK)) {
                pet->flags |= PET_FLAG_SICK;
                changed = true;
            }
            pet->last_update_s += el_min * 60u;
        }
    }
    return changed;
}

void pet_ui_enter(const pet_state_t *pet, uint32_t now_ms) {
    (void)pet;
    s_x = 18; s_dir = 1;
    s_next_move_ms = now_ms + 300u;
    s_feed_until_ms = 0;
    s_wipe_start_ms = 0;
    s_heart_until_ms = 0;
    s_status_until_ms = 0;
    s_play_active = false;
    s_rng = now_ms ^ 0xA55Au;
}

void pet_ui_show_status(uint32_t now_ms) {
    s_status_until_ms = now_ms + 2500u;
}

static void draw_sprite(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0,
                        const uint8_t *rows, int w, int h) {
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            if (rows[r] & (uint8_t)(1u << (w - 1 - c))) {
                fb_set(fb, x0 + c, y0 + r);
            }
        }
    }
}

void pet_ui_step(pet_state_t *pet, pet_action_t act, uint32_t now_ms,
                 uint32_t rtc_epoch_s, bool *out_dirty, audio_cue_t *out_cue) {
    *out_dirty = false;
    *out_cue = AUDIO_CUE_NONE;

    if (s_play_active) {
        if (act == PET_ACT_FEED || act == PET_ACT_CLEAN) { if (s_play_px > 2) s_play_px -= 3; }
        else if (act == PET_ACT_PLAY || act == PET_ACT_MED_PET) { if (s_play_px < 35) s_play_px += 3; }

        if ((int32_t)(now_ms - s_play_tick_ms) >= 0) {
            s_play_tick_ms = now_ms + 110u;
            s_treat_y++;
            if (s_treat_y >= 6) {
                if (s_treat_x >= s_play_px - 1 && s_treat_x <= s_play_px + 3) {
                    pet->happiness = (pet->happiness + 12u > 100u) ? 100u : (uint8_t)(pet->happiness + 12u);
                    *out_dirty = true;
                    *out_cue = AUDIO_CUE_TICK;
                }
                s_treat_y = 0;
                s_treat_x = (int8_t)(3 + (pet_rng() % 34u));
            }
        }
        if ((int32_t)(now_ms - s_play_end_ms) >= 0) {
            s_play_active = false;
            *out_cue = AUDIO_CUE_CONFIRM;
        } else {
            uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
            for (int c = 0; c < 3; c++) fb_set(fb, s_play_px + c, 7);
            fb_set(fb, s_treat_x, s_treat_y);
            fb_set(fb, s_treat_x + 1, s_treat_y);
            max7219_flush(fb);
            return;
        }
    }

    // Handle 6-button actions
    if (act == PET_ACT_FEED && pet->stage > 0u) {
        s_feed_until_ms = now_ms + 1800u;
        pet->flags &= (uint8_t)~PET_FLAG_SLEEP;
        pet->hunger = (pet->hunger + 25u > 100u) ? 100u : (uint8_t)(pet->hunger + 25u);
        *out_dirty = true;
        *out_cue = AUDIO_CUE_CONFIRM;
    } else if (act == PET_ACT_PLAY && pet->stage > 0u) {
        s_play_active = true;
        s_play_end_ms = now_ms + 12000u;
        s_play_tick_ms = now_ms + 110u;
        s_play_px = 18;
        s_treat_x = 20; s_treat_y = 0;
        pet->flags &= (uint8_t)~PET_FLAG_SLEEP;
        *out_cue = AUDIO_CUE_TICK;
        return;
    } else if (act == PET_ACT_CLEAN) {
        s_wipe_start_ms = now_ms;
        if (pet->poop_count > 0u) {
            pet->poop_count = 0;
            pet->happiness = (pet->happiness + 8u > 100u) ? 100u : (uint8_t)(pet->happiness + 8u);
            *out_dirty = true;
        }
        *out_cue = AUDIO_CUE_SFX_PLIP;
    } else if (act == PET_ACT_MED_PET) {
        if (pet->flags & PET_FLAG_SICK) {
            pet->flags &= (uint8_t)~PET_FLAG_SICK;
            *out_dirty = true;
            *out_cue = AUDIO_CUE_CONFIRM;
        } else {
            s_heart_until_ms = now_ms + 1400u;
            pet->happiness = (pet->happiness + 10u > 100u) ? 100u : (uint8_t)(pet->happiness + 10u);
            *out_dirty = true;
            *out_cue = AUDIO_CUE_SFX_HEART;
        }
    } else if (act == PET_ACT_LIGHTS) {
        pet->flags ^= (PET_FLAG_LIGHTS_OFF | PET_FLAG_SLEEP);
        *out_dirty = true;
        *out_cue = AUDIO_CUE_TICK;
    }

    // Status HUD overlay (2.5 s when any button held 2 s)
    if (s_status_until_ms != 0u && (int32_t)(s_status_until_ms - now_ms) > 0) {
        uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
        // Top half: H bar (x=0..18) & J bar (x=21..39), Bottom half: Age Dxx
        int h_lit = (int)((pet->hunger * 18u) / 100u);
        int j_lit = (int)((pet->happiness * 18u) / 100u);
        for (int i = 0; i < h_lit; i++) { fb_set(fb, 1 + i, 1); fb_set(fb, 1 + i, 2); }
        for (int i = 0; i < j_lit; i++) { fb_set(fb, 21 + i, 1); fb_set(fb, 21 + i, 2); }
        fb_set(fb, 0, 0); fb_set(fb, 0, 3); fb_set(fb, 19, 0); fb_set(fb, 19, 3);
        fb_set(fb, 20, 0); fb_set(fb, 20, 3); fb_set(fb, 39, 0); fb_set(fb, 39, 3);
        uint32_t days = (rtc_epoch_s > pet->birth_epoch_s) ? ((rtc_epoch_s - pet->birth_epoch_s) / 86400u) : 0u;
        int d_bar = (days > 38u) ? 38 : (int)days;
        for (int i = 0; i <= d_bar; i++) fb_set(fb, i, 6);
        max7219_flush(fb);
        return;
    }
    s_status_until_ms = 0u;

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    // Clean water-wave wipe animation
    if (s_wipe_start_ms != 0u) {
        uint32_t el = now_ms - s_wipe_start_ms;
        if (el < 520u) {
            int wx = (int)((el * 40u) / 520u);
            for (int y = 0; y < 8; y++) {
                fb_set(fb, wx, y);
                fb_set(fb, wx - 1, y);
            }
            max7219_flush(fb);
            return;
        }
        s_wipe_start_ms = 0u;
    }

    // Pet movement (sulks in right corner if neglected; walks to bowl when fed)
    bool neglected = (pet->hunger < 15u || pet->happiness < 15u);
    bool sleeping = ((pet->flags & PET_FLAG_SLEEP) != 0u);
    if (s_feed_until_ms != 0u && (int32_t)(s_feed_until_ms - now_ms) > 0) {
        if (s_x > 8 && (int32_t)(now_ms - s_next_move_ms) >= 0) {
            s_next_move_ms = now_ms + 90u;
            s_x--;
        }
        // 3x3 snack bowl at x=3..5, y=5..7
        if (((now_ms / 180u) & 1u) == 0 || s_x > 9) {
            fb_set(fb, 4, 5);
            fb_set(fb, 3, 6); fb_set(fb, 4, 6); fb_set(fb, 5, 6);
            fb_set(fb, 3, 7); fb_set(fb, 4, 7); fb_set(fb, 5, 7);
        }
    } else {
        s_feed_until_ms = 0u;
        if (!sleeping && !neglected && pet->stage > 0u && (int32_t)(now_ms - s_next_move_ms) >= 0) {
            s_next_move_ms = now_ms + 260u;
            s_x += s_dir;
            if (s_x >= 30) s_dir = -1;
            else if (s_x <= 5) s_dir = 1;
        } else if (neglected) {
            s_x = 31;
        }
    }

    // Draw pet sprite by stage
    uint8_t fr = (uint8_t)((now_ms / 380u) & 1u);
    if (pet->stage == 0u) {
        int wobble = ((now_ms / 500u) & 1u) ? 1 : 0;
        draw_sprite(fb, 17 + wobble, 3, SPR_EGG[fr], 5, 5);
    } else if (pet->stage == 1u) {
        draw_sprite(fb, s_x, 3 - (sleeping ? 0 : (int)fr), SPR_BABY[fr], 5, 5);
    } else if (pet->stage == 2u) {
        draw_sprite(fb, s_x, 2 - (sleeping ? 0 : (int)fr), SPR_TEEN[fr], 6, 6);
    } else {
        draw_sprite(fb, s_x, 1, SPR_ADULT[pet->species % 3u][fr], 7, 7);
    }

    // Sleep zZz indicator
    if (sleeping) {
        uint8_t zp = (uint8_t)((now_ms / 450u) % 3u);
        fb_set(fb, s_x + 7, 2 - zp);
        fb_set(fb, s_x + 8, 2 - zp);
    }

    // Floor messes (3x3 piles at x=34, 30, 26)
    for (uint8_t p = 0; p < pet->poop_count && p < 3u; p++) {
        int px = 35 - (int)p * 4;
        fb_set(fb, px + 1, 5);
        fb_set(fb, px, 6); fb_set(fb, px + 1, 6); fb_set(fb, px + 2, 6);
        fb_set(fb, px, 7); fb_set(fb, px + 1, 7); fb_set(fb, px + 2, 7);
    }

    // Sick indicator (blinking cross on left)
    if ((pet->flags & PET_FLAG_SICK) && (((now_ms / 300u) & 1u) == 0)) {
        fb_set(fb, 1, 1); fb_set(fb, 0, 2); fb_set(fb, 1, 2); fb_set(fb, 2, 2); fb_set(fb, 1, 3);
    }

    // Floating heart on Pet action
    if (s_heart_until_ms != 0u && (int32_t)(s_heart_until_ms - now_ms) > 0) {
        int hy = 1 - (int)(((now_ms / 220u) & 1u));
        fb_set(fb, s_x + 2, hy); fb_set(fb, s_x + 4, hy);
        fb_set(fb, s_x + 2, hy + 1); fb_set(fb, s_x + 3, hy + 1); fb_set(fb, s_x + 4, hy + 1);
        fb_set(fb, s_x + 3, hy + 2);
    } else {
        s_heart_until_ms = 0u;
    }

    max7219_flush(fb);
}
