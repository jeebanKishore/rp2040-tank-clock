#ifndef PET_ENGINE_H
#define PET_ENGINE_H

#include "shared_state.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PET_ACT_NONE = 0,
    PET_ACT_FEED,
    PET_ACT_PLAY,
    PET_ACT_CLEAN,
    PET_ACT_MED_PET,
    PET_ACT_LIGHTS
} pet_action_t;

// Called by Core 0 at boot and every minute to update RTC-driven decay & evolution.
// Returns true if pet state changed.
bool pet_apply_rtc_decay(pet_state_t *pet, uint32_t now_epoch_s, uint8_t hour);

// Initialize Core 1 diorama state when entering VIEW_PET.
void pet_ui_enter(const pet_state_t *pet, uint32_t now_ms);

// Trigger the 2.5 s Status HUD overlay (called when any button is held 2 s).
void pet_ui_show_status(uint32_t now_ms);

// Render & step one frame of VIEW_PET on Core 1.
// Returns true if Core 1 should emit *out_cue or save *pet (*out_dirty = true).
void pet_ui_step(pet_state_t *pet, pet_action_t act, uint32_t now_ms,
                 uint32_t rtc_epoch_s, bool *out_dirty, audio_cue_t *out_cue);

// Returns true if the pet needs attention (for subtle clock-corner indicator).
static inline bool pet_needs_attention(const pet_state_t *pet) {
    return (pet->hunger < 25u) || (pet->poop_count > 0u) || ((pet->flags & PET_FLAG_SICK) != 0u);
}

#endif // PET_ENGINE_H
