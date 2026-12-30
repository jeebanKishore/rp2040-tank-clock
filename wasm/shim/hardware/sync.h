#ifndef HARDWARE_SYNC_H
#define HARDWARE_SYNC_H

#include <stdint.h>

typedef uint32_t spin_lock_t;

static inline uint32_t spin_lock_blocking(spin_lock_t *lock) { (void)lock; return 0; }
static inline void spin_unlock(spin_lock_t *lock, uint32_t saved_irq) { (void)lock; (void)saved_irq; }

#endif
