#include "max7219.h"
#include "font_5x7.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include <string.h>

// MAX7219 Register Addresses
#define REG_NOOP        0x00
#define REG_DIGIT0      0x01
#define REG_DECODE_MODE 0x09
#define REG_INTENSITY   0x0A
#define REG_SCAN_LIMIT  0x0B
#define REG_SHUTDOWN    0x0C
#define REG_DISPLAYTEST 0x0F

// Minimal 8x8 bitmap digits '0'..'4' (row-major, MSB = leftmost pixel)
static const uint8_t DIGIT_0_TO_4[5][8] = {
    {0x3C, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x3C, 0x00}, // 0
    {0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x7E, 0x00}, // 1
    {0x3C, 0x66, 0x06, 0x1C, 0x30, 0x60, 0x7E, 0x00}, // 2
    {0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0x00}, // 3
    {0x0C, 0x1C, 0x3C, 0x6C, 0x7E, 0x0C, 0x0C, 0x00}, // 4
};

static uint8_t s_last_fb[MAX7219_NUM_MODULES][8];
static bool    s_fb_valid = false;
static uint8_t s_last_intens[MAX7219_NUM_MODULES];
static bool    s_intens_valid = false;
static uint8_t s_cap = 0x0Fu;

void max7219_set_intensity_cap(uint8_t cap) {
    s_cap = cap & 0x0Fu;
    s_intens_valid = false;
}

void max7219_invalidate_cache(void) {
    s_fb_valid = false;
    s_intens_valid = false;
}

static inline void cs_select(void) {
    gpio_put(PIN_MAX7219_CS, 0);
}

static inline void cs_deselect(void) {
    gpio_put(PIN_MAX7219_CS, 1);
}

// Broadcast the same (reg, data) pair to all chained modules
static void write_all(uint8_t reg, uint8_t data) {
    uint8_t buf[2] = {reg, data};
    cs_select();
    for (int i = 0; i < MAX7219_NUM_MODULES; i++) {
        spi_write_blocking(MAX7219_SPI_PORT, buf, 2);
    }
    cs_deselect();
}

