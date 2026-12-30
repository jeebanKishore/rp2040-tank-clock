#ifndef HARDWARE_GPIO_H
#define HARDWARE_GPIO_H
#include <stdint.h>
#include <stdbool.h>
static inline void gpio_put(uint32_t gpio, bool val) { (void)gpio; (void)val; }
#endif
