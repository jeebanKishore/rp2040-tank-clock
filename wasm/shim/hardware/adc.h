#ifndef HARDWARE_ADC_H
#define HARDWARE_ADC_H
#include <stdint.h>
#include <stdbool.h>
static inline void adc_init(void) {}
static inline void adc_gpio_init(uint32_t gpio) { (void)gpio; }
static inline void adc_select_input(uint32_t ch) { (void)ch; }
static inline uint16_t adc_read(void) { return 4095u; }
static inline void adc_set_temp_sensor_enabled(bool e) { (void)e; }
#endif
