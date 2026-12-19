#include "keypad_adc.h"
#include "config.h"
#include "hardware/adc.h"

void keypad_adc_init(void) {
    adc_init();
    adc_gpio_init(PIN_KEY1_ADC);
    adc_gpio_init(PIN_KEY2_ADC);
}

uint16_t keypad_adc_read_raw(uint8_t adc_ch) {
    adc_select_input(adc_ch);
    (void)adc_read();

    uint32_t sum = 0;
    for (int i = 0; i < ADC_AVG_SAMPLES; i++) {
        sum += adc_read();
    }
    return (uint16_t)(sum / ADC_AVG_SAMPLES);
}

key1_id_t keypad_decode_key1(uint16_t raw, key1_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY1_MENU;
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY1_AUTO;
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY1_DOWN;
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY1_IDLE;
    return prev;
}

key2_id_t keypad_decode_key2(uint16_t raw, key2_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY2_POWER;
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY2_UP;
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY2_INPUT;
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY2_IDLE;
    return prev;
}

const char *keypad_key1_name(key1_id_t k) {
    switch (k) {
        case KEY1_MENU: return "MENU";
        case KEY1_AUTO: return "AUTO";
        case KEY1_DOWN: return "DOWN";
        default:        return "IDLE";
    }
}

const char *keypad_key2_name(key2_id_t k) {
    switch (k) {
        case KEY2_POWER: return "POWER";
        case KEY2_UP:    return "UP";
        case KEY2_INPUT: return "INPUT";
        default:         return "IDLE";
    }
}
