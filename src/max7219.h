#ifndef MAX7219_H
#define MAX7219_H

#include <stdint.h>
#include "config.h"

void max7219_init(uint8_t intensity);
void max7219_set_intensity(uint8_t intensity);
void max7219_set_module_intensities(const uint8_t levels[MAX7219_NUM_MODULES]);
void max7219_set_intensity_cap(uint8_t cap);
void max7219_set_shutdown(bool sleep);
void max7219_refresh_registers(uint8_t intensity, bool sleep);
void max7219_refresh_registers_per_mod(const uint8_t levels[MAX7219_NUM_MODULES], bool sleep);
void max7219_invalidate_cache(void);
void max7219_clear(void);
void max7219_flush(const uint8_t fb[MAX7219_NUM_MODULES][8]);
void max7219_show_module_indices(void);
void max7219_show_walking_pixel(uint8_t step);
void max7219_draw_text(const char *text);
void max7219_scroll_text_step(const char *text, int x_off);

#endif // MAX7219_H
