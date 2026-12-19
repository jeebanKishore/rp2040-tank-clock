#include "anim_engine.h"

// 33-entry Q16 LUT for (1 - cos(pi * t)) / 2, t in [0..1]
static const uint16_t SINE_IN_OUT_LUT[33] = {
        0,   157,   628,  1408,  2491,  3867,  5523,  7442,
     9607, 11997, 14587, 17352, 20265, 23297, 26420, 29601,
    32768, 35935, 39116, 42239, 45271, 48184, 50949, 53539,
    55929, 58094, 60013, 61669, 63045, 64128, 64908, 65379,
    65535
};

static anim_speed_t s_global_speed = ANIM_SPEED_SMOOTH;

void anim_set_global_speed(anim_speed_t spd) {
    if (spd > ANIM_SPEED_TURBO) spd = ANIM_SPEED_SMOOTH;
    s_global_speed = spd;
}

uint16_t anim_scale_dur(uint16_t base_ms) {
    uint32_t pct = 150u;
    switch (s_global_speed) {
        case ANIM_SPEED_SMOOTH:  pct = 150u; break;
        case ANIM_SPEED_ZEN:     pct = 230u; break;
        case ANIM_SPEED_CLASSIC: pct = 100u; break;
        case ANIM_SPEED_TURBO:   pct = 65u;  break;
    }
    uint32_t scaled = ((uint32_t)base_ms * pct + 50u) / 100u;
    if (scaled < 16u) scaled = 16u;
    if (scaled > 60000u) scaled = 60000u;
    return (uint16_t)scaled;
}

uint16_t anim_speed_q8_factor(void) {
    switch (s_global_speed) {
        case ANIM_SPEED_SMOOTH:  return 170u;
        case ANIM_SPEED_ZEN:     return 110u;
        case ANIM_SPEED_CLASSIC: return 256u;
        case ANIM_SPEED_TURBO:   return 390u;
        default:                 return 170u;
    }
}

int32_t anim_ease_eval(anim_ease_t ease, uint32_t t_q16) {
    if (t_q16 >= (uint32_t)ANIM_Q16_ONE) return ANIM_Q16_ONE;

    switch (ease) {
        case EASE_LINEAR:
            return (int32_t)t_q16;

        case EASE_IN_OUT_SINE: {
            uint32_t idx  = t_q16 >> 11; // 0..31
            uint32_t frac = t_q16 & 0x7FFu;
            uint32_t a    = SINE_IN_OUT_LUT[idx];
            uint32_t b    = SINE_IN_OUT_LUT[idx + 1u];
            return (int32_t)(a + (((b - a) * frac) >> 11));
        }

        case EASE_OUT_QUAD: {
            int64_t inv = (int64_t)ANIM_Q16_ONE - (int64_t)t_q16;
            return (int32_t)(ANIM_Q16_ONE - (int32_t)((inv * inv) >> 16));
        }

        case EASE_IN_CUBIC: {
            int64_t t  = (int64_t)t_q16;
            int64_t t2 = (t * t) >> 16;
            return (int32_t)((t2 * t) >> 16);
        }

        case EASE_OUT_BACK: {
            // c1 = 1.70158 (111515 in Q16), c3 = 2.70158 (177051 in Q16)
            int64_t u  = (int64_t)t_q16 - (int64_t)ANIM_Q16_ONE;
            int64_t u2 = (u * u) >> 16;
            int64_t u3 = (u2 * u) >> 16;
            int64_t res = (int64_t)ANIM_Q16_ONE + ((177051LL * u3) >> 16) + ((111515LL * u2) >> 16);
            return (int32_t)res;
        }

        case EASE_OUT_BOUNCE: {
            // Standard 4-segment quadratic bounce in Q16
            // n1 = 7.5625, d1 = 2.75
            uint32_t t = t_q16;
            if (t < 23831u) { // 1/2.75
                int64_t x = (int64_t)t;
                return (int32_t)((495616LL * ((x * x) >> 16)) >> 16);
            } else if (t < 47662u) { // 2/2.75
                int64_t x = (int64_t)t - 35747LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 49152LL);
            } else if (t < 59578u) { // 2.5/2.75
                int64_t x = (int64_t)t - 53620LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 61440LL);
            } else {
                int64_t x = (int64_t)t - 62557LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 64512LL);
            }
        }

        default:
            return (int32_t)t_q16;
    }
}

