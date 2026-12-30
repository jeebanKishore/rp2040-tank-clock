#ifndef PICO_STDLIB_H
#define PICO_STDLIB_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define PICO_SDK_VERSION_STRING "2.3.1"

typedef uint64_t absolute_time_t;

static inline absolute_time_t get_absolute_time(void) { return 0; }
static inline uint32_t to_ms_since_boot(absolute_time_t t) { return (uint32_t)(t / 1000u); }
static inline absolute_time_t delayed_by_us(absolute_time_t t, uint64_t us) { return t + us; }
static inline int64_t absolute_time_diff_us(absolute_time_t from, absolute_time_t to) { return (int64_t)(to - from); }
static inline void sleep_until(absolute_time_t target) { (void)target; }
static inline void sleep_ms(uint32_t ms) { (void)ms; }

#endif