void max7219_init(uint8_t intensity) {
    spi_init(MAX7219_SPI_PORT, MAX7219_SPI_BAUD_HZ);
    spi_set_format(MAX7219_SPI_PORT, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

    gpio_set_function(PIN_MAX7219_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MAX7219_MOSI, GPIO_FUNC_SPI);

    gpio_init(PIN_MAX7219_CS);
    gpio_set_dir(PIN_MAX7219_CS, GPIO_OUT);
    cs_deselect();

    write_all(REG_DISPLAYTEST, 0x00);
    write_all(REG_DECODE_MODE, 0x00);
    write_all(REG_SCAN_LIMIT,  0x07);
    write_all(REG_INTENSITY,   intensity & 0x0F);
    write_all(REG_SHUTDOWN,    0x01); // Normal operation

    max7219_invalidate_cache();
    max7219_clear();
}

void max7219_set_module_intensities(const uint8_t levels[MAX7219_NUM_MODULES]) {
    uint8_t masked[MAX7219_NUM_MODULES];
    for (int mod = 0; mod < MAX7219_NUM_MODULES; mod++) {
        masked[mod] = levels[mod] & 0x0Fu;
        masked[mod] = (uint8_t)(((uint16_t)masked[mod] * (s_cap + 1u) + 8u) >> 4);
        if (masked[mod] > s_cap) masked[mod] = s_cap;
    }
    if (s_intens_valid && memcmp(s_last_intens, masked, MAX7219_NUM_MODULES) == 0) {
        return; // Zero unnecessary SPI traffic when unchanged
    }
    cs_select();
    // Shift module N-1..0 so module 0 ends up closest to DIN after all shifts
    for (int mod = MAX7219_NUM_MODULES - 1; mod >= 0; mod--) {
        uint8_t pkt[2] = {REG_INTENSITY, masked[mod]};
        spi_write_blocking(MAX7219_SPI_PORT, pkt, 2);
    }
    cs_deselect();
    memcpy(s_last_intens, masked, MAX7219_NUM_MODULES);
    s_intens_valid = true;
}

void max7219_set_intensity(uint8_t intensity) {
    uint8_t levels[MAX7219_NUM_MODULES];
    uint8_t v = intensity & 0x0Fu;
    for (int mod = 0; mod < MAX7219_NUM_MODULES; mod++) {
        levels[mod] = v;
    }
    max7219_set_module_intensities(levels);
}

void max7219_set_shutdown(bool sleep) {
    write_all(REG_SHUTDOWN, sleep ? 0x00 : 0x01);
}

void max7219_refresh_registers_per_mod(const uint8_t levels[MAX7219_NUM_MODULES], bool sleep) {
    write_all(REG_DISPLAYTEST, 0x00);
    write_all(REG_DECODE_MODE, 0x00);
    write_all(REG_SCAN_LIMIT,  0x07);
    max7219_invalidate_cache();
    max7219_set_module_intensities(levels);
    write_all(REG_SHUTDOWN,    sleep ? 0x00 : 0x01);
}

void max7219_refresh_registers(uint8_t intensity, bool sleep) {
    uint8_t levels[MAX7219_NUM_MODULES];
    uint8_t v = intensity & 0x0Fu;
    for (int mod = 0; mod < MAX7219_NUM_MODULES; mod++) {
        levels[mod] = v;
    }
    max7219_refresh_registers_per_mod(levels, sleep);
}

void max7219_clear(void) {
    uint8_t empty[MAX7219_NUM_MODULES][8] = {0};
    max7219_flush(empty);
}

static uint8_t bit_reverse8(uint8_t b) {
    b = (uint8_t)(((b & 0xF0u) >> 4) | ((b & 0x0Fu) << 4));
    b = (uint8_t)(((b & 0xCCu) >> 2) | ((b & 0x33u) << 2));
    b = (uint8_t)(((b & 0xAAu) >> 1) | ((b & 0x55u) << 1));
    return b;
}

void max7219_flush(const uint8_t fb[MAX7219_NUM_MODULES][8]) {
    uint8_t pkt[MAX7219_NUM_MODULES * 2];

    for (uint8_t row = 0; row < 8; row++) {
#if MAX7219_FLIP_Y
        uint8_t src_row = (uint8_t)(7u - row);
#else
        uint8_t src_row = row;
#endif
        bool dirty = !s_fb_valid;
        if (!dirty) {
            for (int mod = 0; mod < MAX7219_NUM_MODULES; mod++) {
                if (s_last_fb[mod][src_row] != fb[mod][src_row]) {
                    dirty = true;
                    break;
                }
            }
        }
        if (!dirty) continue;

        // Pack module N-1..0 into a single burst transfer for this row
        int p = 0;
        for (int mod = MAX7219_NUM_MODULES - 1; mod >= 0; mod--) {
            uint8_t row_bits = fb[mod][src_row];
            s_last_fb[mod][src_row] = row_bits;
#if MAX7219_MIRROR_X
            row_bits = bit_reverse8(row_bits);
#endif
            pkt[p++] = (uint8_t)(REG_DIGIT0 + row);
            pkt[p++] = row_bits;
        }
        cs_select();
        spi_write_blocking(MAX7219_SPI_PORT, pkt, (size_t)p);
        cs_deselect();
    }
    s_fb_valid = true;
}

void max7219_show_module_indices(void) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    for (int mod = 0; mod < MAX7219_NUM_MODULES; mod++) {
        for (int row = 0; row < 8; row++) {
            fb[mod][row] = DIGIT_0_TO_4[mod][row];
        }
    }
    max7219_flush(fb);
}

void max7219_show_walking_pixel(uint8_t step) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    uint8_t mod = (step / 8) % MAX7219_NUM_MODULES;
    uint8_t col = step % 8;
    // Light one diagonal-ish pixel per step across rows 0..7
    uint8_t row = step % 8;
    fb[mod][row] = (uint8_t)(0x80u >> col);
    max7219_flush(fb);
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
        x++; // 1 px inter-glyph gap
    }
    max7219_flush(fb);
}

void max7219_scroll_text_step(const char *text, int x_off) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    if (!text || text[0] == '\0') {
        max7219_flush(fb);
        return;
    }
    const int width = MAX7219_NUM_MODULES * 8;
    const int total_cols = (int)strlen(text) * 6;
    for (int sx = 0; sx < width; sx++) {
        int mx = (x_off + sx) % total_cols;
        if (mx < 0) mx += total_cols;
        int ci = mx / 6;
        int col = mx % 6;
        uint8_t col_bits = (col < 5) ? font5x7_get_cols(text[ci])[col] : 0x00;
        int mod = sx / 8;
        int bit = 7 - (sx % 8);
        for (int y = 0; y < 7; y++) {
            if (col_bits & (1u << y)) {
                fb[mod][y] |= (uint8_t)(1u << bit);
            }
        }
    }
    max7219_flush(fb);
}
