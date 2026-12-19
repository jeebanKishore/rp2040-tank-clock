// ============================================================================
// max7219.c — 5-module (40x8) MAX7219 SPI0 driver with row-level dirty flush
// ============================================================================
// Features:
//   - Row-level dirty comparison skips unchanged rows (50-85% less SPI traffic)
//   - Single 10-byte burst SPI transfer per dirty row
//   - SRAM-resident REV8[256] bit-reverse LUT and max7219_flush() hot path
//   - Per-module hardware REG_INTENSITY control (0x00..0x0F) with global cap
// ============================================================================

#include "max7219.h"
#include "font_5x7.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/platform.h"
#include <string.h>

// MAX7219 Register Addresses
#define REG_NOOP        0x00
#define REG_DIGIT0      0x01
#define REG_DECODE_MODE 0x09
#define REG_INTENSITY   0x0A
#define REG_SCAN_LIMIT  0x0B
#define REG_SHUTDOWN    0x0C
#define REG_DISPLAYTEST 0x0F

// Cached framebuffer and intensity state to eliminate redundant SPI writes
static uint8_t s_last_fb[MAX7219_NUM_MODULES][8];
static bool    s_fb_valid = false;
static uint8_t s_last_intens[MAX7219_NUM_MODULES];
static bool    s_intens_valid = false;
static uint8_t s_cap = 0x0Fu; // Hardware brightness ceiling (0x00..0x0F)

// Set global hardware intensity ceiling (0..15) and force next intensity write.
void max7219_set_intensity_cap(uint8_t cap) {
    s_cap = cap & 0x0Fu;
    s_intens_valid = false;
}

// Invalidate both framebuffer and intensity caches (used on init / self-test).
void max7219_invalidate_cache(void) {
    s_fb_valid = false;
    s_intens_valid = false;
}

// Assert active-LOW chip select (CS) to begin a MAX7219 shift frame.
static inline void cs_select(void) {
    gpio_put(PIN_MAX7219_CS, 0);
}

// De-assert CS (rising edge latches shifted register data across all modules).
static inline void cs_deselect(void) {
    gpio_put(PIN_MAX7219_CS, 1);
}

// Broadcast the same (reg, data) pair to all chained MAX7219 modules.
static void write_all(uint8_t reg, uint8_t data) {
    uint8_t buf[2] = {reg, data};
    cs_select();
    for (int i = 0; i < MAX7219_NUM_MODULES; i++) {
        spi_write_blocking(MAX7219_SPI_PORT, buf, 2);
    }
    cs_deselect();
}

