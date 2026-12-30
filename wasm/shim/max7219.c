#include "max7219.h"
#include "font_5x7.h"
#include <string.h>

uint8_t g_wasm_fb[MAX7219_NUM_MODULES][8];
uint8_t g_wasm_intens[MAX7219_NUM_MODULES];
uint8_t g_wasm_cap = 0x0Fu;
uint8_t g_wasm_sleep = 0;

void max7219_init(uint8_t intensity) {
    memset(g_wasm_fb, 0, sizeof(g_wasm_fb));
    g_wasm_cap = 0x0Fu;
    g_wasm_sleep = 0;
    max7219_set_intensity(intensity);
}

void max7219_set_intensity_cap(uint8_t cap) {
    g_wasm_cap = cap & 0x0Fu;
}

void max7219_invalidate_cache(void) {}

void max7219_set_module_intensities(const uint8_t levels[MAX7219_NUM_MODULES]) {
    for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
        uint8_t v = levels[m] & 0x0Fu;
        v = (uint8_t)(((uint16_t)v * (g_wasm_cap + 1u) + 8u) >> 4);
        if (v > g_wasm_cap) v = g_wasm_cap;
        g_wasm_intens[m] = v;
    }
}

void max7219_set_intensity(uint8_t intensity) {
    uint8_t levels[MAX7219_NUM_MODULES];
    uint8_t v = intensity & 0x0Fu;
    for (int m = 0; m < MAX7219_NUM_MODULES; m++) levels[m] = v;
    max7219_set_module_intensities(levels);
}

void max7219_set_shutdown(bool sleep) {
    g_wasm_sleep = sleep ? 1u : 0u;
}

void max7219_refresh_registers_per_mod(const uint8_t levels[MAX7219_NUM_MODULES], bool sleep) {
    max7219_set_module_intensities(levels);
    g_wasm_sleep = sleep ? 1u : 0u;
}

void max7219_refresh_registers(uint8_t intensity, bool sleep) {
    max7219_set_intensity(intensity);
    g_wasm_sleep = sleep ? 1u : 0u;
}

void max7219_clear(void) {
    memset(g_wasm_fb, 0, sizeof(g_wasm_fb));
}

void max7219_flush(const uint8_t fb[MAX7219_NUM_MODULES][8]) {
    memcpy(g_wasm_fb, fb, sizeof(g_wasm_fb));
}

void max7219_draw_text(const char *text) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    if (!text || text[0] == '\0') {
        max7219_flush(fb);
        return;
    }
    const int disp_w = MAX7219_NUM_MODULES * 8;
    int total_w = font5x7_measure_text(text);
    int x = (total_w < disp_w) ? ((disp_w - total_w) / 2) : 0;

    for (int i = 0; text[i] != '\0' && x < disp_w; i++) {
        const uint8_t *cols = NULL;
        uint8_t w = font5x7_get_glyph(text[i], &cols);
        for (int c = 0; c < (int)w && x < disp_w; c++, x++) {
            int mod = x / 8;
            int bit = 7 - (x % 8);
            for (int y = 0; y < 7; y++) {
                if (cols[c] & (1u << y)) {
                    fb[mod][y] |= (uint8_t)(1u << bit);
                }
            }
        }
        x++;
    }
    max7219_flush(fb);
}
