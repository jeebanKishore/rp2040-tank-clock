#include "keypad_adc.h"
#include "config.h"
#include "hardware/adc.h"

void keypad_adc_init(void) {
    adc_init();
    // Disable digital input buffers and internal pulls on ADC pins
    adc_gpio_init(PIN_KEY1_ADC);
    adc_gpio_init(PIN_KEY2_ADC);
}

uint16_t keypad_adc_read_raw(uint8_t adc_ch) {
    adc_select_input(adc_ch);
    // Discard first sample after mux switch to allow sample-hold cap to settle
    (void)adc_read();

    uint32_t sum = 0;
    for (int i = 0; i < ADC_AVG_SAMPLES; i++) {
        sum += adc_read();
    }
    return (uint16_t)(sum / ADC_AVG_SAMPLES);
}

key1_id_t keypad_decode_key1(uint16_t raw) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY1_MENU;
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY1_DOWN;
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY1_UP;
    return KEY1_IDLE;
}

key2_id_t keypad_decode_key2(uint16_t raw) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY2_POWER;
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY2_AUTO;
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY2_ENTER;
    return KEY2_IDLE;
}

const char *keypad_key1_name(key1_id_t k) {
    switch (k) {
        case KEY1_MENU: return "MENU";
        case KEY1_DOWN: return "DOWN";
        case KEY1_UP:   return "UP";
        default:        return "IDLE";
    }
}

const char *keypad_key2_name(key2_id_t k) {
    switch (k) {
        case KEY2_POWER: return "POWER";
        case KEY2_AUTO:  return "AUTO";
        case KEY2_ENTER: return "ENTER";
        default:         return "IDLE";
    }
}
