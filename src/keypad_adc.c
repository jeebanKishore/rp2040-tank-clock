// ============================================================================
// keypad_adc.c — Dual-channel ADC resistor-ladder keypad driver (6 keys)
// ============================================================================
// Hardware mapping (configured in include/config.h):
//   ADC0 (GP26): MENU, AUTO, DOWN
//   ADC2 (GP28): POWER, UP, INPUT
// ============================================================================

#include "keypad_adc.h"
#include "config.h"
#include "hardware/adc.h"

// Initialize the RP2040 ADC peripheral and route both keypad GPIO pins
// to analog input mode (disabling digital input buffers).
void keypad_adc_init(void) {
    adc_init();                  // Enable ADC clock and power up the block
    adc_gpio_init(PIN_KEY1_ADC); // GP26 -> ADC0 (MENU / AUTO / DOWN ladder)
    adc_gpio_init(PIN_KEY2_ADC); // GP28 -> ADC2 (POWER / UP / INPUT ladder)
    adc_set_temp_sensor_enabled(true); // Enable internal silicon temp sensor (ADC4)
}

// Sample a single ADC channel with one discarded settling read followed by
// ADC_AVG_SAMPLES averaged readings (power-of-2 compiles to a single shift).
uint16_t keypad_adc_read_raw(uint8_t adc_ch) {
    adc_select_input(adc_ch); // Switch the internal 5-channel ADC mux
    (void)adc_read();         // Discard first sample after mux switch to settle S&H cap

    uint32_t sum = 0;         // 32-bit accumulator prevents overflow on 12-bit samples
    for (int i = 0; i < ADC_AVG_SAMPLES; i++) {
        sum += adc_read();    // Add each 12-bit reading (0..4095)
    }
    return (uint16_t)(sum / ADC_AVG_SAMPLES); // Return averaged raw ADC count
}

// Read RP2040 internal silicon temperature sensor (ADC4) in 0.25 C units (q2).
int16_t keypad_adc_read_mcu_temp_q2(void) {
    uint16_t raw = keypad_adc_read_raw(4u);
    float v = (float)raw * (3.3f / 4096.0f);
    float temp_c = 27.0f - (v - 0.706f) / 0.001721f;
    float scaled = temp_c * 4.0f;
    return (int16_t)((scaled >= 0.0f) ? (scaled + 0.5f) : (scaled - 0.5f));
}

// Decode ADC0 (GP26) voltage band into a logical KEY1 ID with hysteresis:
// readings inside transition deadbands preserve the previous key state.
key1_id_t keypad_decode_key1(uint16_t raw, key1_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY1_MENU; // Lowest resistor band
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY1_AUTO; // Middle resistor band
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY1_DOWN; // Upper resistor band
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY1_IDLE; // Pulled high -> no key pressed
    return prev;                                      // Deadband -> hold prior state
}

// Decode ADC2 (GP28) voltage band into a logical KEY2 ID with hysteresis:
// readings inside transition deadbands preserve the previous key state.
key2_id_t keypad_decode_key2(uint16_t raw, key2_id_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return KEY2_POWER; // Lowest resistor band
    if (raw <= ADC_THRESH_BTN2_MAX) return KEY2_UP;    // Middle resistor band
    if (raw <= ADC_THRESH_BTN3_MAX) return KEY2_INPUT; // Upper resistor band
    if (raw >= ADC_THRESH_IDLE_MIN) return KEY2_IDLE;  // Pulled high -> no key pressed
    return prev;                                       // Deadband -> hold prior state
}

// Return a human-readable uppercase label for a KEY1 ID (CLI/self-test).
const char *keypad_key1_name(key1_id_t k) {
    switch (k) {
        case KEY1_MENU: return "MENU";
        case KEY1_AUTO: return "AUTO";
        case KEY1_DOWN: return "DOWN";
        default:        return "IDLE";
    }
}

// Return a human-readable uppercase label for a KEY2 ID (CLI/self-test).
const char *keypad_key2_name(key2_id_t k) {
    switch (k) {
        case KEY2_POWER: return "POWER";
        case KEY2_UP:    return "UP";
        case KEY2_INPUT: return "INPUT";
        default:         return "IDLE";
    }
}
