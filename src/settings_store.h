#ifndef SETTINGS_STORE_H
#define SETTINGS_STORE_H

#include "shared_state.h"
#include <stdbool.h>

void settings_load_defaults(clock_settings_t *out);
bool settings_load_eeprom(clock_settings_t *out);
bool settings_save_eeprom(const clock_settings_t *in);

void settings_load_ext_defaults(ext_settings_t *out);
bool settings_load_ext(ext_settings_t *out);
bool settings_save_ext(const ext_settings_t *in);

uint16_t days_since_2000(uint8_t y00_99, uint8_t m, uint8_t d);

#endif // SETTINGS_STORE_H
