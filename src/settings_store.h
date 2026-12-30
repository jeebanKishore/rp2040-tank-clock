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

typedef struct {
    uint16_t last_outage_min;
    uint16_t cum_bat_min;
    uint32_t last_sync_epoch_s;
} telemetry_store_t;

bool telemetry_load(telemetry_store_t *out);
bool telemetry_save(const telemetry_store_t *in);

#define MAX_SPECIAL_EVENTS 8u

typedef struct {
    uint8_t month;      // 1..12 (0 = empty slot)
    uint8_t day;        // 1..31
    uint8_t show_id;    // ambient show index
    char    label[16];  // NUL-terminated label
} special_event_t;

bool event_load(uint8_t idx, special_event_t *out);
bool event_save(uint8_t idx, const special_event_t *in);
bool event_delete(uint8_t idx);

bool settings_load_scores(game_scores_t *out);
bool settings_save_scores(const game_scores_t *in);

void settings_load_pet_defaults(pet_state_t *out, uint32_t now_epoch_s);
bool settings_load_pet(pet_state_t *out, uint32_t now_epoch_s);
bool settings_save_pet(const pet_state_t *in);

#endif // SETTINGS_STORE_H