// Initialize SPI0, configure all chained MAX7219 chips, and clear the matrix.
void max7219_init(uint8_t intensity) {
    spi_init(MAX7219_SPI_PORT, MAX7219_SPI_BAUD_HZ);
    spi_set_format(MAX7219_SPI_PORT, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

    gpio_set_function(PIN_MAX7219_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MAX7219_MOSI, GPIO_FUNC_SPI);

    gpio_init(PIN_MAX7219_CS);
    gpio_set_dir(PIN_MAX7219_CS, GPIO_OUT);
    cs_deselect();

    write_all(REG_DISPLAYTEST, 0x00);            // Disable display test mode
    write_all(REG_DECODE_MODE, 0x00);            // Raw matrix mode (no BCD decode)
    write_all(REG_SCAN_LIMIT,  0x07);            // Scan all 8 rows (0..7)
    write_all(REG_INTENSITY,   intensity & 0x0F);// Apply initial hardware duty
    write_all(REG_SHUTDOWN,    0x01);            // Normal operation (display ON)

    max7219_invalidate_cache();
    max7219_clear();
}

// Set per-module hardware intensity (0..15) scaled by s_cap, skipping SPI
// traffic if the effective values match the cached state.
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

// Set all modules to the same uniform hardware intensity (0..15).
void max7219_set_intensity(uint8_t intensity) {
    uint8_t levels[MAX7219_NUM_MODULES];
    uint8_t v = intensity & 0x0Fu;
    for (int mod = 0; mod < MAX7219_NUM_MODULES; mod++) {
        levels[mod] = v;
    }
    max7219_set_module_intensities(levels);
}

// Toggle MAX7219 hardware shutdown register (true = display off / sleep).
void max7219_set_shutdown(bool sleep) {
    write_all(REG_SHUTDOWN, sleep ? 0x00 : 0x01);
}

// Periodically re-assert MAX7219 config registers for EMI resilience without
// invalidating pixel cache (avoids redundant 8-row full-frame SPI rewrites).
void max7219_refresh_registers_per_mod(const uint8_t levels[MAX7219_NUM_MODULES], bool sleep) {
    write_all(REG_DISPLAYTEST, 0x00);
    write_all(REG_DECODE_MODE, 0x00);
    write_all(REG_SCAN_LIMIT,  0x07);
    s_intens_valid = false; // Re-apply intensity only; avoid redundant 8-row flush
    max7219_set_module_intensities(levels);
    write_all(REG_SHUTDOWN,    sleep ? 0x00 : 0x01);
}

// Uniform-intensity wrapper for max7219_refresh_registers_per_mod().
void max7219_refresh_registers(uint8_t intensity, bool sleep) {
    uint8_t levels[MAX7219_NUM_MODULES];
    uint8_t v = intensity & 0x0Fu;
    for (int mod = 0; mod < MAX7219_NUM_MODULES; mod++) {
        levels[mod] = v;
    }
    max7219_refresh_registers_per_mod(levels, sleep);
}

// Clear all pixels on all modules to zero.
void max7219_clear(void) {
    uint8_t empty[MAX7219_NUM_MODULES][8] = {0};
    max7219_flush(empty);
}

// 256-byte bit-reversal LUT kept in SRAM for zero flash cache-miss jitter.
static const uint8_t __not_in_flash("max7219_rev8") REV8[256] = {
    0x00, 0x80, 0x40, 0xC0, 0x20, 0xA0, 0x60, 0xE0, 0x10, 0x90, 0x50, 0xD0, 0x30, 0xB0, 0x70, 0xF0,
    0x08, 0x88, 0x48, 0xC8, 0x28, 0xA8, 0x68, 0xE8, 0x18, 0x98, 0x58, 0xD8, 0x38, 0xB8, 0x78, 0xF8,
    0x04, 0x84, 0x44, 0xC4, 0x24, 0xA4, 0x64, 0xE4, 0x14, 0x94, 0x54, 0xD4, 0x34, 0xB4, 0x74, 0xF4,
    0x0C, 0x8C, 0x4C, 0xCC, 0x2C, 0xAC, 0x6C, 0xEC, 0x1C, 0x9C, 0x5C, 0xDC, 0x3C, 0xBC, 0x7C, 0xFC,
    0x02, 0x82, 0x42, 0xC2, 0x22, 0xA2, 0x62, 0xE2, 0x12, 0x92, 0x52, 0xD2, 0x32, 0xB2, 0x72, 0xF2,
    0x0A, 0x8A, 0x4A, 0xCA, 0x2A, 0xAA, 0x6A, 0xEA, 0x1A, 0x9A, 0x5A, 0xDA, 0x3A, 0xBA, 0x7A, 0xFA,
    0x06, 0x86, 0x46, 0xC6, 0x26, 0xA6, 0x66, 0xE6, 0x16, 0x96, 0x56, 0xD6, 0x36, 0xB6, 0x76, 0xF6,
    0x0E, 0x8E, 0x4E, 0xCE, 0x2E, 0xAE, 0x6E, 0xEE, 0x1E, 0x9E, 0x5E, 0xDE, 0x3E, 0xBE, 0x7E, 0xFE,
    0x01, 0x81, 0x41, 0xC1, 0x21, 0xA1, 0x61, 0xE1, 0x11, 0x91, 0x51, 0xD1, 0x31, 0xB1, 0x71, 0xF1,
    0x09, 0x89, 0x49, 0xC9, 0x29, 0xA9, 0x69, 0xE9, 0x19, 0x99, 0x59, 0xD9, 0x39, 0xB9, 0x79, 0xF9,
    0x05, 0x85, 0x45, 0xC5, 0x25, 0xA5, 0x65, 0xE5, 0x15, 0x95, 0x55, 0xD5, 0x35, 0xB5, 0x75, 0xF5,
    0x0D, 0x8D, 0x4D, 0xCD, 0x2D, 0xAD, 0x6D, 0xED, 0x1D, 0x9D, 0x5D, 0xDD, 0x3D, 0xBD, 0x7D, 0xFD,
    0x03, 0x83, 0x43, 0xC3, 0x23, 0xA3, 0x63, 0xE3, 0x13, 0x93, 0x53, 0xD3, 0x33, 0xB3, 0x73, 0xF3,
    0x0B, 0x8B, 0x4B, 0xCB, 0x2B, 0xAB, 0x6B, 0xEB, 0x1B, 0x9B, 0x5B, 0xDB, 0x3B, 0xBB, 0x7B, 0xFB,
    0x07, 0x87, 0x47, 0xC7, 0x27, 0xA7, 0x67, 0xE7, 0x17, 0x97, 0x57, 0xD7, 0x37, 0xB7, 0x77, 0xF7,
    0x0F, 0x8F, 0x4F, 0xCF, 0x2F, 0xAF, 0x6F, 0xEF, 0x1F, 0x9F, 0x5F, 0xDF, 0x3F, 0xBF, 0x7F, 0xFF
};

// Reverse bit order of a byte in O(1) using the SRAM lookup table.
static inline uint8_t bit_reverse8(uint8_t b) {
    return REV8[b];
}

// Flush framebuffer fb to the 5 chained MAX7219 modules using row-level dirty
// checking and a single 10-byte burst SPI write per changed row (SRAM-resident).
void __not_in_flash_func(max7219_flush)(const uint8_t fb[MAX7219_NUM_MODULES][8]) {
    uint8_t pkt[MAX7219_NUM_MODULES * 2];

    for (uint8_t row = 0; row < 8; row++) {
#if MAX7219_FLIP_Y
        uint8_t src_row = (uint8_t)(7u - row); // Optional vertical mirror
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
        if (!dirty) continue; // Skip completely unchanged rows

        // Pack module N-1..0 into a single burst transfer for this row
        int p = 0;
        for (int mod = MAX7219_NUM_MODULES - 1; mod >= 0; mod--) {
            uint8_t row_bits = fb[mod][src_row];
            s_last_fb[mod][src_row] = row_bits;
#if MAX7219_MIRROR_X
            row_bits = bit_reverse8(row_bits); // Optional horizontal mirror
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

// Render a null-terminated string centered horizontally across the 40x8 matrix.
void max7219_draw_text(const char *text) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    if (!text || text[0] == '\0') {
        max7219_flush(fb);
        return;
    }
    const int disp_w = MAX7219_NUM_MODULES * 8;
    int total_w = font5x7_measure_text(text);
    int x = (total_w < disp_w) ? ((disp_w - total_w) / 2) : 0; // Center if narrower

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

// Render one frame of a wrapping marquee scroll at column offset x_off.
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
        int ci = mx / 6;  // Character index
        int col = mx % 6; // Column inside character (5 = gap)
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
