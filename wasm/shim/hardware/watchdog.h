#ifndef HARDWARE_WATCHDOG_H
#define HARDWARE_WATCHDOG_H
#include <stdint.h>
#include <stdbool.h>
static inline void watchdog_reboot(uint32_t pc, uint32_t sp, uint32_t delay_ms) {
    (void)pc; (void)sp; (void)delay_ms;
}
#endif
