// ============================================================================
// anim_engine.c — Fixed-point Q16 easing, tweening, and spring physics engine
// ============================================================================
// All arithmetic is integer-only (Q16.16) so it runs smoothly at 120 Hz on the
// RP2040 Cortex-M0+ without an FPU or heap allocation.
// ============================================================================

#include "anim_engine.h"

// 33-entry Q16 LUT for (1 - cos(pi * t)) / 2, t in [0..1]
static const uint16_t SINE_IN_OUT_LUT[33] = {
        0,   157,   628,  1408,  2491,  3867,  5523,  7442,
     9607, 11997, 14587, 17352, 20265, 23297, 26420, 29601,
    32768, 35935, 39116, 42239, 45271, 48184, 50949, 53539,
    55929, 58094, 60013, 61669, 63045, 64128, 64908, 65379,
    65535
};

// Active global animation speed preset (controlled via SETTINGS -> ANIM SPEED)
static anim_speed_t s_global_speed = ANIM_SPEED_SMOOTH;

// Set the global animation speed preset; invalid values fall back to SMOOTH.
void anim_set_global_speed(anim_speed_t spd) {
    if (spd > ANIM_SPEED_TURBO) spd = ANIM_SPEED_SMOOTH; // Clamp unknown IDs
    s_global_speed = spd;
}

// Scale a nominal duration in milliseconds by the active speed preset.
uint16_t anim_scale_dur(uint16_t base_ms) {
    uint32_t pct = 150u;
    switch (s_global_speed) {
        case ANIM_SPEED_SMOOTH:  pct = 150u; break; // Relaxed 1.5x duration
        case ANIM_SPEED_ZEN:     pct = 230u; break; // Ultra-slow 2.3x duration
        case ANIM_SPEED_CLASSIC: pct = 100u; break; // Nominal 1.0x duration
        case ANIM_SPEED_TURBO:   pct = 65u;  break; // Snappy 0.65x duration
    }
    uint32_t scaled = ((uint32_t)base_ms * pct + 50u) / 100u; // Rounded scale
    if (scaled < 16u) scaled = 16u;       // Enforce >= ~2 frames at 120 Hz
    if (scaled > 60000u) scaled = 60000u; // Guard against uint16_t overflow
    return (uint16_t)scaled;
}

// Return a Q8 velocity multiplier (256 = 1.0x) matching the active speed preset.
uint16_t anim_speed_q8_factor(void) {
    switch (s_global_speed) {
        case ANIM_SPEED_SMOOTH:  return 170u; // ~0.66x speed
        case ANIM_SPEED_ZEN:     return 110u; // ~0.43x speed
        case ANIM_SPEED_CLASSIC: return 256u; // 1.00x speed
        case ANIM_SPEED_TURBO:   return 390u; // ~1.52x speed
        default:                 return 170u;
    }
}

// Evaluate an easing curve at normalized Q16 progress t_q16 in [0..65536].
int32_t anim_ease_eval(anim_ease_t ease, uint32_t t_q16) {
    if (t_q16 >= (uint32_t)ANIM_Q16_ONE) return ANIM_Q16_ONE; // Clamp >= 1.0

    switch (ease) {
        case EASE_LINEAR:
            return (int32_t)t_q16;

        case EASE_IN_OUT_SINE: {
            // Linearly interpolate between adjacent entries in the 33-point LUT
            uint32_t idx  = t_q16 >> 11;    // Upper 5 bits select interval 0..31
            uint32_t frac = t_q16 & 0x7FFu; // Lower 11 bits are intra-interval weight
            uint32_t a    = SINE_IN_OUT_LUT[idx];
            uint32_t b    = SINE_IN_OUT_LUT[idx + 1u];
            return (int32_t)(a + (((b - a) * frac) >> 11));
        }

        case EASE_OUT_QUAD: {
            // 1 - (1 - t)^2
            int64_t inv = (int64_t)ANIM_Q16_ONE - (int64_t)t_q16;
            return (int32_t)(ANIM_Q16_ONE - (int32_t)((inv * inv) >> 16));
        }

        case EASE_IN_CUBIC: {
            // t^3
            int64_t t  = (int64_t)t_q16;
            int64_t t2 = (t * t) >> 16;
            return (int32_t)((t2 * t) >> 16);
        }

        case EASE_OUT_BACK: {
            // c1 = 1.70158 (111515 in Q16), c3 = 2.70158 (177051 in Q16)
            // 1 + c3 * (t - 1)^3 + c1 * (t - 1)^2
            int64_t u  = (int64_t)t_q16 - (int64_t)ANIM_Q16_ONE;
            int64_t u2 = (u * u) >> 16;
            int64_t u3 = (u2 * u) >> 16;
            int64_t res = (int64_t)ANIM_Q16_ONE + ((177051LL * u3) >> 16) + ((111515LL * u2) >> 16);
            return (int32_t)res;
        }

        case EASE_OUT_BOUNCE: {
            // Standard 4-segment quadratic bounce in Q16 (n1 = 7.5625, d1 = 2.75)
            uint32_t t = t_q16;
            if (t < 23831u) { // Segment 1: t < 1/2.75
                int64_t x = (int64_t)t;
                return (int32_t)((495616LL * ((x * x) >> 16)) >> 16);
            } else if (t < 47662u) { // Segment 2: t < 2/2.75
                int64_t x = (int64_t)t - 35747LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 49152LL);
            } else if (t < 59578u) { // Segment 3: t < 2.5/2.75
                int64_t x = (int64_t)t - 53620LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 61440LL);
            } else { // Segment 4: final settle
                int64_t x = (int64_t)t - 62557LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 64512LL);
            }
        }

        default:
            return (int32_t)t_q16;
    }
}