void anim_tween_start(anim_tween_t *tw, int32_t from_px, int32_t to_px,
                      uint16_t base_dur_ms, uint16_t delay_ms,
                      anim_ease_t ease, uint32_t now_ms) {
    tw->from_q16 = from_px * ANIM_Q16_ONE;
    tw->to_q16   = to_px * ANIM_Q16_ONE;
    tw->start_ms = now_ms;
    tw->dur_ms   = anim_scale_dur(base_dur_ms);
    tw->delay_ms = delay_ms;
    tw->ease     = ease;
    tw->active   = true;
}

int32_t anim_tween_eval_q16(anim_tween_t *tw, uint32_t now_ms) {
    if (!tw->active) return tw->to_q16;
    uint32_t el = now_ms - tw->start_ms;
    if (el < tw->delay_ms) return tw->from_q16;
    uint32_t run = el - tw->delay_ms;
    if (run >= tw->dur_ms || tw->dur_ms == 0) {
        tw->active = false;
        return tw->to_q16;
    }
    uint32_t t_q16 = (uint32_t)(((uint64_t)run * (uint64_t)ANIM_Q16_ONE) / (uint64_t)tw->dur_ms);
    int32_t e = anim_ease_eval(tw->ease, t_q16);
    int64_t span = (int64_t)tw->to_q16 - (int64_t)tw->from_q16;
    return tw->from_q16 + (int32_t)((span * (int64_t)e) >> 16);
}

int32_t anim_tween_eval_px(anim_tween_t *tw, uint32_t now_ms) {
    int32_t q = anim_tween_eval_q16(tw, now_ms);
    return (q + 32768) >> 16;
}

void anim_spring_init(anim_spring_t *sp, int32_t pos_px, int32_t k, int32_t c) {
    sp->pos_q16    = pos_px * ANIM_Q16_ONE;
    sp->vel_q16    = 0;
    sp->target_q16 = sp->pos_q16;
    sp->stiffness  = k;
    sp->damping    = c;
    sp->settled    = true;
}

void anim_spring_set_target(anim_spring_t *sp, int32_t target_px) {
    int32_t tgt = target_px * ANIM_Q16_ONE;
    if (tgt != sp->target_q16) {
        sp->target_q16 = tgt;
        sp->settled    = false;
    }
}

int32_t anim_spring_step_px(anim_spring_t *sp) {
    if (sp->settled) return (sp->pos_q16 + 32768) >> 16;
    // Fixed dt = 1/120 s (semi-implicit Euler)
    int64_t disp = (int64_t)sp->pos_q16 - (int64_t)sp->target_q16;
    int64_t accel = -((int64_t)sp->stiffness * disp) - ((int64_t)sp->damping * (int64_t)sp->vel_q16);
    sp->vel_q16 += (int32_t)(accel / 120);
    sp->pos_q16 += sp->vel_q16 / 120;

    int32_t ad = (sp->pos_q16 >= sp->target_q16) ? (sp->pos_q16 - sp->target_q16) : (sp->target_q16 - sp->pos_q16);
    int32_t av = (sp->vel_q16 >= 0) ? sp->vel_q16 : -sp->vel_q16;
    if (ad < 3277 && av < 6554) { // < 0.05 px and < 0.1 px/s
        sp->pos_q16 = sp->target_q16;
        sp->vel_q16 = 0;
        sp->settled = true;
    }
    return (sp->pos_q16 + 32768) >> 16;
}
