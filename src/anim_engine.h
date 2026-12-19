#ifndef ANIM_ENGINE_H
#define ANIM_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#define ANIM_Q16_ONE 65536

typedef enum {
    EASE_LINEAR = 0,
    EASE_IN_OUT_SINE,   // (1 - cos(pi*t)) / 2 — symmetric 8-px digit rolls & breathing
    EASE_OUT_QUAD,      // 1 - (1 - t)^2 — snappy menu swipes & card pushes
    EASE_OUT_BACK,      // 1 + c3*(t-1)^3 + c1*(t-1)^2 — 1-px tactile overshoot settle
    EASE_IN_CUBIC,      // t^3 — magnetic CRT collapse & gravity drop exit
    EASE_OUT_BOUNCE     // Playful damped bounce
} anim_ease_t;

typedef enum {
    ANIM_SPEED_SMOOTH = 0,  // 1.5x duration (default)
    ANIM_SPEED_ZEN,         // 2.3x duration
    ANIM_SPEED_CLASSIC,     // 1.0x duration
    ANIM_SPEED_TURBO        // 0.65x duration
} anim_speed_t;

typedef struct {
    int32_t     from_q16;
    int32_t     to_q16;
    uint32_t    start_ms;
    uint16_t    dur_ms;
    uint16_t    delay_ms;   // Built-in stagger
    anim_ease_t ease;
    bool        active;     // Explicit state — prevents Frame-0 snap bug
} anim_tween_t;

typedef struct {
    int32_t pos_q16;
    int32_t vel_q16;
    int32_t target_q16;
    int32_t stiffness;      // k (e.g. 180)
    int32_t damping;        // c (e.g. 26 critical, 15 bouncy)
    bool    settled;
} anim_spring_t;

void     anim_set_global_speed(anim_speed_t spd);
uint16_t anim_scale_dur(uint16_t base_ms);
uint16_t anim_speed_q8_factor(void);

int32_t  anim_ease_eval(anim_ease_t ease, uint32_t t_q16);

void     anim_tween_start(anim_tween_t *tw, int32_t from_px, int32_t to_px,
                          uint16_t base_dur_ms, uint16_t delay_ms,
                          anim_ease_t ease, uint32_t now_ms);
int32_t  anim_tween_eval_q16(anim_tween_t *tw, uint32_t now_ms);
int32_t  anim_tween_eval_px(anim_tween_t *tw, uint32_t now_ms);

void     anim_spring_init(anim_spring_t *sp, int32_t pos_px, int32_t k, int32_t c);
void     anim_spring_set_target(anim_spring_t *sp, int32_t target_px);
int32_t  anim_spring_step_px(anim_spring_t *sp);

#endif // ANIM_ENGINE_H
