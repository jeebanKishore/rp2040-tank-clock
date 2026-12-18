#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include "config.h"
#include "hardware/adc.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

typedef enum {
    K1_IDLE = 0,
    K1_MENU,
    K1_AUTO,
    K1_DOWN
} k1_t;

typedef enum {
    K2_IDLE = 0,
    K2_POWER,
    K2_UP,
    K2_INPUT
} k2_t;

static void display_force_off(void) {
    spi_init(MAX7219_SPI_PORT, MAX7219_SPI_BAUD_HZ);
    spi_set_format(MAX7219_SPI_PORT, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_MAX7219_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MAX7219_MOSI, GPIO_FUNC_SPI);

    gpio_init(PIN_MAX7219_CS);
    gpio_set_dir(PIN_MAX7219_CS, GPIO_OUT);
    gpio_put(PIN_MAX7219_CS, 1);

    // Clear all digits and put all 5 MAX7219s into shutdown (sleep)
    const uint8_t cmds[5][2] = {
        {0x0F, 0x00}, // Display test OFF
        {0x09, 0x00}, // Decode mode OFF
        {0x0B, 0x07}, // Scan limit 0..7
        {0x0A, 0x00}, // Min intensity
        {0x0C, 0x00}, // Shutdown (OFF)
    };
    for (int c = 0; c < 5; c++) {
        gpio_put(PIN_MAX7219_CS, 0);
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            spi_write_blocking(MAX7219_SPI_PORT, cmds[c], 2);
        }
        gpio_put(PIN_MAX7219_CS, 1);
    }
}

static uint16_t read_adc_avg(uint8_t ch) {
    adc_select_input(ch);
    (void)adc_read();
    uint32_t sum = 0;
    for (int i = 0; i < ADC_AVG_SAMPLES; i++) {
        sum += adc_read();
    }
    return (uint16_t)(sum / ADC_AVG_SAMPLES);
}

static k1_t decode_k1(uint16_t raw, k1_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return K1_MENU;
    if (raw <= ADC_THRESH_BTN2_MAX) return K1_AUTO;
    if (raw <= ADC_THRESH_BTN3_MAX) return K1_DOWN;
    if (raw >= ADC_THRESH_IDLE_MIN) return K1_IDLE;
    return prev; // Hold previous state inside 2001..2999 deadband
}

static k2_t decode_k2(uint16_t raw, k2_t prev) {
    if (raw <= ADC_THRESH_BTN1_MAX) return K2_POWER;
    if (raw <= ADC_THRESH_BTN2_MAX) return K2_UP;
    if (raw <= ADC_THRESH_BTN3_MAX) return K2_INPUT;
    if (raw >= ADC_THRESH_IDLE_MIN) return K2_IDLE;
    return prev;
}

static const char *k1_name(k1_t k) {
    switch (k) {
        case K1_MENU: return "MENU";
        case K1_AUTO: return "AUTO";
        case K1_DOWN: return "DOWN";
        default:      return "IDLE";
    }
}

static const char *k2_name(k2_t k) {
    switch (k) {
        case K2_POWER: return "POWER";
        case K2_UP:    return "UP";
        case K2_INPUT: return "INPUT";
        default:       return "IDLE";
    }
}

int main(void) {
    stdio_init_all();
    display_force_off();

    adc_init();
    adc_gpio_init(PIN_KEY1_ADC);
    adc_gpio_init(PIN_KEY2_ADC);

    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }

    printf("\n=== Samsung 6-Key ADC Keypad Test (Display OFF, Debounced) ===\n");

    k1_t stable_k1 = K1_IDLE, cand_k1 = K1_IDLE;
    k2_t stable_k2 = K2_IDLE, cand_k2 = K2_IDLE;
    uint8_t k1_cnt = 0, k2_cnt = 0;
    absolute_time_t next_live = make_timeout_time_ms(500);

    while (true) {
        uint16_t raw1 = read_adc_avg(KEY1_ADC_CH);
        uint16_t raw2 = read_adc_avg(KEY2_ADC_CH);
        k1_t k1 = decode_k1(raw1, stable_k1);
        k2_t k2 = decode_k2(raw2, stable_k2);

        if (k1 != stable_k1) {
            if (k1 == cand_k1) {
                if (++k1_cnt >= 3) {
                    stable_k1 = k1;
                    k1_cnt = 0;
                    printf("[EVENT] KEY1: %-5s (raw=%4u, %.3fV)\n",
                           k1_name(stable_k1), raw1, (raw1 * 3.3f) / 4095.0f);
                }
            } else {
                cand_k1 = k1;
                k1_cnt = 1;
            }
        } else {
            k1_cnt = 0;
        }

        if (k2 != stable_k2) {
            if (k2 == cand_k2) {
                if (++k2_cnt >= 3) {
                    stable_k2 = k2;
                    k2_cnt = 0;
                    printf("[EVENT] KEY2: %-5s (raw=%4u, %.3fV)\n",
                           k2_name(stable_k2), raw2, (raw2 * 3.3f) / 4095.0f);
                }
            } else {
                cand_k2 = k2;
                k2_cnt = 1;
            }
        } else {
            k2_cnt = 0;
        }

        if (time_reached(next_live)) {
            printf("[LIVE]  ADC0(GP26)=%4u (%-5s) | ADC2(GP28)=%4u (%-5s)\n",
                   raw1, k1_name(stable_k1), raw2, k2_name(stable_k2));
            next_live = make_timeout_time_ms(500);
        }

        sleep_ms(10);
    }
}
