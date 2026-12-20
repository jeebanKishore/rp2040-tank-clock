#ifndef KEYPAD_ADC_H
#define KEYPAD_ADC_H

#include <stdint.h>

typedef enum {
    KEY1_IDLE = 0,
    KEY1_MENU,   // raw ~26-32
    KEY1_AUTO,   // raw ~572-619
    KEY1_DOWN    // raw ~1298-1387
} key1_id_t;

typedef enum {
    KEY2_IDLE = 0,
    KEY2_POWER,  // raw ~24-29
    KEY2_UP,     // raw ~569-618
    KEY2_INPUT   // raw ~1291-1377
} key2_id_t;

void keypad_adc_init(void);
uint16_t keypad_adc_read_raw(uint8_t adc_ch);
int16_t keypad_adc_read_mcu_temp_q2(void);
key1_id_t keypad_decode_key1(uint16_t raw, key1_id_t prev);
key2_id_t keypad_decode_key2(uint16_t raw, key2_id_t prev);
const char *keypad_key1_name(key1_id_t k);
const char *keypad_key2_name(key2_id_t k);

#endif // KEYPAD_ADC_H