// Start a new pixel-space tween from from_px to to_px with optional start delay.
void anim_tween_start(anim_tween_t *tw, int32_t from_px, int32_t to_px,
                      uint16_t base_dur_ms, uint16_t delay_ms,
                      anim_ease_t ease, uint32_t now_ms) {
    tw->from_q16 = from_px * ANIM_Q16_ONE;   // Convert start to Q16
    tw->to_q16   = to_px * ANIM_Q16_ONE;     // Convert target to Q16
    tw->start_ms = now_ms;                   // Record launch timestamp
    tw->dur_ms   = anim_scale_dur(base_dur_ms); // Apply global speed preset
    tw->delay_ms = delay_ms;                 // Stagger delay before motion begins
    tw->ease     = ease;                     // Selected easing curve
    tw->active   = true;                     // Mark tween as running
}

// Evaluate a tween at now_ms and return its interpolated Q16 position.
// Automatically marks tw->active = false once duration completes.
int32_t anim_tween_eval_q16(anim_tween_t *tw, uint32_t now_ms) {
    if (!tw->active) return tw->to_q16;      // Already settled at target
    uint32_t el = now_ms - tw->start_ms;     // Elapsed ms since start
    if (el < tw->delay_ms) return tw->from_q16; // Hold start value during delay
    uint32_t run = el - tw->delay_ms;        // Active elapsed ms
    if (run >= tw->dur_ms || tw->dur_ms == 0) {
        tw->active = false;                  // Mark complete
        return tw->to_q16;                   // Snap cleanly to final target
    }
    uint32_t t_q16 = (uint32_t)(((uint64_t)run * (uint64_t)ANIM_Q16_ONE) / (uint64_t)tw->dur_ms);
    int32_t e = anim_ease_eval(tw->ease, t_q16);
    int64_t span = (int64_t)tw->to_q16 - (int64_t)tw->from_q16;
    return tw->from_q16 + (int32_t)((span * (int64_t)e) >> 16);
}

// Evaluate a tween and round its Q16 result to the nearest integer pixel.
int32_t anim_tween_eval_px(anim_tween_t *tw, uint32_t now_ms) {
    int32_t q = anim_tween_eval_q16(tw, now_ms);
    return (q + 32768) >> 16; // Add 0.5 in Q16 before truncating
}

// Initialize a critically/under-damped spring at rest at pos_px.
void anim_spring_init(anim_spring_t *sp, int32_t pos_px, int32_t k, int32_t c) {
    sp->pos_q16    = pos_px * ANIM_Q16_ONE; // Initial position in Q16
    sp->vel_q16    = 0;                     // Zero initial velocity
    sp->target_q16 = sp->pos_q16;           // Start settled at target
    sp->stiffness  = k;                     // Spring constant k
    sp->damping    = c;                     // Viscous damping coefficient c
    sp->settled    = true;
}

// Assign a new target pixel position to the spring and wake it if changed.
void anim_spring_set_target(anim_spring_t *sp, int32_t target_px) {
    int32_t tgt = target_px * ANIM_Q16_ONE;
    if (tgt != sp->target_q16) {
        sp->target_q16 = tgt;
        sp->settled    = false; // Resume integration on next step
    }
}

// Advance the spring by one fixed 1/120 s step using semi-implicit Euler
// integration, returning the rounded pixel coordinate.
int32_t anim_spring_step_px(anim_spring_t *sp) {
    if (sp->settled) return (sp->pos_q16 + 32768) >> 16;
    // a = -k * (x - target) - c * v, integrated at dt = 1/120 s
    int64_t disp = (int64_t)sp->pos_q16 - (int64_t)sp->target_q16;
    int64_t accel = -((int64_t)sp->stiffness * disp) - ((int64_t)sp->damping * (int64_t)sp->vel_q16);
    sp->vel_q16 += (int32_t)(accel / 120); // Update velocity first (symplectic)
    sp->pos_q16 += sp->vel_q16 / 120;      // Then update position

    // Snap to rest when both position error and velocity are below deadband
    int32_t ad = (sp->pos_q16 >= sp->target_q16) ? (sp->pos_q16 - sp->target_q16) : (sp->target_q16 - sp->pos_q16);
    int32_t av = (sp->vel_q16 >= 0) ? sp->vel_q16 : -sp->vel_q16;
    if (ad < 3277 && av < 6554) { // < 0.05 px and < 0.1 px/s
        sp->pos_q16 = sp->target_q16;
        sp->vel_q16 = 0;
        sp->settled = true;
    }
    return (sp->pos_q16 + 32768) >> 16;
}
