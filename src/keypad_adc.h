#ifndef KEYPAD_ADC_H
#define KEYPAD_ADC_H

#include <stdint.h>

typedef enum {
    KEY1_IDLE = 0,
    KEY1_MENU,
    KEY1_DOWN,
    KEY1_UP
} key1_id_t;

typedef enum {
    KEY2_IDLE = 0,
    KEY2_POWER,
    KEY2_AUTO,
    KEY2_ENTER
} key2_id_t;

void keypad_adc_init(void);
uint16_t keypad_adc_read_raw(uint8_t adc_ch);
key1_id_t keypad_decode_key1(uint16_t raw);
key2_id_t keypad_decode_key2(uint16_t raw);
const char *keypad_key1_name(key1_id_t k);
const char *keypad_key2_name(key2_id_t k);

#endif // KEYPAD_ADC_H
