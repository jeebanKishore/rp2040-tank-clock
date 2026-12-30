#ifndef UI_ENGINE_H
#define UI_ENGINE_H

#include "shared_state.h"
#include "hardware/sync.h"

void ui_engine_init_ctx(shared_state_t *shared, spin_lock_t *lock);
bool ui_engine_step_once(shared_state_t *shared, spin_lock_t *lock, uint32_t now_ms);
void ui_engine_run(shared_state_t *shared, spin_lock_t *lock);

#endif // UI_ENGINE_H
