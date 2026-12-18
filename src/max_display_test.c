#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "config.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

// MAX7219 registers
#define REG_DIGIT0      0x01
#define REG_DECODE_MODE 0x09
#define REG_INTENSITY   0x0A
#define REG_SCAN_LIMIT  0x0B
#define REG_SHUTDOWN    0x0C
#define REG_DISPLAYTEST 0x0F

#define DISPLAY_WIDTH   (MAX7219_NUM_MODULES * 8)

typedef struct {
    char ch;
    uint8_t cols[5]; // 5 columns, bit0 = top row, bit6 = bottom row
} glyph5x7_t;

static const glyph5x7_t FONT_5X7[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'A', {0x7E, 0x11, 0x11, 0x11, 0x7E}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'N', {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}},
    {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
};

static inline void cs_low(void)  { gpio_put(PIN_MAX7219_CS, 0); }
static inline void cs_high(void) { gpio_put(PIN_MAX7219_CS, 1); }

static uint8_t bit_reverse8(uint8_t b) {
    b = (uint8_t)(((b & 0xF0u) >> 4) | ((b & 0x0Fu) << 4));
    b = (uint8_t)(((b & 0xCCu) >> 2) | ((b & 0x33u) << 2));
    b = (uint8_t)(((b & 0xAAu) >> 1) | ((b & 0x55u) << 1));
    return b;
}

static void max_write_all(uint8_t reg, uint8_t data) {
    uint8_t pkt[2] = {reg, data};
    cs_low();
    for (int i = 0; i < MAX7219_NUM_MODULES; i++) {
        spi_write_blocking(MAX7219_SPI_PORT, pkt, 2);
    }
    cs_high();
}

static void max_init(uint8_t intensity) {
    spi_init(MAX7219_SPI_PORT, MAX7219_SPI_BAUD_HZ);
    spi_set_format(MAX7219_SPI_PORT, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

    gpio_set_function(PIN_MAX7219_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MAX7219_MOSI, GPIO_FUNC_SPI);

    gpio_init(PIN_MAX7219_CS);
    gpio_set_dir(PIN_MAX7219_CS, GPIO_OUT);
    cs_high();

    max_write_all(REG_DISPLAYTEST, 0x00);
    max_write_all(REG_DECODE_MODE, 0x00);
    max_write_all(REG_SCAN_LIMIT,  0x07);
    max_write_all(REG_INTENSITY,   intensity & 0x0F);
    max_write_all(REG_SHUTDOWN,    0x01);
}

static void flush_fb(const uint8_t fb[MAX7219_NUM_MODULES][8]) {
    for (uint8_t row = 0; row < 8; row++) {
#if MAX7219_FLIP_Y
        uint8_t src_row = (uint8_t)(7u - row);
#else
        uint8_t src_row = row;
#endif
        cs_low();
        for (int mod = MAX7219_NUM_MODULES - 1; mod >= 0; mod--) {
            uint8_t bits = fb[mod][src_row];
#if MAX7219_MIRROR_X
            bits = bit_reverse8(bits);
#endif
            uint8_t pkt[2] = {(uint8_t)(REG_DIGIT0 + row), bits};
            spi_write_blocking(MAX7219_SPI_PORT, pkt, 2);
        }
        cs_high();
    }
}

static const uint8_t *lookup_glyph(char ch) {
    for (size_t i = 0; i < sizeof(FONT_5X7) / sizeof(FONT_5X7[0]); i++) {
        if (FONT_5X7[i].ch == ch) return FONT_5X7[i].cols;
    }
    return FONT_5X7[0].cols; // space fallback
}

// Render a 40x8 slice starting at pixel offset x_off from message string
static void render_scroll_frame(const char *msg, int x_off) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    int len = (int)strlen(msg);
    int total_cols = len * 6; // 5px glyph + 1px spacing

    for (int screen_x = 0; screen_x < DISPLAY_WIDTH; screen_x++) {
        int msg_x = (x_off + screen_x) % total_cols;
        if (msg_x < 0) msg_x += total_cols;

        int char_idx = msg_x / 6;
        int col_idx  = msg_x % 6;
        uint8_t col_bits = (col_idx < 5) ? lookup_glyph(msg[char_idx])[col_idx] : 0x00;

        int mod = screen_x / 8;
        int bit = 7 - (screen_x % 8);
        for (int y = 0; y < 7; y++) {
            if (col_bits & (1u << y)) {
                fb[mod][y] |= (uint8_t)(1u << bit);
            }
        }
    }
    flush_fb(fb);
}

int main(void) {
    stdio_init_all();
    max_init(0x00);

    const char *msg = "TANK CLOCK OK 01234     ";
    const int msg_cols = (int)strlen(msg) * 6;

    while (true) {
        printf("[MAX7219] Scrolling + ramping brightness up/down...\n");

        // Scroll across full message while gradually ramping brightness 0 -> 6 -> 0
        int8_t intens = 0;
        int8_t dir = 1;
        for (int step = 0; step < msg_cols; step++) {
            if (step % 8 == 0) {
                max_write_all(REG_INTENSITY, (uint8_t)intens);
                intens += dir;
                if (intens >= 6) { intens = 6; dir = -1; }
                else if (intens <= 0) { intens = 0; dir = 1; }
            }
            render_scroll_frame(msg, step);
            sleep_ms(45);
        }

        // All 320 LEDs ON at full brightness (0x0F) for 2 seconds
        printf("[MAX7219] All LEDs ON at full brightness (0x0F) for 2 seconds...\n");
        uint8_t all_on[MAX7219_NUM_MODULES][8];
        memset(all_on, 0xFF, sizeof(all_on));
        max_write_all(REG_INTENSITY, 0x0F);
        flush_fb(all_on);
        sleep_ms(2000);

        // Reduce brightness smoothly 0x0F -> 0x00 over 2 seconds (16 * 125 ms)
        printf("[MAX7219] Reducing brightness 0x0F -> 0x00 over 2 seconds...\n");
        for (int b = 0x0F; b >= 0; b--) {
            max_write_all(REG_INTENSITY, (uint8_t)b);
            sleep_ms(125);
        }

        // Put display into hardware shutdown (sleep) for 2 seconds
        printf("[MAX7219] Display sleep (shutdown) for 2 seconds...\n");
        max_write_all(REG_SHUTDOWN, 0x00);
        sleep_ms(2000);

        printf("[MAX7219] Display wake!\n");
        max_write_all(REG_SHUTDOWN, 0x01);
    }
}
