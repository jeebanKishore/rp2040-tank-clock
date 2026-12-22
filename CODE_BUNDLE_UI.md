# RP2040 Desktop Tank Clock - Code Bundle (UI)

## `src/max7219.h`

```h
#ifndef MAX7219_H
#define MAX7219_H

#include <stdint.h>
#include "config.h"

void max7219_init(uint8_t intensity);
void max7219_set_intensity(uint8_t intensity);
void max7219_set_module_intensities(const uint8_t levels[MAX7219_NUM_MODULES]);
void max7219_set_intensity_cap(uint8_t cap);
void max7219_set_shutdown(bool sleep);
void max7219_refresh_registers(uint8_t intensity, bool sleep);
void max7219_refresh_registers_per_mod(const uint8_t levels[MAX7219_NUM_MODULES], bool sleep);
void max7219_invalidate_cache(void);
void max7219_clear(void);
void max7219_flush(const uint8_t fb[MAX7219_NUM_MODULES][8]);
void max7219_draw_text(const char *text);
void max7219_scroll_text_step(const char *text, int x_off);

#endif // MAX7219_H
```

## `src/max7219.c`

```c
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
```

## `src/ui_engine.h`

```h
#ifndef UI_ENGINE_H
#define UI_ENGINE_H

#include "shared_state.h"
#include "hardware/sync.h"

void ui_engine_run(shared_state_t *shared, spin_lock_t *lock);

#endif // UI_ENGINE_H
```

## `src/ui_engine.c`

```c
// ============================================================================
// ui_engine.c — Core 1 120 Hz display, menu, watch-face, and HUD engine
// ============================================================================
// Exclusively owns SPI0 (5x MAX7219 40x8 matrix). Reads Core 0's slimmed
// shared_state_t snapshot via spinlock once per frame, handles keypad debounce
// & repeat, renders 8 watch faces, menus, 15+ transition FX, odometer rolls,
// retro USB plug/unplug animations, PC STATS dashboard, games, and 42 shows.
// ============================================================================

#include "ui_engine.h"
#include "ambient_shows.h"
#include "anim_engine.h"
#include "app_config.h"
#include "config.h"
#include "strings.h"
#include "font_5x7.h"
#include "font_bold7x8.h"
#include "hw_selftest.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "mini_games.h"
#include "fx_engine.h"
#include "moon_phase.h"
#include "odo_engine.h"
#include "settings_store.h"
#include "pico/stdlib.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define BAT_SLEEP_DELAY_MS    APP_BAT_SLEEP_DELAY_MS
#define BAT_KEY_WAKE_MS       APP_BAT_KEY_WAKE_MS
#define BAT_FIXED_BRIGHTNESS  APP_BAT_FIXED_BRIGHTNESS
#define EMI_REFRESH_MS        APP_EMI_REFRESH_MS
#define MENU_AUTO_HOME_MS     APP_MENU_AUTO_HOME_MS
#define SAVED_HUD_MS          APP_SAVED_HUD_MS
#define ALARM_STOP_HOLD_MS    APP_ALARM_STOP_HOLD_MS
#define SNOOZE_ANIM_MS        APP_SNOOZE_ANIM_MS

typedef enum {
    BTN_NONE = 0,
    BTN_MENU,
    BTN_DOWN,
    BTN_UP,
    BTN_INPUT,
    BTN_AUTO,
    BTN_POWER
} ui_btn_t;

typedef enum {
    VIEW_CLOCK = 0,
    VIEW_INFO,
    VIEW_SKY,
    VIEW_SYS_STATS,
    VIEW_TOP_MENU,
    VIEW_SUB_ALRMS,
    VIEW_SUB_GAMES,
    VIEW_SUB_SHOW,
    VIEW_SUB_SETUP,
    VIEW_TIMER,
    VIEW_STOPWATCH,
    VIEW_PLAY_GAME,
    VIEW_PLAY_SHOW,
    VIEW_EDIT_TIME,
    VIEW_EDIT_DATE,
    VIEW_EDIT_AL1,
    VIEW_EDIT_AL2,
    VIEW_EDIT_AL3,
    VIEW_EDIT_CHIME,
    VIEW_EDIT_FMT,
    VIEW_EDIT_BRT,
    VIEW_EDIT_SND,
    VIEW_EDIT_LOCK,
    VIEW_EDIT_TEMP_CAL,
    VIEW_EDIT_SMART,
    VIEW_EDIT_ANIM_SPEED,
    VIEW_EDIT_DIGIT_FX,
    VIEW_EDIT_FONT,
    VIEW_EDIT_SCROLL,
    VIEW_BUILD_INFO,
    VIEW_SUB_RESET,
    VIEW_CONFIRM_RESET,
    VIEW_CONFIRM_REBOOT
} ui_screen_t;

#if !APP_AMPM_ICON
// 4x4 crisp A / P glyphs for Module [0] when rows 4..7 are used by alarm badge
static const uint8_t AMPM_4X4[2][4] = {
    {0x06, 0x09, 0x0F, 0x09}, // A: .##. / #..# / #### / #..#
    {0x0E, 0x0A, 0x0E, 0x08}, // P: ###. / #.#. / ###. / #...
};
#endif

// Compact 3x3 4-phase AC wave (USB) and battery (bat) icons (rows 0..2, cols 0..2)
static const uint8_t AC_WAVE_3X3[4][3] = {
    {0x04, 0x02, 0x01}, // #.. / .#. / ..#
    {0x00, 0x05, 0x02}, // ... / #.# / .#.
    {0x01, 0x02, 0x04}, // ..# / .#. / #..
    {0x02, 0x05, 0x00}, // .#. / #.# / ...
};
static const uint8_t BAT_3X3[3]  = {0x02, 0x07, 0x07}; // .#. / ### / ###

// Compact 3x5 digits for alarm numbers '1', '2', '3' (5 rows of 3 bits)
static const uint8_t ALARM_DIGIT_3X5[3][5] = {
    {0x02, 0x06, 0x02, 0x02, 0x07}, // 1
    {0x07, 0x01, 0x07, 0x04, 0x07}, // 2
    {0x07, 0x01, 0x03, 0x01, 0x07}, // 3
};

// Half-height 3x4 digits (0..9) for compact SS on Face 1 & alarm badge on 12H Module [0]
static const uint8_t MINI_DIGIT_3X4[10][4] = {
    {0x07, 0x05, 0x05, 0x07}, // 0
    {0x02, 0x06, 0x02, 0x07}, // 1
    {0x06, 0x01, 0x02, 0x07}, // 2
    {0x07, 0x03, 0x01, 0x07}, // 3
    {0x05, 0x07, 0x01, 0x01}, // 4
    {0x07, 0x06, 0x01, 0x06}, // 5
    {0x04, 0x07, 0x05, 0x07}, // 6
    {0x07, 0x01, 0x02, 0x02}, // 7
    {0x07, 0x07, 0x05, 0x07}, // 8
    {0x07, 0x07, 0x01, 0x07}, // 9
};

static inline bool hud_active_until(uint32_t *until_ms, uint32_t now_ms) {
    if (*until_ms == 0u) return false;
    if ((int32_t)(*until_ms - now_ms) > 0) return true;
    *until_ms = 0u;
    return false;
}

// Check whether alarm id (1..3) is armed, snoozed, or currently ringing.
static bool is_alarm_active(const ui_snapshot_t *st, uint8_t id) {
    if (id == 1u) return (st->settings.al1_en != 0) || (st->snooze_alarm_id == 1u) || (st->alarm_ringing == 1u);
    if (id == 2u) return (st->settings.al2_en != 0) || (st->snooze_alarm_id == 2u) || (st->alarm_ringing == 2u);
    if (id == 3u) return (st->ext.al3_en != 0)      || (st->snooze_alarm_id == 3u) || (st->alarm_ringing == 3u);
    return false;
}

// Compute blink visibility for alarm id (fast=ringing, slow=snoozed, solid=armed).
static bool is_alarm_vis(const ui_snapshot_t *st, uint8_t id, uint32_t now_ms, bool blink_on) {
    if (st->alarm_ringing == id) return blink_on;
    if (st->snooze_alarm_id == id) return (((now_ms / 500u) & 1u) == 0);
    return is_alarm_active(st, id);
}

// Returns 0 if no alarm active, ringing alarm immediately, else cycles active alarms every 3 s
static uint8_t get_display_alarm_id(const ui_snapshot_t *st, uint32_t now_ms) {
    if (st->alarm_ringing >= 1u && st->alarm_ringing <= 3u) return st->alarm_ringing;
    uint8_t list[3];
    uint8_t count = 0;
    for (uint8_t id = 1u; id <= 3u; id++) {
        if (is_alarm_active(st, id)) list[count++] = id;
    }
    if (count == 0u) return 0u;
    if (count == 1u) return list[0];
    return list[(now_ms / 3000u) % count];
}

// Sets a single pixel (col 0..7, row 0..7) in one 8x8 module framebuffer
static void set_px(uint8_t mod_fb[8], int col, int row) {
    if ((unsigned)col < 8u && (unsigned)row < 8u) {
        mod_fb[row] |= (uint8_t)(0x80u >> (unsigned)col);
    }
}

static void fb_put(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < MAX7219_NUM_MODULES * 8 && y >= 0 && y < 8) {
        set_px(fb[x >> 3], x & 7, y);
    }
}

// Draws 4x5 bell icon + 3x5 alarm digit ('1'/'2'/'3') at (x0, y0)
static void draw_bell_alarm_badge(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0,
                                  const ui_snapshot_t *st, uint32_t now_ms, bool blink_on) {
    uint8_t aid = get_display_alarm_id(st, now_ms);
    if (aid == 0u) return;

    bool any_ring = (st->alarm_ringing >= 1u && st->alarm_ringing <= 3u);
    bool show_bell = any_ring ? blink_on : is_alarm_vis(st, aid, now_ms, blink_on);
    if (show_bell) {
        // 4x5 bell body (tapered .##. top on rows 0..1, full #### base on rows 2..3)
        for (int r = 0; r <= 1; r++) {
            fb_put(fb, x0 + 1, y0 + r); fb_put(fb, x0 + 2, y0 + r);
        }
        for (int r = 2; r <= 3; r++) {
            for (int c = 0; c < 4; c++) fb_put(fb, x0 + c, y0 + r);
        }
        // Clapper bounces back-and-forth across all 4 columns while ringing
        static const uint8_t CLAPPER_SWING[6] = {0, 1, 2, 3, 2, 1};
        int clapper_x = any_ring ? CLAPPER_SWING[(now_ms / 110u) % 6u] : 1;
        fb_put(fb, x0 + clapper_x, y0 + 4);
    }

    if (is_alarm_vis(st, aid, now_ms, blink_on)) {
        const uint8_t *rows = ALARM_DIGIT_3X5[aid - 1u];
        for (int r = 0; r < 5; r++) {
            for (int c = 0; c < 3; c++) {
                if (rows[r] & (1u << (2 - c))) fb_put(fb, x0 + 5 + c, y0 + r);
            }
        }
    }
}

static void draw_mini_digit_3x4(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0, uint8_t d) {
    if (d > 9u) return;
    const uint8_t *rows = MINI_DIGIT_3X4[d];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 3; c++) {
            if (rows[r] & (1u << (2 - c))) fb_put(fb, x0 + c, y0 + r);
        }
    }
}

// Crisp 3x4 labels for PC Stats 4-quadrant dashboard: C, R, D, N
static const uint8_t SYSMON_LBL_3X4[4][4] = {
    {0x07, 0x04, 0x04, 0x07}, // C
    {0x06, 0x05, 0x06, 0x05}, // R
    {0x06, 0x05, 0x05, 0x06}, // D
    {0x05, 0x07, 0x07, 0x05}, // N
};

static void draw_mini_lbl_3x4(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0, uint8_t idx) {
    const uint8_t *rows = SYSMON_LBL_3X4[idx & 3u];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 3; c++) {
            if (rows[r] & (1u << (2 - c))) fb_put(fb, x0 + c, y0 + r);
        }
    }
}

static bool is_night_window(uint8_t hour, uint8_t min);
static void fb_draw_char5x7(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0, char ch);
static void text_to_fb(uint8_t fb[MAX7219_NUM_MODULES][8], const char *text);

// Face 3: PROGRESS — HH:MM with live hour (top row) & minute/sec (bottom row) progress bars
__attribute__((noinline))
static void render_face_progress(const ui_snapshot_t *st, uint8_t disp_hr,
                                 uint32_t now_ms, bool blink_on) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    char hm[8];
    snprintf(hm, sizeof(hm), "%02u:%02u", disp_hr, st->min);
    int x = 1;
    for (int i = 0; hm[i] != '\0'; i++) {
        if (hm[i] == ':') {
            fb_put(fb, x, 2); fb_put(fb, x, 5);
            x += 2;
        } else {
            fb_draw_char5x7(fb, x, 0, hm[i]);
            x += 6;
        }
    }
    // Right side: bell + alternating 1/2/3 alarm badge
    draw_bell_alarm_badge(fb, 30, 1, st, now_ms, blink_on);
    // Row 7: smooth 40-px seconds progress bar
    int spx = (int)((((uint32_t)st->sec * 1000u + (now_ms % 1000u)) * 40u) / 60000u);
    if (spx > 40) spx = 40;
    for (int c = 0; c < spx; c++) fb_put(fb, c, 7);
    max7219_flush(fb);
}

// Face 4: BINARY BCD — 6-column Binary-Coded Decimal (HH : MM : SS)
__attribute__((noinline))
static void render_face_bcd(const ui_snapshot_t *st, uint8_t disp_hr,
                            uint32_t now_ms, bool blink_on) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    uint8_t digits[6] = {
        (uint8_t)(disp_hr / 10u), (uint8_t)(disp_hr % 10u),
        (uint8_t)(st->min / 10u), (uint8_t)(st->min % 10u),
        (uint8_t)(st->sec / 10u), (uint8_t)(st->sec % 10u)
    };
    const int xs[6] = { 10, 14, 20, 24, 30, 34 };
    for (int d = 0; d < 6; d++) {
        for (int b = 0; b < 4; b++) {
            int y = 7 - b * 2;
            if (digits[d] & (1u << b)) {
                fb_put(fb, xs[d],     y);
                fb_put(fb, xs[d] + 1, y);
            }
        }
    }
    // Left side (Module [0]): alarm badge
    draw_bell_alarm_badge(fb, 0, 2, st, now_ms, blink_on);
    // Separator ticks between HH, MM, SS
    fb_put(fb, 18, 7);
    fb_put(fb, 28, 7);
    max7219_flush(fb);
}

// Face 5: DAY + DATE — Alternates HH:MM with Day-of-Week + Date every 4 s
__attribute__((noinline))
static void render_face_day_date(const ui_snapshot_t *st, uint8_t disp_hr,
                                 uint32_t now_ms, bool blink_on) {
    static const char *const DOW3[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    char line[16];
    if (((now_ms / 1000u) % 6u) < 4u) {
        snprintf(line, sizeof(line), "%u:%02u", disp_hr, st->min);
        text_to_fb(fb, line);
        draw_bell_alarm_badge(fb, 31, 2, st, now_ms, blink_on);
    } else {
        uint8_t di = (st->day >= 1u && st->day <= 7u) ? (uint8_t)(st->day - 1u) : 0u;
        snprintf(line, sizeof(line), "%s %02u", DOW3[di], st->date);
        text_to_fb(fb, line);
        if (st->settings.al1_en) fb_put(fb, 39, 7);
        if (st->settings.al2_en) fb_put(fb, 37, 7);
        if (st->ext.al3_en)      fb_put(fb, 35, 7);
    }
    max7219_flush(fb);
}

// Face 6: WORDISH — Human-friendly minimal half-word clock
__attribute__((noinline))
static void render_face_wordish(const ui_snapshot_t *st, uint8_t disp_hr,
                                uint32_t now_ms, bool blink_on) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    char line[16];
    uint8_t next_h = disp_hr;
    if (st->min == 45u) {
        next_h = st->settings.fmt_24h ? (uint8_t)((disp_hr + 1u) % 24u) : (uint8_t)((disp_hr % 12u) + 1u);
    }
    if (st->min == 0u)       snprintf(line, sizeof(line), "%u OCK", disp_hr);
    else if (st->min == 15u) snprintf(line, sizeof(line), "QTR %u", disp_hr);
    else if (st->min == 30u) snprintf(line, sizeof(line), "HLF %u", disp_hr);
    else if (st->min == 45u) snprintf(line, sizeof(line), "15T %u", next_h);
    else                     snprintf(line, sizeof(line), "%u:%02u", disp_hr, st->min);
    text_to_fb(fb, line);
    if (st->min != 0u && st->min != 15u && st->min != 30u && st->min != 45u) {
        draw_bell_alarm_badge(fb, 31, 2, st, now_ms, blink_on);
    } else {
        if (st->settings.al1_en) fb_put(fb, 39, 7);
        if (st->settings.al2_en) fb_put(fb, 37, 7);
        if (st->ext.al3_en)      fb_put(fb, 35, 7);
    }
    max7219_flush(fb);
}

// Face 7: NEON PULSE — HH:MM with 1 Hz SQW-synced bottom pulse wave
__attribute__((noinline))
static void render_face_neon_pulse(const ui_snapshot_t *st, uint8_t disp_hr,
                                   uint32_t now_ms, bool blink_on) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    char hm[8];
    snprintf(hm, sizeof(hm), "%02u:%02u", disp_hr, st->min);
    int x = 1;
    for (int i = 0; hm[i] != '\0'; i++) {
        if (hm[i] == ':') {
            fb_put(fb, x, 2); fb_put(fb, x, 4);
            x += 2;
        } else {
            fb_draw_char5x7(fb, x, 0, hm[i]);
            x += 6;
        }
    }
    draw_bell_alarm_badge(fb, 30, 1, st, now_ms, blink_on);
    // Row 7: sweeping ECG blip synced to DS3231 1 Hz edge (flat in Smart night mode)
    bool night_quiet = EXT_GET_SMART(st->ext) && is_night_window(st->hour, st->min);
    if (night_quiet || !st->usb_present) {
        for (int c = 0; c < 40; c += 2) fb_put(fb, c, 7);
    } else {
        int32_t age = (int32_t)(now_ms - st->sqw_edge_ms);
        if (age < 0) age = 0;
        uint32_t hb = st->sqw_locked ? ((uint32_t)age % 1000u) : (now_ms % 1000u);
        int head = (int)((hb * 40u) / 1000u);
        for (int c = 0; c < 40; c++) {
            int d = head - c;
            if (d < 0) d += 40;
            if (d == 0 || d == 1 || d == 3) fb_put(fb, c, 7);
        }
    }
    max7219_flush(fb);
}

// 4-in-1 bar-graph live PC telemetry dashboard on 40x8 (C:bar, R:bar, D:bar, N:dn/up)
__attribute__((noinline))
static void render_sys_stats_4q(const sys_stats_t *s) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    // Subtle colon dot helper at (x, y) — actually a single clean midpoint pixel
    // Top-Left (x=0..18, y=0..3): C + CPU bar (row 1) & GPU bar (row 2)
    draw_mini_lbl_3x4(fb, 0, 0, 0);
    int cb = (int)((s->cpu_pct * 14u + 50u) / 100u);
    if (s->cpu_pct > 0u && cb == 0) cb = 1;
    if (cb > 14) cb = 14;
    for (int i = 0; i < cb; i++) fb_put(fb, 5 + i, 1);
    int gb = (int)((s->gpu_pct * 14u + 50u) / 100u);
    if (s->gpu_pct > 0u && gb == 0) gb = 1;
    if (gb > 14) gb = 14;
    for (int i = 0; i < gb; i++) fb_put(fb, 5 + i, 2);
    // Subtle end-tick marker so full scale is obvious
    fb_put(fb, 18, 2);

    // Top-Right (x=21..39, y=0..3): R + 14-px RAM bar
    draw_mini_lbl_3x4(fb, 21, 0, 1);
    int rb = (int)((s->ram_pct * 14u + 50u) / 100u);
    if (s->ram_pct > 0u && rb == 0) rb = 1;
    if (rb > 14) rb = 14;
    for (int i = 0; i < rb; i++) { fb_put(fb, 26 + i, 1); fb_put(fb, 26 + i, 2); }
    fb_put(fb, 39, 2);

    // Bottom-Left (x=0..18, y=4..7): D + 14-px Disk bar (all drives aggregated)
    draw_mini_lbl_3x4(fb, 0, 4, 2);
    int db = (int)((s->disk_pct * 14u + 50u) / 100u);
    if (s->disk_pct > 0u && db == 0) db = 1;
    if (db > 14) db = 14;
    for (int i = 0; i < db; i++) { fb_put(fb, 5 + i, 5); fb_put(fb, 5 + i, 6); }
    fb_put(fb, 18, 6);

    // Bottom-Right (x=21..39, y=4..7): N + 2 live 14-px bars (row 5 = down, row 6 = up)
    draw_mini_lbl_3x4(fb, 21, 4, 3);
    int dnb = (s->down_kbps == 0u) ? 0 : (s->down_kbps < 50u ? 1 : (s->down_kbps < 256u ? 3 : (s->down_kbps < 1024u ? 5 : (s->down_kbps < 4096u ? 8 : (s->down_kbps < 16384u ? 11 : 14)))));
    int upb = (s->up_kbps   == 0u) ? 0 : (s->up_kbps   < 50u ? 1 : (s->up_kbps   < 256u ? 3 : (s->up_kbps   < 1024u ? 5 : (s->up_kbps   < 4096u ? 8 : (s->up_kbps   < 16384u ? 11 : 14)))));
    for (int i = 0; i < dnb; i++) fb_put(fb, 26 + i, 5);
    for (int i = 0; i < upb; i++) fb_put(fb, 26 + i, 6);
    fb_put(fb, 39, 6);

    max7219_flush(fb);
}

typedef struct { uint8_t (*fb)[8]; int x0; } fx_ctx_t;
// Draws 4x4 bell icon + 3x4 alarm digit ('1'/'2'/'3') at (x0, y0)
static void draw_bell_alarm_badge_4h(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0,
                                     const ui_snapshot_t *st, uint32_t now_ms, bool blink_on) {
    uint8_t aid = get_display_alarm_id(st, now_ms);
    if (aid == 0u) return;

    bool any_ring = (st->alarm_ringing >= 1u && st->alarm_ringing <= 3u);
    bool show_bell = any_ring ? blink_on : is_alarm_vis(st, aid, now_ms, blink_on);
    if (show_bell) {
        // 4x4 bell body (tapered .##. top on rows 0..1, full #### base on row 2)
        for (int r = 0; r <= 1; r++) {
            fb_put(fb, x0 + 1, y0 + r); fb_put(fb, x0 + 2, y0 + r);
        }
        for (int c = 0; c < 4; c++) fb_put(fb, x0 + c, y0 + 2);
        static const uint8_t CLAPPER_SWING[6] = {0, 1, 2, 3, 2, 1};
        int clapper_x = any_ring ? CLAPPER_SWING[(now_ms / 110u) % 6u] : 1;
        fb_put(fb, x0 + clapper_x, y0 + 3);
    }

    if (is_alarm_vis(st, aid, now_ms, blink_on)) {
        draw_mini_digit_3x4(fb, x0 + 5, y0, aid);
    }
}

static void moon_put_fb(int x, int y, void *ctx) {
    uint8_t (*fb)[8] = (uint8_t (*)[8])ctx;
    if (x >= 0 && x < MAX7219_NUM_MODULES * 8 && y >= 0 && y < 8) {
        set_px(fb[x / 8], x % 8, y);
    }
}

/* Draws a 3x3 lunar phase icon centered at (cx, cy) synced with moon_phase_q8. */
static void draw_moon_3x3(uint8_t fb[MAX7219_NUM_MODULES][8], int cx, int cy,
                          uint8_t phase_q8, bool star_on) {
    static const uint8_t M3[8][3] = {
        {0x02, 0x00, 0x02}, /* 0 New Moon: top & bottom dim rim */
        {0x03, 0x01, 0x03}, /* 1 Waxing Crescent: right arc */
        {0x03, 0x03, 0x03}, /* 2 First Quarter: right 2 cols */
        {0x03, 0x07, 0x03}, /* 3 Waxing Gibbous */
        {0x07, 0x07, 0x07}, /* 4 Full Moon: solid 3x3 disc */
        {0x06, 0x07, 0x06}, /* 5 Waning Gibbous */
        {0x06, 0x06, 0x06}, /* 6 Last Quarter: left 2 cols */
        {0x06, 0x04, 0x06}, /* 7 Waning Crescent: left arc */
    };
    uint8_t oct = (uint8_t)(((uint8_t)(phase_q8 + 16u) >> 5) & 7u);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            if (M3[oct][r] & (1u << (2 - c))) {
                int px = cx + c - 1, py = cy + r - 1;
                if (px >= 0 && px < MAX7219_NUM_MODULES * 8 && py >= 0 && py < 8)
                    set_px(fb[px / 8], px % 8, py);
            }
        }
    }
    if (star_on && (oct == 0u || oct == 1u || oct == 7u)) {
        int sx = cx + ((oct == 7u) ? 1 : ((oct == 1u) ? -1 : 0));
        int sy = cy;
        if (sx >= 0 && sx < MAX7219_NUM_MODULES * 8 && sy >= 0 && sy < 8)
            set_px(fb[sx / 8], sx % 8, sy);
    }
}

static void fx_put_clock(int x, int y, void *ctx) {
    fx_ctx_t *k = (fx_ctx_t *)ctx;
    int gx = k->x0 + x;
    if (gx >= 0 && gx < MAX7219_NUM_MODULES * 8 && y >= 0 && y < 8) set_px(k->fb[gx / 8], gx % 8, y);
}

static uint8_t fx_resolve(const ui_snapshot_t *st, bool hour_changed, bool midnight, uint32_t *seed) {
    uint8_t x = (uint8_t)EXT_GET_FX_EXT(st->ext);
    if (x >= 1u && x <= 15u) return x;
    if (x == FXX_SHUFFLE) {
        *seed = (*seed) * 1664525u + 1013904223u;
        return (uint8_t)(1u + ((*seed >> 16) % 15u));
    }
    if (x == FXX_HOUR_SPECIAL) {
        if (midnight) return FXX_TANK;
        if (hour_changed) return FXX_MORPH;
        return FXX_DISSOLVE;
    }
    return 0u;
}

/* Odometer glyph adapters: ctx points to uint8_t fb[MAX7219_NUM_MODULES][8]. */
__attribute__((unused))
static void odo_g_bold(char ch, int x, int y, int clip_y0, int clip_y1, void *ctx) {
    if (ch < '0' || ch > '9') return;
    uint8_t (*fb)[8] = (uint8_t (*)[8])ctx;
    const uint8_t *cols = font_bold7x8_digit((uint8_t)(ch - '0'));
    for (int c = 0; c < 7; c++) {
        int gx = x + c;
        if (gx < 0 || gx >= MAX7219_NUM_MODULES * 8) continue;
        for (int r = 0; r < 8; r++) {
            int gy = y + r;
            if (gy < clip_y0 || gy >= clip_y1) continue;
            if (cols[c] & (1u << r)) set_px(fb[gx / 8], gx % 8, gy);
        }
    }
}

__attribute__((unused))
static void odo_g_5x7(char ch, int x, int y, int clip_y0, int clip_y1, void *ctx) {
    if (ch == ' ') return;
    uint8_t (*fb)[8] = (uint8_t (*)[8])ctx;
    const uint8_t *cols = NULL;
    uint8_t gw = font5x7_get_glyph(ch, &cols);
    for (int c = 0; c < (int)gw; c++) {
        int gx = x + c;
        if (gx < 0 || gx >= MAX7219_NUM_MODULES * 8) continue;
        for (int r = 0; r < 7; r++) {
            int gy = y + r;
            if (gy < clip_y0 || gy >= clip_y1) continue;
            if (cols[c] & (1u << r)) set_px(fb[gx / 8], gx % 8, gy);
        }
    }
}

// Draw text string s into the 40x8 framebuffer using proportional 5x7 font.
static void text_to_fb(uint8_t fb[MAX7219_NUM_MODULES][8], const char *s) {
    if (!s) return;
    int total_w = font5x7_measure_text(s);
    int x = (total_w < 40) ? ((40 - total_w) / 2) : 0;
    for (int i = 0; s[i] != '\0' && x < 40; i++) {
        const uint8_t *cols = NULL;
        uint8_t gw = font5x7_get_glyph(s[i], &cols);
        for (int c = 0; c < (int)gw && x < 40; c++, x++) {
            for (int r = 0; r < 7; r++) {
                if (cols[c] & (1u << r)) set_px(fb[x / 8], x % 8, r);
            }
        }
        x++;
    }
}

static uint16_t edit_roll_dur(const ui_snapshot_t *st, uint32_t now_ms, uint32_t last_rep_ms) {
    if (!st->usb_present) return 0u;
    return ((uint32_t)(now_ms - last_rep_ms) < 200u) ? anim_scale_dur(ODO_REPEAT_DUR_MS) : anim_scale_dur(ODO_EDIT_DUR_MS);
}

static void draw_odo_text(odo_row_t *r, const char *s, int8_t dir,
                          uint32_t now_ms, uint16_t dur, bool snap,
                          int8_t blank_from, int8_t blank_to) {
    if (snap || dur == 0u) odo_row_init(r, s);
    else odo_row_set(r, s, dir, now_ms, dur, 0u, false);
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    int total_w = font5x7_measure_text(s);
    int x = (total_w < 40) ? ((40 - total_w) / 2) : 0;
    for (uint8_t i = 0; i < r->n && x < 40; i++) {
        const uint8_t *cols = NULL;
        uint8_t gw = font5x7_get_glyph(r->c[i].to, &cols);
        bool blank = (blank_from >= 0 && (int)i >= blank_from && (int)i <= blank_to);
        if (!blank) odo_cell_draw(&r->c[i], x, 0, 7, 7 + ODO_GAP_ROWS, now_ms, odo_g_5x7, fb);
        x += (int)gw + 1;
    }
    max7219_flush(fb);
}

// Renders a 7x8 thick clock digit sliding vertically upward (step 0 = settled, 1..7 = moving)
static void draw_digit_slide(uint8_t mod_fb[8], int start_col,
                             int8_t old_d, int8_t new_d, uint8_t step) {
    const uint8_t *old_cols = (old_d >= 0) ? font_bold7x8_digit((uint8_t)old_d) : NULL;
    const uint8_t *new_cols = (new_d >= 0) ? font_bold7x8_digit((uint8_t)new_d) : NULL;

    for (int c = 0; c < 7; c++) {
        for (int r = 0; r < 8; r++) {
            bool px = false;
            if (step == 0 || step >= 8) {
                px = new_cols && ((new_cols[c] & (1u << r)) != 0);
            } else {
                int split = 8 - (int)step;
                if (r < split) {
                    int src_r = r + (int)step;
                    px = old_cols && (src_r < 8) && ((old_cols[c] & (1u << src_r)) != 0);
                } else {
                    int src_r = r - split;
                    px = new_cols && (src_r >= 0) && ((new_cols[c] & (1u << src_r)) != 0);
                }
            }
            if (px) set_px(mod_fb, start_col + c, r);
        }
    }
}

// Return true during the Smart Clock night window (APP_NIGHT_START_HOUR..END).
static bool is_night_window(uint8_t hour, uint8_t min) {
    return (hour >= APP_NIGHT_START_HOUR) ||
           (hour < APP_NIGHT_END_HOUR) ||
           (hour == APP_NIGHT_END_HOUR && min < APP_NIGHT_END_MIN);
}

// Compute target USB hardware brightness (0x00..0x0F) using manual or 4-zone circadian AUTO.
static uint8_t compute_usb_brightness_val(uint8_t brt_setting, uint8_t smart_mode, uint8_t hour, uint8_t min) {
    // Fixed brightness override from user settings (1..16 -> hw 0x00..0x0F)
    if (brt_setting > 0) {
        return (uint8_t)(brt_setting - 1u);
    }
    // Smart Clock OFF: steady daytime brightness 24/7 on USB
    if (!smart_mode) {
        return APP_AUTO_BRT_DAY;
    }
    // 4-zone circadian AUTO schedule
    uint16_t hm = (uint16_t)hour * 60u + min;
    if (hm >= 23u * 60u || hm < 6u * 60u + 30u) return APP_AUTO_BRT_NIGHT;   // 23:00-06:29
    if (hm < 9u * 60u)                          return APP_AUTO_BRT_DAWN;    // 06:30-08:59
    if (hm < 19u * 60u + 30u)                   return APP_AUTO_BRT_DAY;     // 09:00-19:29
    return APP_AUTO_BRT_EVENING;                                             // 19:30-22:59
}

static uint8_t compute_usb_brightness(const ui_snapshot_t *state) {
    return compute_usb_brightness_val(state->settings.brightness, (uint8_t)EXT_GET_SMART(state->ext),
                                      state->hour, state->min);
}

// Returns true if AL1 or AL2 will ring within 1..3 minutes (USB + Smart Clock ON)
static bool is_pre_alarm_sunrise(const ui_snapshot_t *st) {
    if (!st->usb_present || !EXT_GET_SMART(st->ext) || st->alarm_ringing != 0) return false;
    int32_t cur_m = (int32_t)st->hour * 60 + st->min;
    if (st->settings.al1_en) {
        int32_t diff = ((int32_t)st->settings.al1_hour * 60 + st->settings.al1_min - cur_m + 1440) % 1440;
        if (diff >= 1 && diff <= 3) return true;
    }
    if (st->settings.al2_en) {
        int32_t diff = ((int32_t)st->settings.al2_hour * 60 + st->settings.al2_min - cur_m + 1440) % 1440;
        if (diff >= 1 && diff <= 3) return true;
    }
    return false;
}

// Polls ADC0/ADC2 with debounce, deadband hold, and hold-to-repeat + velocity on UP/DOWN/AUTO
static ui_btn_t poll_keypad(uint32_t now_ms, uint16_t r1, uint16_t r2,
                            bool *is_repeat, bool *power_held,
                            bool *menu_held, bool *input_held, bool *down_held,
                            bool *key_fault, uint8_t *step_size,
                            ui_btn_t *tap, ui_btn_t *hold) {
    static ui_btn_t stable = BTN_NONE, cand = BTN_NONE;
    static uint8_t cnt = 0;
    static uint32_t next_rep_ms = 0;
    static uint32_t press_start_ms = 0;
    static bool hold_fired = false;

    *is_repeat = false;
    *step_size = 1u;
    *tap = BTN_NONE;
    *hold = BTN_NONE;

    static key1_id_t p1 = KEY1_IDLE;
    static key2_id_t p2 = KEY2_IDLE;
    p1 = keypad_decode_key1(r1, p1);
    p2 = keypad_decode_key2(r2, p2);

    ui_btn_t raw_btn = BTN_NONE;
    if (p1 == KEY1_MENU)       raw_btn = BTN_MENU;
    else if (p1 == KEY1_AUTO)  raw_btn = BTN_AUTO;
    else if (p1 == KEY1_DOWN)  raw_btn = BTN_DOWN;
    else if (p2 == KEY2_POWER) raw_btn = BTN_POWER;
    else if (p2 == KEY2_UP)    raw_btn = BTN_UP;
    else if (p2 == KEY2_INPUT) raw_btn = BTN_INPUT;

    ui_btn_t evt = BTN_NONE;
    if (raw_btn != stable) {
        if (raw_btn == cand) {
            if (++cnt >= APP_KEY_DEBOUNCE_SAMPLES) {
                if (stable != BTN_NONE && !hold_fired) *tap = stable;
                stable = raw_btn;
                cnt = 0;
                press_start_ms = now_ms;
                hold_fired = false;
                next_rep_ms = now_ms + APP_KEY_REPEAT_DELAY_MS;
                evt = stable;
            }
        } else {
            cand = raw_btn;
            cnt = 1;
        }
    } else {
        cnt = 0;
        uint32_t hms = (stable == BTN_MENU) ? 2000u : (stable == BTN_INPUT) ? 1000u : (stable == BTN_UP) ? 800u : 0u;
        if (hms && !hold_fired && (uint32_t)(now_ms - press_start_ms) >= hms) { hold_fired = true; *hold = stable; }
        if ((stable == BTN_UP || stable == BTN_DOWN || stable == BTN_AUTO) &&
            (int32_t)(now_ms - next_rep_ms) >= 0) {
            next_rep_ms = now_ms + ((stable == BTN_AUTO) ? APP_AUTO_REPEAT_RATE_MS : APP_KEY_REPEAT_RATE_MS);
            *is_repeat = true;
            if ((stable == BTN_UP || stable == BTN_DOWN) &&
                (uint32_t)(now_ms - press_start_ms) >= 1000u) {
                *step_size = 5u;
            }
            evt = stable;
        }
    }
    bool stuck = (stable != BTN_NONE) && ((uint32_t)(now_ms - press_start_ms) >= 20000u);
    *key_fault  = stuck;
    *power_held = !stuck && (stable == BTN_POWER);
    *menu_held  = !stuck && (stable == BTN_MENU);
    *input_held = !stuck && (stable == BTN_INPUT);
    *down_held  = !stuck && (stable == BTN_DOWN);
    if (stuck) {
        *tap = BTN_NONE;
        *hold = BTN_NONE;
        *is_repeat = false;
        return BTN_NONE;
    }
    return evt;
}

static uint8_t days_in_month(uint16_t y, uint8_t m) {
    static const uint8_t dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 31;
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) return 29;
    return dm[m - 1];
}

// Sends a spinlock-protected command into the 8-slot ring buffer (Core 1 -> Core 0)
static void send_cmd(shared_state_t *shared, spin_lock_t *lock,
                     core_cmd_type_t cmd, uint8_t p1, uint8_t p2, uint8_t p3,
                     const clock_settings_t *cfg) {
    uint32_t irq = spin_lock_blocking(lock);
    uint8_t next = (uint8_t)((shared->cmd_head + 1u) % CORE_CMD_QUEUE_SIZE);
    if (next != shared->cmd_tail) {
        shared->cmd_q[shared->cmd_head].cmd = cmd;
        shared->cmd_q[shared->cmd_head].p1  = p1;
        shared->cmd_q[shared->cmd_head].p2  = p2;
        shared->cmd_q[shared->cmd_head].p3  = p3;
        if (cfg) shared->cmd_q[shared->cmd_head].settings = *cfg;
        shared->cmd_head = next;
    }
    spin_unlock(lock, irq);
}

static void send_scores_cmd(shared_state_t *shared, spin_lock_t *lock, const game_scores_t *sc) {
    uint32_t irq = spin_lock_blocking(lock);
    uint8_t next = (uint8_t)((shared->cmd_head + 1u) % CORE_CMD_QUEUE_SIZE);
    if (next != shared->cmd_tail) {
        shared->cmd_q[shared->cmd_head].cmd = CORE_CMD_SAVE_SCORES;
        if (sc) shared->cmd_q[shared->cmd_head].scores = *sc;
        shared->cmd_head = next;
    }
    spin_unlock(lock, irq);
}

static void send_ext_cmd(shared_state_t *shared, spin_lock_t *lock, const ext_settings_t *ext) {
    uint32_t irq = spin_lock_blocking(lock);
    uint8_t next = (uint8_t)((shared->cmd_head + 1u) % CORE_CMD_QUEUE_SIZE);
    if (next != shared->cmd_tail) {
        shared->cmd_q[shared->cmd_head].cmd = CORE_CMD_SAVE_EXT;
        if (ext) shared->cmd_q[shared->cmd_head].ext = *ext;
        shared->cmd_head = next;
    }
    spin_unlock(lock, irq);
}

// Sends a non-blocking audio cue in its own dedicated slot (never drops commands)
static void send_audio_cue(shared_state_t *shared, spin_lock_t *lock, audio_cue_t cue) {
    uint32_t irq = spin_lock_blocking(lock);
    shared->pending_cue = cue;
    spin_unlock(lock, irq);
}

// Handshakes exclusive ownership of I2C0/GP7/GP8 from Core 0 during hw_selftest_run()
static void run_selftest_with_yield(shared_state_t *shared, spin_lock_t *lock) {
    max7219_set_shutdown(false); // Ensure matrix is awake even if CLI TEST arrived during sleep
    max7219_set_intensity_cap(0x0Fu);
    uint32_t irq = spin_lock_blocking(lock);
    shared->core1_req_bus_yield = true;
    spin_unlock(lock, irq);

    while (true) {
        irq = spin_lock_blocking(lock);
        bool yielded = shared->core0_bus_yielded;
        spin_unlock(lock, irq);
        if (yielded) break;
        sleep_ms(5);
    }

    (void)hw_selftest_run();
    max7219_invalidate_cache();

    irq = spin_lock_blocking(lock);
    shared->core1_req_bus_yield = false;
    spin_unlock(lock, irq);
}

// Renders a 7x8 thick clock digit using selectable FX (0=ROLL, 1=DROP, 2=RAIN, 3=WIPE)
static void draw_digit_fx(uint8_t mod_fb[8], int start_col,
                          int8_t old_d, int8_t new_d, uint8_t step, uint8_t fx) {
    const uint8_t *old_cols = (old_d >= 0) ? font_bold7x8_digit((uint8_t)old_d) : NULL;
    const uint8_t *new_cols = (new_d >= 0) ? font_bold7x8_digit((uint8_t)new_d) : NULL;

    if (step == 0 || fx == 0 || (fx != 2 && step >= 8) || step >= 11) {
        draw_digit_slide(mod_fb, start_col, old_d, new_d, step);
        return;
    }
    if (fx == 1) { // DROP: old falls out down, new drops in from top
        for (int c = 0; c < 7; c++) {
            for (int r = 0; r < 8; r++) {
                if (step < 4) {
                    int nr = r + (int)step * 2;
                    if (nr >= 0 && nr < 8 && old_cols && (old_cols[c] & (1u << r))) set_px(mod_fb, start_col + c, nr);
                } else {
                    int nr = r - (8 - (int)step) * 2;
                    if (nr >= 0 && nr < 8 && new_cols && (new_cols[c] & (1u << r))) set_px(mod_fb, start_col + c, nr);
                }
            }
        }
    } else if (fx == 2) { // RAIN: staggered column curtain
        for (int c = 0; c < 7; c++) {
            int cs = (int)step - (c >> 1);
            if (cs < 0) cs = 0;
            if (cs > 8) cs = 8;
            int split = 8 - cs;
            for (int r = 0; r < 8; r++) {
                bool px = false;
                if (r < split) {
                    int sr = r + cs;
                    px = old_cols && (sr < 8) && ((old_cols[c] & (1u << sr)) != 0);
                } else {
                    int sr = r - split;
                    px = new_cols && (sr >= 0) && ((new_cols[c] & (1u << sr)) != 0);
                }
                if (px) set_px(mod_fb, start_col + c, r);
            }
        }
    } else { // WIPE: horizontal scanline curtain with bright leading column
        int cut = (int)step;
        if (cut > 7) cut = 7;
        for (int c = 0; c < 7; c++) {
            const uint8_t *src = (c < cut) ? new_cols : old_cols;
            if (c == cut) {
                for (int r = 1; r < 7; r++) set_px(mod_fb, start_col + c, r);
            } else if (src) {
                for (int r = 0; r < 8; r++) if (src[c] & (1u << r)) set_px(mod_fb, start_col + c, r);
            }
        }
    }
}

// Blits a 7x8 digit (with ROLL/DROP/RAIN/WIPE FX) at an arbitrary global X (0..39)
__attribute__((noinline))
static void draw_digit_fx_gx(uint8_t fb[MAX7219_NUM_MODULES][8], int gx,
                             int8_t old_d, int8_t new_d, uint8_t step, uint8_t fx) {
    uint8_t tmp[8] = {0};
    draw_digit_fx(tmp, 0, old_d, new_d, step, fx);
    for (int r = 0; r < 8; r++) {
        uint8_t row = tmp[r];
        if (!row) continue;
        for (int c = 0; c < 7; c++) {
            if (row & (uint8_t)(0x80u >> c)) fb_put(fb, gx + c, r);
        }
    }
}

__attribute__((noinline))
static void render_clock_screen(const ui_snapshot_t *st,
                                int8_t old_d[4], const int8_t new_d[4],
                                const uint8_t slide_step[4],
                                uint8_t wave_frame, uint32_t now_ms, bool blink_on,
                                bool tmr_run, uint32_t tmr_rem_ms, uint32_t tmr_set_sec,
                                bool snap,
                                uint8_t fx_cur[4], const uint32_t fx_t0[4],
                                const uint16_t fx_dur[4], uint32_t fx_seed) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    // Module [0]: Top-left = 3x3 AC wave (USB) / battery (bat, blinks 0.5 Hz if >= 180 min)
    bool show_pwr = st->usb_present || (st->cum_bat_min < 180u) || (((now_ms / 1000u) & 1u) == 0);
    if (show_pwr) {
        const uint8_t *icon = st->usb_present ? AC_WAVE_3X3[wave_frame & 3u] : BAT_3X3;
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                if (icon[r] & (1u << (2 - c))) set_px(fb[0], c, r);
            }
        }
    }

    bool any_alarm = is_alarm_active(st, 1u) || is_alarm_active(st, 2u) || is_alarm_active(st, 3u);
    bool show_tmr_bar = tmr_run && tmr_set_sec > 0;
    if (!st->settings.fmt_24h) {
#if APP_AMPM_ICON
        bool is_pm = (st->hour >= 12);
        bool anim_ok = st->usb_present && !(st->ext.smart_mode && is_night_window(st->hour, st->min));
        int ry = any_alarm ? 0 : 1;
        if (!is_pm) {
            /* Sun (AM): solid center dot + 4 rays alternating '+' and 'x' */
            bool diag = anim_ok && (((now_ms / 800u) & 1u) != 0);
            set_px(fb[0], 6, ry + 1);
            if (!diag) {
                set_px(fb[0], 6, ry);     set_px(fb[0], 6, ry + 2);
                set_px(fb[0], 5, ry + 1); set_px(fb[0], 7, ry + 1);
            } else {
                set_px(fb[0], 5, ry);     set_px(fb[0], 7, ry);
                set_px(fb[0], 5, ry + 2); set_px(fb[0], 7, ry + 2);
            }
        } else {
            /* Moon (PM): 3x3 real Meeus lunar phase + twinkling star */
            uint8_t pq = moon_phase_q8(st->year, st->month, st->date, st->hour, st->min, st->sec);
            bool star_on = !anim_ok || (((now_ms / 1000u) & 1u) == 0);
            draw_moon_3x3(fb, 6, ry + 1, pq, star_on);
        }
        if (!any_alarm) {
            if (show_tmr_bar) {
                uint32_t total_ms = tmr_set_sec * 1000u;
                int lit = (int)((tmr_rem_ms * 8u + total_ms - 1u) / total_ms);
                if (lit > 8) lit = 8;
                for (int c = 0; c < lit; c++) set_px(fb[0], c, 6);
            }
        } else {
            // If timer is also running, alternate rows 4..7 every 2s so nothing clips
            if (show_tmr_bar && (((now_ms / 2000u) & 1u) != 0) && st->alarm_ringing == 0) {
                uint32_t total_ms = tmr_set_sec * 1000u;
                int lit = (int)((tmr_rem_ms * 8u + total_ms - 1u) / total_ms);
                if (lit > 8) lit = 8;
                for (int c = 0; c < lit; c++) set_px(fb[0], c, 6);
            } else {
                draw_bell_alarm_badge_4h(fb, 0, 4, st, now_ms, blink_on);
            }
        }
#else
        if (!any_alarm) {
            // Reclaim bottom half: larger 4x5 A/P glyph + optional timer bar on row 6
            const uint8_t *ap = font_bold7x8_ampm((st->hour >= 12) ? 'P' : 'A');
            for (int c = 0; c < 4; c++) {
                for (int r = 0; r < 5; r++) {
                    if (ap[c] & (1u << r)) set_px(fb[0], 4 + c, r);
                }
            }
            if (show_tmr_bar) {
                uint32_t total_ms = tmr_set_sec * 1000u;
                int lit = (int)((tmr_rem_ms * 8u + total_ms - 1u) / total_ms);
                if (lit > 8) lit = 8;
                for (int c = 0; c < lit; c++) set_px(fb[0], c, 6);
            }
        } else {
            // Crisp 4x4 A/P on rows 0..3 (cols 4..7) + 4x4 Bell & '1'/'2'/'3' on rows 4..7
            const uint8_t *ap4 = AMPM_4X4[(st->hour >= 12) ? 1u : 0u];
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) {
                    if (ap4[r] & (1u << (3 - c))) set_px(fb[0], 4 + c, r);
                }
            }
            // If timer is also running, alternate rows 4..7 every 2s so nothing clips
            if (show_tmr_bar && (((now_ms / 2000u) & 1u) != 0) && st->alarm_ringing == 0) {
                uint32_t total_ms = tmr_set_sec * 1000u;
                int lit = (int)((tmr_rem_ms * 8u + total_ms - 1u) / total_ms);
                if (lit > 8) lit = 8;
                for (int c = 0; c < lit; c++) set_px(fb[0], c, 6);
            } else {
                draw_bell_alarm_badge_4h(fb, 0, 4, st, now_ms, blink_on);
            }
        }
#endif
    } else {
        // 24H mode: full 4x5 bell + 3x5 digit on rows 3..7; timer bar on row 2 when active
        if (show_tmr_bar) {
            uint32_t total_ms = tmr_set_sec * 1000u;
            int lit = (int)((tmr_rem_ms * 8u + total_ms - 1u) / total_ms);
            if (lit > 8) lit = 8;
            for (int c = 0; c < lit; c++) set_px(fb[0], c, 2);
        }
        draw_bell_alarm_badge(fb, 0, 3, st, now_ms, blink_on);
    }

    // Modules [1..4]: Dynamic width-scaling 7x8 thick digits with lub-dub heartbeat colon
    uint8_t raw_dfx = (uint8_t)EXT_GET_DIGIT_FX(st->ext);
    static odo_row_t clk_odo;
    static bool clk_odo_init = false;
    static uint8_t clk_odo_face = 0xFF;
    static bool clk_last_three = false;
    bool three_digit = (new_d[0] < 0);
    bool recenter = (three_digit != clk_last_three);
    clk_last_three = three_digit;
    bool do_snap = snap || recenter;

    // 3-digit (12H 1:00..9:59): x=9 (H2), colon=18..19, x=22 (M1), 3px gap, x=32 (M2)
    // 4-digit (10:00..12:59 / 24H): x=8 (H1), x=16 (H2), colon=23..24, x=25 (M1), x=33 (M2)
    const int dx_3[4] = { 8,  9, 22, 32 };
    const int dx_4[4] = { 8, 16, 25, 33 };
    const int *fx_dx = three_digit ? dx_3 : dx_4;
    const int colon_x = three_digit ? 18 : 23;
    const int first_i = three_digit ? 1 : 0;

    bool use_fx_ext = false;
    for (int i = first_i; i < 4; i++) if (fx_cur[i] != 0u) { use_fx_ext = true; break; }

    if (raw_dfx == 4u && !use_fx_ext) {
        char cs[5];
        for (int i = 0; i < 4; i++) {
            cs[i] = (new_d[i] >= 0 && new_d[i] <= 9) ? (char)('0' + new_d[i]) : ' ';
        }
        cs[4] = '\0';
        uint16_t dur = st->usb_present ? anim_scale_dur(ODO_DUR_MS) : 0u;
        if (do_snap || !clk_odo_init || clk_odo_face != EXT_GET_FACE(st->ext) || !st->usb_present) {
            odo_row_init(&clk_odo, cs);
            clk_odo_init = true;
            clk_odo_face = EXT_GET_FACE(st->ext);
        } else {
            odo_row_set(&clk_odo, cs, 1, now_ms, dur, anim_scale_dur(ODO_STAGGER_MS), ODO_OVS_ENABLE);
        }
        for (int i = first_i; i < 4; i++) {
            odo_cell_draw(&clk_odo.c[i], fx_dx[i], 0, 8, 8 + ODO_GAP_ROWS, now_ms, odo_g_bold, fb);
        }
    } else if (!use_fx_ext) {
        clk_odo_init = false;
        uint8_t dfx = raw_dfx & 3u;
        for (int i = first_i; i < 4; i++) {
            draw_digit_fx_gx(fb, fx_dx[i], old_d[i], new_d[i], recenter ? 0u : slide_step[i], dfx);
        }
    } else {
        clk_odo_init = false;
        for (int i = first_i; i < 4; i++) {
            if (fx_cur[i] != 0u && fx_dur[i] > 0u) {
                int32_t e = (int32_t)(now_ms - fx_t0[i]);
                uint16_t p = (e <= 0) ? 0u : ((e >= (int32_t)fx_dur[i]) ? 256u : (uint16_t)(((uint32_t)e * 256u) / fx_dur[i]));
                const uint8_t *oc = (old_d[i] >= 0) ? font_bold7x8_digit((uint8_t)old_d[i]) : NULL;
                const uint8_t *nc = (new_d[i] >= 0) ? font_bold7x8_digit((uint8_t)new_d[i]) : NULL;
                fx_ctx_t k = { fb, fx_dx[i] };
                fx_render(fx_cur[i], oc, nc, p, fx_seed + (uint32_t)i, fx_put_clock, &k);
                if (p >= 256u) { fx_cur[i] = 0u; old_d[i] = new_d[i]; }
            } else {
                draw_digit_fx_gx(fb, fx_dx[i], old_d[i], new_d[i], 0u, 0u);
            }
        }
    }

    bool top_outer = true, top_inner = true, bot_inner = true, bot_outer = true;
    if (st->usb_present) {
        if (EXT_GET_SMART(st->ext) && is_night_window(st->hour, st->min)) {
            // Nighttime zero-motion mode: calm static inner dots
            top_outer = false; bot_outer = false;
        } else {
            int32_t age = (int32_t)(now_ms - st->sqw_edge_ms);
            if (age < 0) age = 0;
            uint32_t hb = st->sqw_locked ? ((uint32_t)age % 1000u) : (now_ms % 1000u);
            if (hb < 120u) {
                // lub
            } else if (hb < 210u) {
                top_outer = false; bot_outer = false;
            } else if (hb < 330u) {
                // dub
            } else if (hb < 460u) {
                top_inner = false; bot_inner = false;
            } else {
                top_outer = top_inner = bot_inner = bot_outer = false;
            }
        }
    }
    if (top_outer) { fb_put(fb, colon_x, 1); fb_put(fb, colon_x + 1, 1); }
    if (top_inner) { fb_put(fb, colon_x, 2); fb_put(fb, colon_x + 1, 2); }
    if (bot_inner) { fb_put(fb, colon_x, 5); fb_put(fb, colon_x + 1, 5); }
    if (bot_outer) { fb_put(fb, colon_x, 6); fb_put(fb, colon_x + 1, 6); }

    max7219_flush(fb);
}

static void render_brt_hud(int8_t old_t, int8_t new_t, uint8_t step_t,
                           int8_t old_o, int8_t new_o, uint8_t step_o,
                           uint8_t cur_b) {
    if (cur_b == 0) {
        max7219_draw_text("AUTO");
        return;
    }
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    // Module [0]: 'B' (5x7 centered)
    const uint8_t *b_cols = font5x7_get_cols('B');
    for (int c = 0; c < 5; c++) {
        for (int r = 0; r < 7; r++) {
            if (b_cols[c] & (1u << r)) set_px(fb[0], 1 + c, r);
        }
    }
    // Module [1]: bold ':' indicator
    set_px(fb[1], 3, 2); set_px(fb[1], 4, 2);
    set_px(fb[1], 3, 5); set_px(fb[1], 4, 5);

    // Modules [2..3]: 7x8 sliding brightness digits (tens, ones)
    draw_digit_slide(fb[2], 0, old_t, new_t, step_t);
    draw_digit_slide(fb[3], 0, old_o, new_o, step_o);

    // Module [4]: live vertical level bar (1..8 rows from bottom)
    int rows_lit = (int)((cur_b + 1u) / 2u);
    if (rows_lit < 1) rows_lit = 1;
    if (rows_lit > 8) rows_lit = 8;
    for (int r = 8 - rows_lit; r < 8; r++) {
        for (int c = 2; c <= 5; c++) set_px(fb[4], c, r);
    }

    max7219_flush(fb);
}

static void render_power_stop_bar(uint32_t held_ms) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    int fill = (int)((held_ms * 40u) / ALARM_STOP_HOLD_MS);
    if (fill > 40) fill = 40;
    if (fill < 0) fill = 0;

    for (int x = 0; x < 40; x++) {
        // Outer top & bottom progress rail
        set_px(fb[x / 8], x % 8, 1);
        set_px(fb[x / 8], x % 8, 6);
        // Filled inner bar
        if (x < fill) {
            set_px(fb[x / 8], x % 8, 2);
            set_px(fb[x / 8], x % 8, 3);
            set_px(fb[x / 8], x % 8, 4);
            set_px(fb[x / 8], x % 8, 5);
        }
    }
    max7219_flush(fb);
}

static void render_snooze_anim(uint32_t now_ms) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    uint8_t phase = (uint8_t)((now_ms / 180u) & 7u);
    const uint8_t *big_z = font5x7_get_cols('Z');
    const uint8_t *sm_z  = font5x7_get_cols('z');

    // Three floating Z's rising gently across 40x8
    int y1 = 1 - (int)((phase + 0) % 4) / 2;
    int y2 = 2 - (int)((phase + 2) % 4) / 2;
    int y3 = 1 - (int)((phase + 4) % 4) / 2;

    for (int c = 0; c < 5; c++) {
        for (int r = 0; r < 7; r++) {
            if (big_z[c] & (1u << r)) {
                int dy = y1 + r;
                if (dy >= 0 && dy < 8) set_px(fb[(4 + c) / 8], (4 + c) % 8, dy);
                dy = y3 + r;
                if (dy >= 0 && dy < 8) set_px(fb[(28 + c) / 8], (28 + c) % 8, dy);
            }
            if (sm_z[c] & (1u << r)) {
                int dy = y2 + r;
                if (dy >= 0 && dy < 8) set_px(fb[(17 + c) / 8], (17 + c) % 8, dy);
            }
        }
    }
    max7219_flush(fb);
}

static void fb_set_xy(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < 40 && y >= 0 && y < 8) {
        set_px(fb[x >> 3], x & 7, y);
    }
}

static void fb_draw_char5x7(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0, char ch) {
    const uint8_t *cols = font5x7_get_cols(ch);
    for (int c = 0; c < 5; c++) {
        uint8_t bits = cols[c];
        for (int r = 0; r < 7; r++) {
            if (bits & (1u << r)) fb_set_xy(fb, x0 + c, y0 + r);
        }
    }
}

static void fb_draw_str5x7_tight(uint8_t fb[MAX7219_NUM_MODULES][8], int x0, int y0, const char *s) {
    int x = x0;
    while (*s) {
        char c = *s++;
        if (c == ' ') {
            x += 3;
        } else {
            fb_draw_char5x7(fb, x, y0, c);
            x += 6;
        }
    }
}

// Smooth 4-second USB plugged-in animation ("USB IN" fits cleanly in 40x8)
__attribute__((noinline))
static void render_usb_plug_anim(uint32_t el) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    if (el < 1100u) {
        // Phase 1: Plug slides smoothly into socket + solid charge bar fills
        int px = (el < 650u) ? (-4 + (int)((el * 8u) / 650u)) : 4;
        // Cable tail, body, and prongs
        fb_set_xy(fb, px, 3); fb_set_xy(fb, px, 4);
        for (int x = px + 1; x <= px + 4; x++) {
            for (int y = 1; y <= 6; y++) fb_set_xy(fb, x, y);
        }
        fb_set_xy(fb, px + 5, 2); fb_set_xy(fb, px + 6, 2);
        fb_set_xy(fb, px + 5, 5); fb_set_xy(fb, px + 6, 5);

        // Receptacle bracket at x=12..15
        for (int x = 12; x <= 14; x++) { fb_set_xy(fb, x, 1); fb_set_xy(fb, x, 6); }
        for (int y = 1; y <= 6; y++) fb_set_xy(fb, 15, y);

        // Framed solid charge bar at x=17..39
        for (int x = 17; x <= 39; x++) { fb_set_xy(fb, x, 1); fb_set_xy(fb, x, 6); }
        fb_set_xy(fb, 17, 2); fb_set_xy(fb, 17, 5);
        fb_set_xy(fb, 39, 2); fb_set_xy(fb, 39, 5);
        if (el >= 350u) {
            int fill = (int)(((el - 350u) * 21u) / 750u);
            if (fill > 21) fill = 21;
            for (int x = 18; x < 18 + fill; x++) {
                for (int y = 2; y <= 5; y++) fb_set_xy(fb, x, y);
            }
        }
    } else if (el < 3400u) {
        // Phase 2: Crisp 5x7 lightning bolt (x=1..5) + "USB IN" (x=8..39) + smooth rail pulse
        uint32_t p = el - 1100u;
        // Solid 5x7 lightning bolt at x=1..5, y=0..6
        fb_set_xy(fb, 4, 0);
        fb_set_xy(fb, 3, 1); fb_set_xy(fb, 4, 1);
        fb_set_xy(fb, 2, 2); fb_set_xy(fb, 3, 2);
        fb_set_xy(fb, 1, 3); fb_set_xy(fb, 2, 3); fb_set_xy(fb, 3, 3); fb_set_xy(fb, 4, 3); fb_set_xy(fb, 5, 3);
        fb_set_xy(fb, 3, 4); fb_set_xy(fb, 4, 4);
        fb_set_xy(fb, 2, 5); fb_set_xy(fb, 3, 5);
        fb_set_xy(fb, 2, 6);

        fb_draw_str5x7_tight(fb, 8, 0, "USB IN");

        // Smooth 3-px energy pulse gliding across row 7 under text
        int head = 8 + (int)(((p % 900u) * 32u) / 900u);
        for (int k = 0; k < 3; k++) {
            int gx = head - k;
            if (gx >= 8 && gx <= 39) fb_set_xy(fb, gx, 7);
        }
    } else {
        // Phase 3: Clean symmetric curtain close to clock
        uint32_t p = el - 3400u;
        int wipe = (int)((p * 20u) / 600u);
        if (wipe > 20) wipe = 20;
        for (int x = wipe; x < 40 - wipe; x++) {
            fb_set_xy(fb, x, 3);
            fb_set_xy(fb, x, 4);
        }
        if (wipe < 20) {
            for (int y = 1; y <= 6; y++) {
                fb_set_xy(fb, wipe, y);
                fb_set_xy(fb, 39 - wipe, y);
            }
        }
    }

    max7219_flush(fb);
}

// Smooth 2-second USB detached animation with clean CRT collapse to blackout
__attribute__((noinline))
static void render_usb_unplug_anim(uint32_t el) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    if (el < 1250u) {
        // Phase 1: Clean 5x7 battery icon (x=1..5) + "NO USB" (x=8..39) + draining rail
        fb_set_xy(fb, 2, 0); fb_set_xy(fb, 3, 0); fb_set_xy(fb, 4, 0);
        for (int x = 1; x <= 5; x++) { fb_set_xy(fb, x, 1); fb_set_xy(fb, x, 6); }
        for (int y = 2; y <= 5; y++) { fb_set_xy(fb, 1, y); fb_set_xy(fb, 5, y); }
        if (((el / 220u) & 1u) == 0) {
            fb_set_xy(fb, 2, 5); fb_set_xy(fb, 3, 5); fb_set_xy(fb, 4, 5);
        }

        fb_draw_str5x7_tight(fb, 8, 0, "NO USB");

        int rem = 40 - (int)((el * 40u) / 1250u);
        if (rem < 0) rem = 0;
        for (int x = 0; x < rem; x++) fb_set_xy(fb, x, 7);
    } else if (el < 1700u) {
        // Phase 2: Solid CRT vertical squish toward center rows 3..4
        uint32_t p = el - 1250u;
        int gap = 3 - (int)((p * 3u) / 450u);
        if (gap < 0) gap = 0;
        for (int x = 0; x < 40; x++) {
            fb_set_xy(fb, x, 3 - gap);
            fb_set_xy(fb, x, 4 + gap);
        }
    } else {
        // Phase 3: Solid CRT single-line collapse to center dot and off
        uint32_t p = el - 1700u;
        int half = 20 - (int)((p * 20u) / 300u);
        if (half < 0) half = 0;
        if (p < 270u) {
            for (int x = 20 - half; x < 20 + half; x++) {
                fb_set_xy(fb, x, 3);
                fb_set_xy(fb, x, 4);
            }
            if (half == 0) {
                fb_set_xy(fb, 19, 3); fb_set_xy(fb, 20, 3);
            }
        }
    }

    max7219_flush(fb);
}

static uint32_t fnv1a_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint8_t)(*s++);
        h *= 16777619u;
    }
    return h;
}

static uint8_t s_scroll_speed = 0;   // 0=NORMAL, 1=SLOW, 2=FAST
static bool    s_scroll_marquee = false;

__attribute__((noinline))
static void draw_or_scroll(const char *str, uint32_t now_ms) {
    static uint32_t s_last_hash = 0;
    static uint32_t s_start_ms = 0;
    static uint8_t  s_last_cfg = 0xFFu;

    uint8_t cur_cfg = (uint8_t)((s_scroll_speed & 0x03u) | (s_scroll_marquee ? 0x04u : 0x00u));
    if (!str || str[0] == '\0') { max7219_clear(); return; }
    uint32_t hash = fnv1a_hash(str);
    if (hash != s_last_hash || cur_cfg != s_last_cfg) {
        s_last_hash = hash;
        s_last_cfg = cur_cfg;
        s_start_ms = now_ms;
    }

    int total_w = font5x7_measure_text(str);
    if (total_w <= 40) {
        max7219_draw_text(str);
        return;
    }

    uint32_t px_ms   = (s_scroll_speed == 1u) ? 52u   : (s_scroll_speed == 2u ? 20u  : APP_SCROLL_PX_MS);
    uint32_t lead_ms = (s_scroll_speed == 1u) ? 1500u : (s_scroll_speed == 2u ? 500u : APP_SCROLL_LEAD_MS);
    uint32_t tail_ms = (s_scroll_speed == 1u) ? 1500u : (s_scroll_speed == 2u ? 500u : APP_SCROLL_TAIL_MS);

    int max_off = total_w - 40;
    uint32_t elapsed_ms = now_ms - s_start_ms;
    int pixel_offset_x = 0;
    if (s_scroll_marquee) {
        // Marquee: pause -> continuous scroll left -> gap -> wrap
        int span = total_w + 12;
        uint32_t scroll_ms = (uint32_t)span * px_ms;
        uint32_t cyc_ms = lead_ms + scroll_ms;
        uint32_t ph = elapsed_ms % cyc_ms;
        pixel_offset_x = (ph < lead_ms) ? 0 : (int)((ph - lead_ms) / px_ms);
    } else {
        uint32_t scroll_duration_ms = (uint32_t)max_off * px_ms;
        // Ping-pong (classic Nokia): pause -> scroll left -> pause -> scroll right
        uint32_t cycle_duration_ms = lead_ms + scroll_duration_ms + tail_ms + scroll_duration_ms;
        uint32_t phase_ms = elapsed_ms % cycle_duration_ms;
        if (phase_ms < lead_ms) {
            pixel_offset_x = 0;
        } else if (phase_ms < lead_ms + scroll_duration_ms) {
            pixel_offset_x = (int)((phase_ms - lead_ms) / px_ms);
        } else if (phase_ms < lead_ms + scroll_duration_ms + tail_ms) {
            pixel_offset_x = max_off;
        } else {
            uint32_t back_ms = phase_ms - (lead_ms + scroll_duration_ms + tail_ms);
            int back_px = (int)(back_ms / px_ms);
            pixel_offset_x = (back_px >= max_off) ? 0 : (max_off - back_px);
        }
    }

    uint8_t framebuffer[MAX7219_NUM_MODULES][8] = {0};
    int cur_x = -pixel_offset_x;
    for (int i = 0; str[i] != '\0' && cur_x < 40; i++) {
        const uint8_t *cols = NULL;
        uint8_t w = font5x7_get_glyph(str[i], &cols);
        for (int c = 0; c < (int)w; c++, cur_x++) {
            if (cur_x < 0 || cur_x >= 40) continue;
            for (int row = 0; row < 7; row++) {
                if (cols[c] & (1u << row)) set_px(framebuffer[cur_x / 8], cur_x % 8, row);
            }
        }
        cur_x++; // 1 px inter-glyph gap
    }
    max7219_flush(framebuffer);
}

// Q10 integer ease-out-cubic: elapsed_ms in [0..dur_ms] -> [0..max_px] (zero float)
static uint8_t ease_out_px(uint32_t elapsed_ms, uint32_t dur_ms, uint8_t max_px) {
    if (dur_ms == 0 || elapsed_ms >= dur_ms) return max_px;
    uint32_t inv  = 1024u - (elapsed_ms * 1024u) / dur_ms;
    uint32_t cube = (((inv * inv) >> 10) * inv) >> 10;
    uint32_t p    = 1024u - cube;
    return (uint8_t)((p * max_px + 512u) >> 10);
}

// Non-blocking hardware-intensity fader (zero software PWM)
typedef struct {
    uint8_t  cur;
    uint8_t  target;
    uint16_t step_ms;
    uint32_t next_ms;
    bool     pending_shutdown;
} brt_fader_t;

static void fader_set_target(brt_fader_t *f, uint8_t target, uint16_t step_ms,
                             bool shutdown_when_zero, uint32_t now_ms) {
    f->target = target & 0x0Fu;
    f->step_ms = step_ms;
    f->pending_shutdown = shutdown_when_zero;
    if (step_ms == 0 || f->cur == f->target) {
        f->cur = f->target;
        max7219_set_intensity(f->cur);
        if (shutdown_when_zero && f->cur == 0) {
            max7219_set_shutdown(true);
            f->pending_shutdown = false;
        }
    } else {
        f->next_ms = now_ms + step_ms;
    }
}

static bool fader_tick(brt_fader_t *f, uint32_t now_ms) {
    if (f->cur == f->target) return false;
    if ((int32_t)(now_ms - f->next_ms) < 0) return false;
    f->next_ms = now_ms + f->step_ms;
    if (f->cur < f->target) f->cur++;
    else f->cur--;
    max7219_set_intensity(f->cur);
    if (f->pending_shutdown && f->cur == 0) {
        f->pending_shutdown = false;
        return true; // Caller asserts hardware shutdown
    }
    return false;
}

// Renders a proportional 1-px scrollbar on column 39 for long menus
static void overlay_scrollbar(uint8_t fb[MAX7219_NUM_MODULES][8], uint8_t idx, uint8_t count) {
    if (count <= 1) return;
    int y = (int)(((uint32_t)idx * 6u) / (uint32_t)(count - 1u));
    if (y > 6) y = 6;
    set_px(fb[4], 7, y);
    set_px(fb[4], 7, y + 1);
}

static void draw_text_with_scrollbar(const char *text, uint8_t idx, uint8_t count) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    int total_w = font5x7_measure_text(text);
    int x = (total_w < 40) ? ((40 - total_w) / 2) : 0;
    for (int i = 0; text[i] != '\0' && x < 39; i++) {
        const uint8_t *cols = NULL;
        uint8_t w = font5x7_get_glyph(text[i], &cols);
        for (int c = 0; c < (int)w && x < 39; c++, x++) {
            for (int r = 0; r < 7; r++) {
                if (cols[c] & (1u << r)) set_px(fb[x / 8], x % 8, r);
            }
        }
        x++;
    }
    overlay_scrollbar(fb, idx, count);
    max7219_flush(fb);
}

// Renders a vertical slide transition between two menu strings (dir: +1 = scroll up, -1 = scroll down)
static void blit_text_y(uint8_t fb[MAX7219_NUM_MODULES][8], const char *s, int dy) {
    if (!s) return;
    int w = font5x7_measure_text(s);
    int x = (w < 40) ? (40 - w) / 2 : 0;
    for (int i = 0; s[i] != '\0' && x < 40; i++) {
        const uint8_t *cols = NULL;
        uint8_t gw = font5x7_get_glyph(s[i], &cols);
        odo_g_5x7(s[i], x, dy, 0, 8, fb);
        x += (int)gw + 1;
    }
}
static void render_menu_transition(const char *old_str, const char *new_str, uint8_t step, int8_t dir) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    int s = (int)step;
    blit_text_y(fb, old_str, (dir > 0) ? -s : s);
    blit_text_y(fb, new_str, (dir > 0) ? (8 - s) : (s - 8));
    max7219_flush(fb);
}

static game_btn_t map_game_btn(ui_btn_t b) {
    switch (b) {
        case BTN_UP:    return GB_UP;
        case BTN_DOWN:  return GB_DOWN;
        case BTN_MENU:  return GB_LEFT;
        case BTN_AUTO:  return GB_RIGHT;
        case BTN_INPUT: return GB_OK;
        case BTN_POWER: return GB_BACK;
        default:        return GB_NONE;
    }
}

// Core 1 main loop: 120 Hz active UI/rendering, 10 Hz when display is asleep.
void ui_engine_run(shared_state_t *shared, spin_lock_t *lock) {
    ui_snapshot_t st = {0};
    {
        uint32_t irq0 = spin_lock_blocking(lock);
        st = shared->snap;
        spin_unlock(lock, irq0);
    }
    uint8_t init_b = st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS;
    font_bold7x8_set_style((uint8_t)EXT_GET_FONT(st.ext));
    font5x7_set_style((uint8_t)EXT_GET_FONT(st.ext));
    max7219_init(init_b);

    ui_screen_t screen = VIEW_CLOCK;
    uint8_t top_idx = 0, sub_idx = 0, edit_field = 0, rst_idx = 0;
    uint32_t rst_hold_start_ms = 0;
    bool     rst_holding = false;
    uint32_t rst_done_until_ms = 0;
    uint8_t ed_h = 12, ed_m = 0, ed_y = 26, ed_mo = 12, ed_d = 18;
    clock_settings_t ed_cfg = {0};
    ext_settings_t ed_ext = {0};
    uint32_t input_hold_start_ms = 0;
    bool input_hold_fired = false;
    uint32_t lock_hud_until_ms = 0;
    const char *lock_hud_str = STR_LOCKED;
    uint32_t cancel_hud_until_ms = 0;
    bool sunrise_active = false;
    uint32_t peek_until_ms = 0;
    uint32_t shimmer_start_ms = 0;
    uint8_t  last_shimmer_hr = 0xFF;
    uint32_t lp_pulse_until_ms = 0;
    // 1-touch Quick Timer (long-press INPUT on VIEW_CLOCK)
    static const uint16_t QT_PRESETS_SEC[5] = {300u, 600u, 900u, 1500u, 2700u};
    bool     qt_active = false;
    uint8_t  qt_idx = 0;
    uint32_t qt_commit_ms = 0;
    char     qt_buf[12] = {0};
    bool     show_shuffle = false;
    uint32_t next_shuffle_ms = 0;
    uint32_t shuffle_hud_until_ms = 0;

    // Timer & Stopwatch state
    uint32_t tmr_set_sec = 300u, tmr_rem_ms = 300000u, tmr_last_ms = 0;
    uint32_t tmr_done_ms = 0;
    bool tmr_run = false, tmr_done = false;
    uint32_t sw_elap_ms = 0, sw_last_ms = 0;
    bool sw_run = false;

    game_id_t active_game = GAME_SNAKE;
    uint16_t  game_session_best = 0;
    show_id_t active_show = SHOW_RAIN;

    int8_t cur_d[4] = {-1, -1, -1, -1};
    int8_t old_d[4] = {-1, -1, -1, -1};
    uint8_t slide_step[4] = {0, 0, 0, 0};
    anim_tween_t digit_tw[4] = {0};

    brt_fader_t fader = { .cur = 0, .target = 0, .step_ms = 20, .next_ms = 0, .pending_shutdown = false };
    uint32_t next_tmr_beep_ms = 0;
    absolute_time_t next_frame = get_absolute_time();

    bool prev_usb = true, disp_sleep = false, user_sleep = false, first_frame = true;
    uint32_t bat_start_ms = 0, bat_wake_until_ms = 0, last_input_ms = 0;
    uint32_t usb_anim_start_ms = 0;
    uint8_t  usb_anim_kind = 0; // 0 = none, 1 = plug (4s), 2 = unplug (2s)
    uint32_t brt_hud_until_ms = 0, brt_save_at_ms = 0, saved_hud_until_ms = 0;
    uint32_t snooze_hud_until_ms = 0, off_hud_until_ms = 0;
    uint32_t al_eta_until_ms = 0, snz_off_until_ms = 0;
    char     al_eta_buf[20] = {0};
    uint32_t pwr_stop_start_ms = 0;
    bool pwr_stopping = false;
    bool brt_dirty = false;
    int8_t b_cur_t = -1, b_old_t = -1, b_cur_o = 1, b_old_o = 1;
    uint8_t b_step_t = 0, b_step_o = 0;
    uint32_t b_slide_start_t_ms = 0, b_slide_start_o_ms = 0;
    const char *menu_old_str = NULL, *menu_new_str = NULL;
    char slide_old_buf[64] = {0}, slide_new_buf[64] = {0};
    uint8_t menu_slide_step = 0;
    int8_t menu_slide_dir = 1;
    uint32_t menu_slide_start_ms = 0;
    uint32_t next_anim_ms = 0, next_emi_ms = 0;
    uint8_t  info_page = 0;
    uint32_t info_enter_ms = 0;
    uint8_t  sys_page = 0;
    ui_screen_t info_ret_screen = VIEW_CLOCK;
    uint32_t sky_enter_ms = 0;
    int8_t   sky_hr_off = 0;
    ui_screen_t sky_ret_screen = VIEW_CLOCK;
    ui_screen_t reboot_ret_screen = VIEW_CLOCK;
    bool     power_reboot_armed = false;
    uint32_t power_reboot_start_ms = 0;
    bool     reboot_holding = false;
    uint32_t reboot_hold_start_ms = 0;
    uint32_t reboot_hud_until_ms = 0;
    uint8_t  wave_frame = 0;
    uint8_t  active_mod_brt[MAX7219_NUM_MODULES] = {0x01, 0x01, 0x01, 0x01, 0x01};

    static const char *const TOP_MENU[9]   = {
        STR_MENU_ALARMS, STR_MENU_TIMER, STR_MENU_STOPWATCH,
        STR_MENU_GAMES, STR_MENU_SHOWS, STR_MENU_PC_STATS,
        STR_MENU_INFO, STR_MENU_SKY, STR_MENU_SETTINGS
    };
    static const char *const SUB_ALRMS[4]  = {
        STR_SUB_ALARM1, STR_SUB_ALARM2, STR_SUB_ALARM3, STR_SUB_CHIME
    };
    static const char *const SUB_GAMES[GAME_COUNT]  = {
        STR_GAME_SNAKE, STR_GAME_JUMP, STR_GAME_PONG,
        STR_GAME_BREAKOUT, STR_GAME_SPACE, STR_GAME_DINO
    };
    static const char *const SUB_SHOW[SHOW_COUNT] = {
        STR_SHOW_RAIN, STR_SHOW_WAVE, STR_SHOW_LIFE, STR_SHOW_STARS,
        STR_SHOW_SAKURA, STR_SHOW_KAMEH, STR_SHOW_NEKO,
        STR_SHOW_SWASTIK, STR_SHOW_OM, STR_SHOW_JAGANNATH, STR_SHOW_TRISHUL,
        STR_SHOW_DIYA, STR_SHOW_BREATHE,
        STR_SHOW_BREAKOUT, STR_SHOW_BOUNCE, STR_SHOW_HORIZON,
        STR_SHOW_SCANNER, STR_SHOW_EQUALIZER, STR_SHOW_FIREWORKS,
        STR_SHOW_WARP, STR_SHOW_PENDULUM, STR_SHOW_HELIX,
        STR_SHOW_RIPPLES, STR_SHOW_FIREFLIES,
        STR_SHOW_LAVA, STR_SHOW_WATER, STR_SHOW_SAND,
        STR_SHOW_CRADLE, STR_SHOW_ORBIT, STR_SHOW_STRING,
        STR_SHOW_FIRE, STR_SHOW_MATRIX, STR_SHOW_ANT,
        STR_SHOW_MAZE, STR_SHOW_SORT,
        STR_SHOW_HEART, STR_SHOW_ECG,
        STR_SHOW_AI_SNAKE, STR_SHOW_AI_JUMP, STR_SHOW_AI_PONG,
        STR_SHOW_AI_SPACE, STR_SHOW_AI_DINO, STR_SHOW_AQUARIUM,
        STR_SHOW_MOON
    };
    static const char *const SUB_SETUP[16]  = {
        STR_SET_TIME, STR_SET_DATE, STR_SET_FORMAT,
        STR_SET_BRIGHTNESS, STR_SET_SOUND, STR_SET_DESK_LOCK,
        STR_SET_TEMP_CAL, STR_SET_SMART_MODE,
        STR_SET_ANIM_SPEED, STR_SET_DIGIT_FX, STR_SET_FONT,
        STR_SET_SCROLL, STR_SET_RESET, STR_SET_REBOOT, STR_SET_HWTEST,
        STR_SET_BUILD_INFO
    };
    static const char *const SUB_RESET[5] = {
        STR_RST_SETTINGS, STR_RST_ALARMS, STR_RST_SCORES,
        STR_RST_TELEM, STR_RST_FACTORY
    };
    static const uint8_t RST_MASKS[5] = {
        RESET_MASK_SETTINGS, RESET_MASK_ALARMS, RESET_MASK_SCORES,
        RESET_MASK_TELEMETRY, RESET_MASK_FACTORY
    };

    bool swallow = false;
    ui_screen_t press_origin = VIEW_CLOCK;
    ui_screen_t prev_screen = VIEW_CLOCK;
    uint32_t clock_left_ms = 0;
    bool clock_resnap = false;
    odo_row_t edit_odo = {0}, tmr_odo = {0};
    bool edit_odo_init = false, tmr_odo_init = false;
    int8_t edit_dir = 1;
    uint32_t last_rep_ms = 0;
    uint8_t prev_edit_field = 0xFF;
    uint16_t menu_slide_dur = ODO_MENU_DUR_MS;
    uint32_t fx_t0[4] = {0};
    uint16_t fx_dur[4] = {0};
    uint8_t fx_cur[4] = {0};
    uint32_t fx_seed = 1u;
    while (true) {
        uint32_t now_ms = to_ms_since_boot(get_absolute_time());

        uint32_t irq = spin_lock_blocking(lock);
        // Copy only Core 0 -> Core 1 ui_snapshot_t (skips cmd_q[8] ring buffer)
        st = shared->snap;
        shared->core1_heartbeat++;
        spin_unlock(lock, irq);

        if (screen == VIEW_EDIT_SCROLL) {
            s_scroll_speed   = (uint8_t)EXT_GET_SCROLL_SPEED(ed_ext);
            s_scroll_marquee = (EXT_GET_SCROLL_MODE(ed_ext) != 0u);
        } else {
            s_scroll_speed   = (uint8_t)EXT_GET_SCROLL_SPEED(st.ext);
            s_scroll_marquee = (EXT_GET_SCROLL_MODE(st.ext) != 0u);
        }

        if (st.boot_eng_mode) {
            uint32_t irq2 = spin_lock_blocking(lock);
            shared->snap.boot_eng_mode = false;
            spin_unlock(lock, irq2);
            run_selftest_with_yield(shared, lock);
            disp_sleep = false;
            first_frame = true;
            continue;
        }

        // USB <-> Battery transitions
        if (first_frame || st.usb_present != prev_usb) {
            bool was_first = first_frame;
            prev_usb = st.usb_present;
            if (!st.usb_present) {
                bat_start_ms = now_ms;
                bat_wake_until_ms = 0;
                brt_dirty = false;
                brt_hud_until_ms = 0;
                memset(slide_step, 0, sizeof(slide_step));
                screen = VIEW_CLOCK; // Battery preemption
                fader_set_target(&fader, BAT_FIXED_BRIGHTNESS, 0, false, now_ms);
                if (!was_first) {
                    usb_anim_kind = 2u;
                    usb_anim_start_ms = now_ms;
                    disp_sleep = false;
                    max7219_set_shutdown(false);
                }
            } else {
                if (!was_first) {
                    user_sleep = false;
                    disp_sleep = false;
                    usb_anim_kind = 1u;
                    usb_anim_start_ms = now_ms;
                } else {
                    disp_sleep = user_sleep;
                }
                max7219_set_shutdown(disp_sleep);
                fader_set_target(&fader, compute_usb_brightness(&st), 0, false, now_ms);
            }
        }

        // Expire retro USB plug / unplug animations
        if (usb_anim_kind == 1u && (uint32_t)(now_ms - usb_anim_start_ms) >= APP_USB_PLUG_ANIM_MS) {
            usb_anim_kind = 0u;
        } else if (usb_anim_kind == 2u && (uint32_t)(now_ms - usb_anim_start_ms) >= APP_USB_UNPLUG_ANIM_MS) {
            usb_anim_kind = 0u;
            if (!st.usb_present && st.alarm_ringing == 0 && !tmr_done) {
                disp_sleep = true;
                max7219_set_shutdown(true);
            }
        }

        // Background Timer tick
        if (tmr_run) {
            uint32_t dt = now_ms - tmr_last_ms;
            tmr_last_ms = now_ms;
            if (dt >= tmr_rem_ms) {
                tmr_rem_ms = 0;
                tmr_run = false;
                tmr_done = true;
                tmr_done_ms = now_ms;
                next_tmr_beep_ms = now_ms;
                if (screen != VIEW_PLAY_GAME && !(screen >= VIEW_EDIT_TIME && screen <= VIEW_CONFIRM_REBOOT)) screen = VIEW_TIMER;
                if (!st.usb_present) bat_wake_until_ms = now_ms + 60000u;
                if (disp_sleep) { disp_sleep = false; max7219_set_shutdown(false); }
            } else {
                tmr_rem_ms -= dt;
            }
        }
        if (tmr_done && (uint32_t)(now_ms - tmr_done_ms) >= 60000u) { tmr_done = false; tmr_rem_ms = tmr_set_sec * 1000u; }
        if (tmr_done && (int32_t)(now_ms - next_tmr_beep_ms) >= 0) {
            next_tmr_beep_ms = now_ms + 1000u;
            send_audio_cue(shared, lock, AUDIO_CUE_TIMER_DONE);
        }

        // Background Stopwatch tick
        if (sw_run) {
            sw_elap_ms += (now_ms - sw_last_ms);
            sw_last_ms = now_ms;
        }

        // Poll keypad
        bool is_rep = false, power_held = false, menu_held = false, input_held = false, down_held = false, key_fault = false;
        uint8_t key_step = 1u;
        ui_btn_t tap = BTN_NONE, hold = BTN_NONE;
        ui_btn_t btn = poll_keypad(now_ms, st.adc_key1_raw, st.adc_key2_raw,
                                   &is_rep, &power_held, &menu_held, &input_held, &down_held,
                                   &key_fault, &key_step, &tap, &hold);
        if (btn != BTN_NONE && !is_rep) press_origin = screen;
        if (btn == BTN_UP) edit_dir = 1; else if (btn == BTN_DOWN) edit_dir = -1;
        if (is_rep) last_rep_ms = now_ms;
        if (btn != BTN_NONE && !is_rep) swallow = false;
        if (btn != BTN_NONE) {
            if (peek_until_ms != 0) peek_until_ms = now_ms + 3000u;
            last_input_ms = now_ms;
            if (tmr_done) {
                tmr_done = false;
                tmr_rem_ms = tmr_set_sec * 1000u;
                btn = BTN_NONE; swallow = true;
            } else if (!is_rep && st.settings.sound_en &&
                       screen != VIEW_PLAY_GAME) {
                audio_cue_t kcue = AUDIO_CUE_TICK;
                switch (btn) {
                    case BTN_MENU:  kcue = AUDIO_CUE_KEY_MENU;  break;
                    case BTN_UP:    kcue = AUDIO_CUE_KEY_UP;    break;
                    case BTN_DOWN:  kcue = AUDIO_CUE_KEY_DOWN;  break;
                    case BTN_INPUT: kcue = AUDIO_CUE_KEY_INPUT; break;
                    case BTN_AUTO:  kcue = AUDIO_CUE_KEY_AUTO;  break;
                    case BTN_POWER: kcue = AUDIO_CUE_KEY_POWER; break;
                    default: break;
                }
                send_audio_cue(shared, lock, kcue);
            }
            if (!st.usb_present) {
                bat_wake_until_ms = now_ms + BAT_KEY_WAKE_MS;
                if (disp_sleep) {
                    disp_sleep = false;
                    max7219_set_shutdown(false);
                    fader_set_target(&fader, BAT_FIXED_BRIGHTNESS, 0, false, now_ms);
                    btn = BTN_NONE; swallow = true;
                }
            } else if (user_sleep && disp_sleep && btn != BTN_POWER) {
                // Manual Sleep 3 s peek without clearing user_sleep
                disp_sleep = false;
                max7219_set_shutdown(false);
                fader_set_target(&fader, 0x02u, 0, false, now_ms);
                peek_until_ms = now_ms + 3000u;
                btn = BTN_NONE; swallow = true;
            }
        }

        // Alarm preemption:
        // - Gentle Alarm 3: any single key press dismisses immediately
        // - AL1/AL2/Loud AL3: any non-POWER key snoozes; hold POWER 3s stops alarm
        if (st.alarm_ringing != 0) {
            if (screen == VIEW_PLAY_SHOW && st.usb_present) {
                max7219_set_intensity_cap(0x0Fu);
                fader_set_target(&fader, compute_usb_brightness(&st), 0, false, now_ms);
            }
            screen = VIEW_CLOCK;
            if (disp_sleep) { disp_sleep = false; max7219_set_shutdown(false); }
            if (st.alarm_ringing == 3 && st.ext.al3_gentle) {
                pwr_stopping = false;
                if (btn != BTN_NONE) {
                    send_cmd(shared, lock, CORE_CMD_STOP_ALARM, 0, 0, 0, NULL);
                    off_hud_until_ms = now_ms + APP_ALARM_OFF_HUD_MS;
                    btn = BTN_NONE; swallow = true;
                }
            } else if (power_held) {
                if (!pwr_stopping) {
                    pwr_stopping = true;
                    pwr_stop_start_ms = now_ms;
                }
                if ((uint32_t)(now_ms - pwr_stop_start_ms) >= ALARM_STOP_HOLD_MS) {
                    send_cmd(shared, lock, CORE_CMD_STOP_ALARM, 0, 0, 0, NULL);
                    pwr_stopping = false;
                    off_hud_until_ms = now_ms + APP_ALARM_OFF_HUD_MS;
                    if (!st.usb_present) bat_wake_until_ms = off_hud_until_ms;
                }
                btn = BTN_NONE; swallow = true;
            } else {
                pwr_stopping = false;
                if (btn != BTN_NONE && btn != BTN_POWER) {
                    send_cmd(shared, lock, CORE_CMD_SNOOZE_ALARM, 0, 0, 0, NULL);
                    snooze_hud_until_ms = now_ms + SNOOZE_ANIM_MS;
                    btn = BTN_NONE; swallow = true;
                } else if (btn == BTN_POWER) {
                    btn = BTN_NONE; swallow = true; // Short POWER press does not stop alarm
                }
            }
        } else if (st.snooze_alarm_id != 0 && screen == VIEW_CLOCK && power_held) {
            if (!pwr_stopping) {
                pwr_stopping = true;
                pwr_stop_start_ms = now_ms;
            }
            if ((uint32_t)(now_ms - pwr_stop_start_ms) >= ALARM_STOP_HOLD_MS) {
                send_cmd(shared, lock, CORE_CMD_STOP_ALARM, 0, 0, 0, NULL);
                pwr_stopping = false;
                snz_off_until_ms = now_ms + APP_ALARM_OFF_HUD_MS;
                if (!st.usb_present) bat_wake_until_ms = snz_off_until_ms;
            }
            btn = BTN_NONE; swallow = true;
        } else {
            pwr_stopping = false;
        }

        // Manual Sleep 3 s peek auto-return
        if (press_origin != VIEW_CLOCK) { tap = BTN_NONE; hold = BTN_NONE; }
        if (swallow) { tap = BTN_NONE; hold = BTN_NONE; }
        if (st.usb_present && user_sleep && !disp_sleep && peek_until_ms != 0 &&
            (int32_t)(now_ms - peek_until_ms) >= 0 && st.alarm_ringing == 0 && !tmr_done) {
            peek_until_ms = 0;
            screen = VIEW_CLOCK;
            fader_set_target(&fader, 0, 20u, true, now_ms);
            if (fader.cur == 0) disp_sleep = true;
        }

        // Daytime hourly shimmer wave (07:00-22:00 at :00:00, USB power, VIEW_CLOCK)
        if (st.usb_present && !disp_sleep && screen == VIEW_CLOCK &&
            st.min == 0 && st.sec < 2 && st.hour != last_shimmer_hr &&
            st.hour >= APP_CHIME_START_HOUR && st.hour <= APP_CHIME_END_HOUR) {
            last_shimmer_hr = st.hour;
            shimmer_start_ms = now_ms;
        }

        // Battery sleep policy (immediate display-off after 2s unplug animation)
        if (!st.usb_present && st.alarm_ringing == 0 && !tmr_done) {
            bool awake_key = hud_active_until(&bat_wake_until_ms, now_ms);
            bool unplug_anim = (usb_anim_kind == 2u);
            bool should_sleep = !unplug_anim && !awake_key &&
                                ((uint32_t)(now_ms - bat_start_ms) >= BAT_SLEEP_DELAY_MS);
            if (should_sleep != disp_sleep) {
                disp_sleep = should_sleep;
                max7219_set_shutdown(disp_sleep);
            }
        }

        if (screen == VIEW_CLOCK && (btn == BTN_MENU || btn == BTN_UP || btn == BTN_DOWN || btn == BTN_INPUT)) btn = BTN_NONE;
        if (screen == VIEW_CLOCK && st.alarm_ringing == 0) {
            if (hold == BTN_MENU) {
                ed_ext = st.ext; ed_ext.desk_lock = (uint8_t)!ed_ext.desk_lock; st.ext.desk_lock = ed_ext.desk_lock;
                send_ext_cmd(shared, lock, &ed_ext); send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                lock_hud_str = ed_ext.desk_lock ? STR_LOCKED : STR_UNLOCKED; lock_hud_until_ms = now_ms + 1500u;
            } else if (hold == BTN_INPUT) {
                if (!qt_active) { qt_active = true; qt_idx = 0; } else { qt_idx = (uint8_t)((qt_idx + 1u) % 5u); }
                tmr_set_sec = QT_PRESETS_SEC[qt_idx]; tmr_rem_ms = tmr_set_sec * 1000u;
                snprintf(qt_buf, sizeof(qt_buf), "QT %02uM", (unsigned)(tmr_set_sec / 60u));
                qt_commit_ms = now_ms + 1500u; send_audio_cue(shared, lock, AUDIO_CUE_LONG_PRESS);
            } else if (hold == BTN_UP) {
                ed_ext = st.ext;
                EXT_SET_FACE(ed_ext, (EXT_GET_FACE(ed_ext) + 1u) % 8u);
                EXT_SET_FACE(st.ext, EXT_GET_FACE(ed_ext));
                send_ext_cmd(shared, lock, &ed_ext); send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
            } else if (qt_active && (tap == BTN_INPUT || tap == BTN_UP || tap == BTN_DOWN)) {
                if (tap == BTN_DOWN) qt_idx = (uint8_t)((qt_idx + 4u) % 5u);
                else qt_idx = (uint8_t)((qt_idx + 1u) % 5u);
                tmr_set_sec = QT_PRESETS_SEC[qt_idx]; tmr_rem_ms = tmr_set_sec * 1000u;
                snprintf(qt_buf, sizeof(qt_buf), "QT %02uM", (unsigned)(tmr_set_sec / 60u));
                qt_commit_ms = now_ms + 1500u; send_audio_cue(shared, lock, AUDIO_CUE_TICK);
            } else if (qt_active && (tap == BTN_MENU || tap == BTN_POWER)) {
                qt_active = false;
                cancel_hud_until_ms = now_ms + 500u;
                send_audio_cue(shared, lock, AUDIO_CUE_BACK);
            } else if (tap == BTN_MENU) {
                screen = VIEW_TOP_MENU; top_idx = 0;
                snprintf(slide_old_buf, sizeof(slide_old_buf), "%02u:%02u", st.hour, st.min);
                snprintf(slide_new_buf, sizeof(slide_new_buf), "%s", TOP_MENU[0]);
                menu_old_str = slide_old_buf; menu_new_str = slide_new_buf;
                menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
            }
            else if (tap == BTN_DOWN) {
                screen = VIEW_INFO; info_page = 0; info_enter_ms = now_ms; info_ret_screen = VIEW_CLOCK;
                snprintf(slide_old_buf, sizeof(slide_old_buf), "%02u:%02u", st.hour, st.min);
                snprintf(slide_new_buf, sizeof(slide_new_buf), "DATE");
                menu_old_str = slide_old_buf; menu_new_str = slide_new_buf;
                menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
            }
            else if (tap == BTN_UP) {
                screen = VIEW_INFO; info_page = 1; info_enter_ms = now_ms; info_ret_screen = VIEW_CLOCK;
                snprintf(slide_old_buf, sizeof(slide_old_buf), "%02u:%02u", st.hour, st.min);
                snprintf(slide_new_buf, sizeof(slide_new_buf), "TEMP");
                menu_old_str = slide_old_buf; menu_new_str = slide_new_buf;
                menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
            }
            else if (tap == BTN_INPUT) {
                screen = VIEW_SKY; sky_enter_ms = now_ms; sky_hr_off = 0; sky_ret_screen = VIEW_CLOCK;
            }
        }

        // 8-second continuous POWER hold -> ask for reboot confirmation (never while alarm rings)
        if (power_held && st.alarm_ringing == 0 && st.snooze_alarm_id == 0 &&
            screen != VIEW_CONFIRM_REBOOT && screen != VIEW_CONFIRM_RESET) {
            if (!power_reboot_armed) {
                power_reboot_armed = true;
                power_reboot_start_ms = now_ms;
            } else if ((uint32_t)(now_ms - power_reboot_start_ms) >= 8000u) {
                power_reboot_armed = false;
                disp_sleep = false; user_sleep = false;
                max7219_set_shutdown(false);
                fader_set_target(&fader, st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS, 0, false, now_ms);
                reboot_ret_screen = screen;
                reboot_holding = false;
                menu_slide_step = 0;
                screen = VIEW_CONFIRM_REBOOT;
                send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                btn = BTN_NONE;
            }
        } else {
            power_reboot_armed = false;
        }

        if (screen == VIEW_CONFIRM_REBOOT) {
            if (st.alarm_ringing != 0) {
                reboot_holding = false;
                screen = VIEW_CLOCK;
            } else if (input_held) {
                if (!reboot_holding) {
                    reboot_holding = true;
                    reboot_hold_start_ms = now_ms;
                } else if ((uint32_t)(now_ms - reboot_hold_start_ms) >= 2000u) {
                    reboot_holding = false;
                    reboot_hud_until_ms = now_ms + 1500u;
                    max7219_draw_text(STR_REBOOTING);
                    send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                    send_cmd(shared, lock, CORE_CMD_REBOOT, 0, 0, 0, NULL);
                    btn = BTN_NONE;
                }
            } else {
                reboot_holding = false;
            }
        } else {
            reboot_holding = false;
        }
        if (qt_active && (int32_t)(now_ms - qt_commit_ms) >= 0) {
            qt_active = false;
            tmr_run = true;
            tmr_done = false;
            tmr_last_ms = now_ms;
            send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
        }

        if (hold != BTN_NONE) {
            if (hold != BTN_MENU && hold != BTN_UP && hold != BTN_INPUT &&
                st.settings.sound_en && screen != VIEW_PLAY_GAME) {
                send_audio_cue(shared, lock, AUDIO_CUE_LONG_PRESS);
            }
            lp_pulse_until_ms = now_ms + 120u;
        }
        // 2-second INPUT hold confirmation on VIEW_CONFIRM_RESET
        if (screen == VIEW_CONFIRM_RESET && input_held) {
            if (!rst_holding) {
                rst_holding = true;
                rst_hold_start_ms = now_ms;
            } else if ((uint32_t)(now_ms - rst_hold_start_ms) >= 2000u) {
                rst_holding = false;
                uint8_t mask = RST_MASKS[rst_idx % 5u];
                send_cmd(shared, lock, CORE_CMD_RESET, mask, 0, 0, NULL);
                send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                if (mask & RESET_MASK_SETTINGS) {
                    anim_set_global_speed(ANIM_SPEED_SMOOTH);
                    font_bold7x8_set_style(0);
                    font5x7_set_style(0);
                    st.settings.brightness = 0;
                    st.ext.smart_mode = 1;
                    st.ext.anim_cfg = (4u << 2);
                    fader_set_target(&fader, compute_usb_brightness(&st), 20u, false, now_ms);
                }
                rst_done_until_ms = now_ms + 1500u;
                screen = VIEW_CLOCK;
                btn = BTN_NONE;
            }
        } else {
            rst_holding = false;
        }

        // Desk Lock 2 s INPUT hold detector for guarded submenus
        bool input_long_fired = false;
        if ((screen == VIEW_SUB_ALRMS || screen == VIEW_SUB_SETUP) && st.ext.desk_lock && input_held) {
            if (input_hold_start_ms == 0) {
                input_hold_start_ms = now_ms;
                input_hold_fired = false;
            } else if (!input_hold_fired && (uint32_t)(now_ms - input_hold_start_ms) >= 2000u) {
                input_hold_fired = true;
                input_long_fired = true;
            }
        } else {
            input_hold_start_ms = 0;
            input_hold_fired = false;
        }

        // 20-second Auto-Home on idle menus/info (stay on PC STATS until exited)
        if (screen != VIEW_CLOCK && screen != VIEW_PLAY_GAME &&
            screen != VIEW_PLAY_SHOW && screen != VIEW_TIMER &&
            screen != VIEW_STOPWATCH && screen != VIEW_INFO && screen != VIEW_SKY &&
            screen != VIEW_SYS_STATS &&
            (uint32_t)(now_ms - last_input_ms) >= MENU_AUTO_HOME_MS) {
            screen = VIEW_CLOCK;
        }

        // Handle button events per screen
        if (btn != BTN_NONE) {
            switch (screen) {
                case VIEW_CLOCK:
                    if (btn == BTN_AUTO && st.usb_present) {
                        uint8_t prev_b = brt_dirty ? ed_cfg.brightness : st.settings.brightness;
                        uint8_t b = prev_b;
                        if (is_rep) {
                            if (b < 1 || b > 16) b = 1;
                            else b = (uint8_t)((b + 3u > 16u) ? 16u : (b + 3u));
                        } else {
                            // Clean cycle: 0 (AUTO) -> 1 (0x00) -> 2 (0x01) ... -> 16 (0x0F) -> 0 (AUTO)
                            b = (uint8_t)((b >= 16u) ? 0u : (b + 1u));
                        }
                        if (b > 0) {
                            int8_t nt = (b >= 10) ? (int8_t)(b / 10) : -1;
                            int8_t no = (int8_t)(b % 10);
                            if (!brt_dirty) {
                                b_cur_t = (prev_b >= 10 && prev_b <= 16) ? (int8_t)(prev_b / 10) : -1;
                                b_cur_o = (prev_b >= 1 && prev_b <= 16) ? (int8_t)(prev_b % 10) : 1;
                            }
                            if (nt != b_cur_t) { b_old_t = b_cur_t; b_cur_t = nt; b_step_t = 1; b_slide_start_t_ms = now_ms; }
                            if (no != b_cur_o) { b_old_o = b_cur_o; b_cur_o = no; b_step_o = 1; b_slide_start_o_ms = now_ms; }
                        } else {
                            b_step_t = 0;
                            b_step_o = 0;
                        }

                        ed_cfg = st.settings;
                        ed_cfg.brightness = b;
                        brt_dirty = true;
                        saved_hud_until_ms = 0;
                        brt_hud_until_ms = now_ms + APP_BRT_HUD_MS;
                        brt_save_at_ms   = now_ms + APP_BRT_SAVE_DELAY_MS;

                        uint8_t preview_b = (b == 0)
                            ? compute_usb_brightness_val(0u, st.ext.smart_mode, st.hour, st.min)
                            : (uint8_t)(b - 1u);
                        fader_set_target(&fader, preview_b, 0, false, now_ms);
                    } else if (btn == BTN_POWER && st.usb_present) {
                        user_sleep = !user_sleep;
                        if (user_sleep) {
                            fader_set_target(&fader, 0, 20u, true, now_ms);
                            if (fader.cur == 0) disp_sleep = true;
                        } else {
                            disp_sleep = false;
                            max7219_set_shutdown(false);
                            fader_set_target(&fader, compute_usb_brightness(&st), 20u, false, now_ms);
                        }
                    }
                    break;

                case VIEW_INFO: {
                    static const char *const INFO_LABELS[5] = { "DATE", "TEMP", "ALARMS", "POWER", "MOON" };
                    if (btn == BTN_DOWN) {
                        menu_old_str = INFO_LABELS[info_page];
                        info_page = (uint8_t)((info_page + 1u) % 5u);
                        info_enter_ms = now_ms;
                        menu_new_str = INFO_LABELS[info_page];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = INFO_LABELS[info_page];
                        info_page = (uint8_t)((info_page + 4u) % 5u);
                        info_enter_ms = now_ms;
                        menu_new_str = INFO_LABELS[info_page];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_MENU || btn == BTN_POWER) {
                        screen = info_ret_screen;
                        if (info_ret_screen == VIEW_TOP_MENU) {
                            menu_old_str = INFO_LABELS[info_page];
                            menu_new_str = TOP_MENU[top_idx];
                            menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                        }
                    } else {
                        screen = VIEW_CLOCK;
                    }
                } break;

                case VIEW_SKY: {
                    if (btn == BTN_UP) { sky_hr_off = (int8_t)((sky_hr_off + 1) % 24); }
                    else if (btn == BTN_DOWN) { sky_hr_off = (int8_t)((sky_hr_off + 23) % 24); }
                    else if (btn == BTN_MENU || btn == BTN_POWER || btn == BTN_INPUT) {
                        screen = sky_ret_screen;
                        if (sky_ret_screen == VIEW_TOP_MENU) {
                            menu_old_str = STR_MENU_SKY;
                            menu_new_str = TOP_MENU[top_idx];
                            menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                        }
                    }
                } break;

                case VIEW_SYS_STATS: {
                    static const char *const SYS_LABELS[6] = { "4-QUAD", "CPU", "GPU", "RAM", "DISK", "NET" };
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        screen = VIEW_TOP_MENU;
                        menu_old_str = SYS_LABELS[sys_page];
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_DOWN) {
                        menu_old_str = SYS_LABELS[sys_page];
                        sys_page = (uint8_t)((sys_page + 1u) % 6u);
                        menu_new_str = SYS_LABELS[sys_page];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SYS_LABELS[sys_page];
                        sys_page = (uint8_t)((sys_page + 5u) % 6u);
                        menu_new_str = SYS_LABELS[sys_page];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    }
                } break;

                case VIEW_TOP_MENU:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_CLOCK;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = TOP_MENU[top_idx];
                        top_idx = (uint8_t)((top_idx + 1u) % 9u);
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = TOP_MENU[top_idx];
                        top_idx = (uint8_t)((top_idx + 8u) % 9u);
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        if (!st.usb_present && (top_idx == 3 || top_idx == 4 || top_idx == 5)) { lock_hud_str = STR_BATTERY; lock_hud_until_ms = now_ms + 1500u; break; }
                        sub_idx = 0; menu_slide_step = 0;
                        if (top_idx == 0) { screen = VIEW_SUB_ALRMS; menu_old_str = TOP_MENU[0]; menu_new_str = SUB_ALRMS[0]; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                        else if (top_idx == 1) screen = VIEW_TIMER;
                        else if (top_idx == 2) screen = VIEW_STOPWATCH;
                        else if (top_idx == 3) { screen = VIEW_SUB_GAMES; menu_old_str = TOP_MENU[3]; menu_new_str = SUB_GAMES[0]; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                        else if (top_idx == 4) { screen = VIEW_SUB_SHOW; menu_old_str = TOP_MENU[4]; menu_new_str = SUB_SHOW[0]; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                        else if (top_idx == 5) { screen = VIEW_SYS_STATS; sys_page = 0; menu_old_str = TOP_MENU[5]; menu_new_str = "4-QUAD"; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                        else if (top_idx == 6) { screen = VIEW_INFO; info_page = 0; info_ret_screen = VIEW_TOP_MENU; menu_old_str = TOP_MENU[6]; menu_new_str = "DATE"; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                        else if (top_idx == 7) { screen = VIEW_SKY; sky_enter_ms = now_ms; sky_hr_off = 0; sky_ret_screen = VIEW_TOP_MENU; }
                        else { screen = VIEW_SUB_SETUP; menu_old_str = TOP_MENU[8]; menu_new_str = SUB_SETUP[0]; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                    }
                    break;

                case VIEW_SUB_ALRMS:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_ALRMS[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % 4u);
                        menu_new_str = SUB_ALRMS[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_ALRMS[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 3u) % 4u);
                        menu_new_str = SUB_ALRMS[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT || input_long_fired) {
                        bool guarded = (sub_idx <= 2);
                        if (guarded && st.ext.desk_lock && !input_long_fired) {
                            lock_hud_str = STR_HOLD_INPUT;
                            lock_hud_until_ms = now_ms + 1000u;
                        } else {
                            edit_field = 0; ed_cfg = st.settings; ed_ext = st.ext; menu_slide_step = 0;
                            if (sub_idx == 0) screen = VIEW_EDIT_AL1;
                            else if (sub_idx == 1) screen = VIEW_EDIT_AL2;
                            else if (sub_idx == 2) screen = VIEW_EDIT_AL3;
                            else screen = VIEW_EDIT_CHIME;
                        }
                    }
                    break;

                case VIEW_SUB_GAMES:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_GAMES[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % GAME_COUNT);
                        menu_new_str = SUB_GAMES[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_GAMES[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + GAME_COUNT - 1u) % GAME_COUNT);
                        menu_new_str = SUB_GAMES[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        active_game = (game_id_t)sub_idx; menu_slide_step = 0;
                        game_session_best = 0;
                        mini_games_start(active_game, now_ms);
                        screen = VIEW_PLAY_GAME;
                        btn = BTN_NONE; // Don't pass menu confirm key into game frame 0
                    }
                    break;

                case VIEW_SUB_SHOW:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_SHOW[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % SHOW_COUNT);
                        menu_new_str = SUB_SHOW[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_SHOW[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + SHOW_COUNT - 1u) % SHOW_COUNT);
                        menu_new_str = SUB_SHOW[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        active_show = (show_id_t)sub_idx; menu_slide_step = 0;
                        ambient_shows_start(active_show, now_ms);
                        screen = VIEW_PLAY_SHOW;
                    }
                    break;

                case VIEW_SUB_SETUP:
                    if (btn == BTN_POWER || btn == BTN_MENU) {
                        screen = VIEW_TOP_MENU;
                        menu_old_str = SUB_SETUP[sub_idx];
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_SETUP[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % 16u);
                        menu_new_str = SUB_SETUP[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_SETUP[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 15u) % 16u);
                        menu_new_str = SUB_SETUP[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT || input_long_fired) {
                        bool guarded = (sub_idx == 0 || sub_idx == 1);
                        if (guarded && st.ext.desk_lock && !input_long_fired) {
                            lock_hud_str = STR_HOLD_INPUT;
                            lock_hud_until_ms = now_ms + 1000u;
                        } else {
                            edit_field = 0; ed_cfg = st.settings; ed_ext = st.ext; menu_slide_step = 0;
                            if (sub_idx == 0) {
                                ed_h = (st.hour < 24u) ? st.hour : 12u;
                                ed_m = (st.min < 60u) ? st.min : 0u;
                                screen = VIEW_EDIT_TIME;
                            } else if (sub_idx == 1) {
                                ed_y = (st.year <= 99u) ? st.year : 26u;
                                ed_mo = (st.month >= 1u && st.month <= 12u) ? st.month : 1u;
                                ed_d = (st.date >= 1u && st.date <= 31u) ? st.date : 1u;
                                screen = VIEW_EDIT_DATE;
                            }
                            else if (sub_idx == 2) screen = VIEW_EDIT_FMT;
                            else if (sub_idx == 3) screen = VIEW_EDIT_BRT;
                            else if (sub_idx == 4) screen = VIEW_EDIT_SND;
                            else if (sub_idx == 5) screen = VIEW_EDIT_LOCK;
                            else if (sub_idx == 6) screen = VIEW_EDIT_TEMP_CAL;
                            else if (sub_idx == 7) screen = VIEW_EDIT_SMART;
                            else if (sub_idx == 8) screen = VIEW_EDIT_ANIM_SPEED;
                            else if (sub_idx == 9) screen = VIEW_EDIT_DIGIT_FX;
                            else if (sub_idx == 10) screen = VIEW_EDIT_FONT;
                            else if (sub_idx == 11) screen = VIEW_EDIT_SCROLL;
                            else if (sub_idx == 12) { rst_idx = 0; screen = VIEW_SUB_RESET; menu_old_str = SUB_SETUP[12]; menu_new_str = SUB_RESET[0]; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                            else if (sub_idx == 13) {
                                if (st.alarm_ringing == 0) {
                                    reboot_ret_screen = VIEW_SUB_SETUP;
                                    reboot_holding = false;
                                    screen = VIEW_CONFIRM_REBOOT;
                                }
                            } else if (sub_idx == 14) {
                                run_selftest_with_yield(shared, lock);
                                screen = VIEW_CLOCK;
                                first_frame = true;
                            } else {
                                edit_field = 0;
                                screen = VIEW_BUILD_INFO;
                                menu_old_str = SUB_SETUP[15];
                                menu_new_str = "FW DATE";
                                menu_slide_step = 1; menu_slide_dir = 1;
                                menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                            }
                        }
                    }
                    break;

                case VIEW_BUILD_INFO:
                    if (btn == BTN_UP || btn == BTN_DOWN) {
                        uint8_t prev_p = edit_field;
                        edit_field = (uint8_t)(edit_field ^ 1u);
                        menu_old_str = prev_p ? "RP2040" : "FW DATE";
                        menu_new_str = edit_field ? "RP2040" : "FW DATE";
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_MENU || btn == BTN_POWER || btn == BTN_INPUT) {
                        screen = VIEW_SUB_SETUP;
                        menu_old_str = edit_field ? "RP2040" : "FW DATE";
                        menu_new_str = SUB_SETUP[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    }
                    break;

                case VIEW_EDIT_FONT: {
                    static const char *const FONT_NAMES[8] = {
                        STR_FONT_CLASSIC, STR_FONT_IBM, STR_FONT_ARCADE, STR_FONT_SPECTRUM,
                        STR_FONT_CHUNKY_8X6, STR_FONT_LIGHT_8X6, STR_FONT_CHUNKY_8X, STR_FONT_LIGHT_8X
                    };
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        uint8_t old_fn = (uint8_t)EXT_GET_FONT(st.ext);
                        font_bold7x8_set_style(old_fn);
                        font5x7_set_style(old_fn);
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_SETUP;
                    } else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int d = (btn == BTN_UP) ? 1 : 7;
                        uint8_t prev_fn = (uint8_t)EXT_GET_FONT(ed_ext);
                        uint8_t fn = (uint8_t)((prev_fn + d) & 0x07u);
                        EXT_SET_FONT(ed_ext, fn);
                        font_bold7x8_set_style(fn);
                        font5x7_set_style(fn);
                        menu_old_str = FONT_NAMES[prev_fn];
                        menu_new_str = FONT_NAMES[fn];
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        ext_settings_t out = st.ext;
                        EXT_SET_FONT(out, EXT_GET_FONT(ed_ext));
                        st.ext.anim_cfg = out.anim_cfg;
                        uint8_t new_fn = (uint8_t)EXT_GET_FONT(out);
                        font_bold7x8_set_style(new_fn);
                        font5x7_set_style(new_fn);
                        send_ext_cmd(shared, lock, &out);
                        send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                        saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                        screen = VIEW_CLOCK;
                    }
                } break;

                case VIEW_EDIT_SCROLL: {
                    static const char *const SCR_SPD[3] = {
                        STR_SCROLL_NORM, STR_SCROLL_SLOW, STR_SCROLL_FAST
                    };
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_SETUP;
                    } else if (btn == BTN_UP || btn == BTN_DOWN) {
                        if (edit_field == 0) {
                            uint8_t prev_s = (uint8_t)EXT_GET_SCROLL_SPEED(ed_ext);
                            uint8_t next_s = (uint8_t)((prev_s + ((btn == BTN_UP) ? 1u : 2u)) % 3u);
                            EXT_SET_SCROLL_SPEED(ed_ext, next_s);
                            menu_old_str = SCR_SPD[prev_s % 3u];
                            menu_new_str = SCR_SPD[next_s];
                        } else {
                            uint8_t prev_m = (uint8_t)EXT_GET_SCROLL_MODE(ed_ext);
                            uint8_t next_m = (uint8_t)(prev_m ^ 1u);
                            EXT_SET_SCROLL_MODE(ed_ext, next_m);
                            menu_old_str = prev_m ? STR_SCROLL_LOOP : STR_SCROLL_PING;
                            menu_new_str = next_m ? STR_SCROLL_LOOP : STR_SCROLL_PING;
                        }
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        if (edit_field == 0) {
                            edit_field = 1;
                            menu_old_str = SCR_SPD[EXT_GET_SCROLL_SPEED(ed_ext) % 3u];
                            menu_new_str = EXT_GET_SCROLL_MODE(ed_ext) ? STR_SCROLL_LOOP : STR_SCROLL_PING;
                            menu_slide_step = 1; menu_slide_dir = 1;
                            menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                        } else {
                            ext_settings_t out = st.ext;
                            EXT_SET_SCROLL_SPEED(out, EXT_GET_SCROLL_SPEED(ed_ext));
                            EXT_SET_SCROLL_MODE(out, EXT_GET_SCROLL_MODE(ed_ext));
                            st.ext.smart_mode = out.smart_mode;
                            send_ext_cmd(shared, lock, &out);
                            send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                            saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                            screen = VIEW_CLOCK;
                        }
                    }
                } break;

                case VIEW_SUB_RESET:
                    if (btn == BTN_POWER || btn == BTN_MENU) {
                        screen = VIEW_SUB_SETUP;
                        menu_old_str = SUB_RESET[rst_idx % 5u];
                        menu_new_str = SUB_SETUP[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_RESET[rst_idx % 5u];
                        rst_idx = (uint8_t)((rst_idx + 1u) % 5u);
                        menu_new_str = SUB_RESET[rst_idx % 5u];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_RESET[rst_idx % 5u];
                        rst_idx = (uint8_t)((rst_idx + 4u) % 5u);
                        menu_new_str = SUB_RESET[rst_idx % 5u];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        rst_holding = false;
                        screen = VIEW_CONFIRM_RESET;
                    }
                    break;

                case VIEW_CONFIRM_RESET:
                    if (btn == BTN_POWER || btn == BTN_MENU) {
                        rst_holding = false;
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_RESET;
                    }
                    break;

                case VIEW_CONFIRM_REBOOT:
                    if (btn == BTN_POWER || btn == BTN_MENU) {
                        reboot_holding = false;
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = reboot_ret_screen;
                    }
                    break;

                case VIEW_TIMER:
                    if (btn == BTN_POWER || btn == BTN_MENU) { screen = VIEW_TOP_MENU; }
                    else if (!tmr_run && (btn == BTN_UP || btn == BTN_DOWN)) {
                        int32_t s = (int32_t)tmr_set_sec + ((btn == BTN_UP) ? 60 : -60);
                        if (s < 60) s = 60;
                        if (s > 3600) s = 3600;
                        tmr_set_sec = (uint32_t)s;
                        tmr_rem_ms = tmr_set_sec * 1000u;
                    } else if (btn == BTN_INPUT) {
                        tmr_run = !tmr_run;
                        tmr_last_ms = now_ms;
                    } else if (btn == BTN_AUTO) {
                        tmr_run = false;
                        tmr_rem_ms = tmr_set_sec * 1000u;
                    }
                    break;

                case VIEW_STOPWATCH:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_INPUT) { sw_run = !sw_run; sw_last_ms = now_ms; }
                    else if (btn == BTN_AUTO)  { sw_run = false; sw_elap_ms = 0; }
                    break;

                case VIEW_PLAY_SHOW:
                    if (btn == BTN_POWER || btn == BTN_MENU) {
                        show_shuffle = false;
                        fader_set_target(&fader, (st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS), 0, false, now_ms);
                        screen = VIEW_SUB_SHOW;
                    } else if (btn == BTN_AUTO) {
                        show_shuffle = !show_shuffle;
                        shuffle_hud_until_ms = now_ms + 900u;
                        next_shuffle_ms = now_ms + 45000u;
                        send_audio_cue(shared, lock, AUDIO_CUE_TICK);
                    } else if (btn == BTN_DOWN) {
                        active_show = (show_id_t)((active_show + 1) % SHOW_COUNT);
                        ambient_shows_start(active_show, now_ms);
                        next_shuffle_ms = now_ms + 45000u;
                    } else if (btn == BTN_UP) {
                        active_show = (show_id_t)((active_show + SHOW_COUNT - 1) % SHOW_COUNT);
                        ambient_shows_start(active_show, now_ms);
                        next_shuffle_ms = now_ms + 45000u;
                    }
                    break;

                case VIEW_PLAY_GAME:
                    break; // Handled in mini_games_step()

                case VIEW_EDIT_TIME:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_SETUP;
                    } else if (btn == BTN_UP) {
                        if (edit_field == 0) ed_h = (uint8_t)((ed_h + 1u) % 24u);
                        else ed_m = (uint8_t)((ed_m + key_step) % 60u);
                    } else if (btn == BTN_DOWN) {
                        if (edit_field == 0) ed_h = (uint8_t)((ed_h + 23u) % 24u);
                        else ed_m = (uint8_t)((ed_m + 60u - key_step) % 60u);
                    } else if (btn == BTN_INPUT) {
                        if (edit_field == 0) edit_field = 1;
                        else { send_cmd(shared, lock, CORE_CMD_SET_TIME, ed_h, ed_m, 0, NULL); send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    }
                    break;

                case VIEW_EDIT_DATE:
                    if (btn == BTN_MENU || btn == BTN_POWER) { send_audio_cue(shared, lock, AUDIO_CUE_BACK); cancel_hud_until_ms = now_ms + 500u; screen = VIEW_SUB_SETUP; }
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int delta = (btn == BTN_UP) ? 1 : -1;
                        if (edit_field == 0) {
                            uint8_t max_d = days_in_month((uint16_t)(2000u + ed_y), ed_mo);
                            ed_d = (uint8_t)(((ed_d - 1 + delta + max_d) % max_d) + 1);
                        } else if (edit_field == 1) {
                            ed_mo = (uint8_t)(((ed_mo - 1 + delta + 12) % 12) + 1);
                        } else {
                            ed_y = (uint8_t)((ed_y + delta + 100) % 100);
                        }
                        uint8_t max_d = days_in_month((uint16_t)(2000u + ed_y), ed_mo);
                        if (ed_d > max_d) ed_d = max_d;
                    } else if (btn == BTN_INPUT) {
                        if (edit_field < 2) edit_field++;
                        else { send_cmd(shared, lock, CORE_CMD_SET_DATE, ed_y, ed_mo, ed_d, NULL); send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    }
                    break;

                case VIEW_EDIT_AL1:
                case VIEW_EDIT_AL2: {
                    uint8_t *en = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_en : &ed_cfg.al2_en;
                    uint8_t *ah = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_hour : &ed_cfg.al2_hour;
                    uint8_t *am = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_min : &ed_cfg.al2_min;
                    uint8_t *md = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_mode : &ed_cfg.al2_mode;
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_ALRMS;
                    } else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int delta = (btn == BTN_UP) ? 1 : -1;
                        uint8_t ampm_f = st.settings.fmt_24h ? 0xFFu : 3u;
                        uint8_t mode_f = st.settings.fmt_24h ? 3u : 4u;
                        if (edit_field == 0) *en = (uint8_t)(!*en);
                        else if (edit_field == 1) {
                            if (!st.settings.fmt_24h) {
                                uint8_t pm = (*ah >= 12u) ? 12u : 0u;
                                uint8_t h12 = (uint8_t)(((*ah % 12u) + delta + 12) % 12);
                                *ah = (uint8_t)(pm + h12);
                            } else {
                                *ah = (uint8_t)((*ah + delta + 24) % 24);
                            }
                        } else if (edit_field == 2) *am = (uint8_t)((*am + delta * (int)key_step + 60) % 60);
                        else if (edit_field == ampm_f) *ah = (uint8_t)((*ah + 12u) % 24u);
                        else if (edit_field == mode_f) *md = (uint8_t)((*md + delta + 4) % 4);
                    } else if (btn == BTN_INPUT) {
                        uint8_t last_f = st.settings.fmt_24h ? 3u : 4u;
                        if (edit_field < last_f) edit_field++;
                        else {
                            clock_settings_t out = st.settings;
                            if (screen == VIEW_EDIT_AL1) {
                                out.al1_en = ed_cfg.al1_en; out.al1_hour = ed_cfg.al1_hour;
                                out.al1_min = ed_cfg.al1_min; out.al1_mode = ed_cfg.al1_mode;
                            } else {
                                out.al2_en = ed_cfg.al2_en; out.al2_hour = ed_cfg.al2_hour;
                                out.al2_min = ed_cfg.al2_min; out.al2_mode = ed_cfg.al2_mode;
                            }
                            st.settings = out;
                            send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out);
                            send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                            saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                            if (*en) {
                                int32_t cur_m = (int32_t)st.hour * 60 + st.min;
                                int32_t tgt_m = (int32_t)(*ah) * 60 + (*am);
                                int32_t diff = tgt_m - cur_m;
                                if (diff <= 0) diff += 1440;
                                snprintf(al_eta_buf, sizeof(al_eta_buf), "IN %02ldH %02ldM",
                                         (long)(diff / 60), (long)(diff % 60));
                                al_eta_until_ms = saved_hud_until_ms + 2400u;
                            }
                            screen = VIEW_CLOCK;
                        }
                    }
                    break;
                }

                case VIEW_EDIT_AL3:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_ALRMS;
                    } else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int delta = (btn == BTN_UP) ? 1 : -1;
                        uint8_t ampm_f = st.settings.fmt_24h ? 0xFFu : 3u;
                        uint8_t mode_f = st.settings.fmt_24h ? 3u : 4u;
                        if (edit_field == 0) ed_ext.al3_en = (uint8_t)!ed_ext.al3_en;
                        else if (edit_field == 1) {
                            if (!st.settings.fmt_24h) {
                                uint8_t pm = (ed_ext.al3_hour >= 12u) ? 12u : 0u;
                                uint8_t h12 = (uint8_t)(((ed_ext.al3_hour % 12u) + delta + 12) % 12);
                                ed_ext.al3_hour = (uint8_t)(pm + h12);
                            } else {
                                ed_ext.al3_hour = (uint8_t)((ed_ext.al3_hour + delta + 24) % 24);
                            }
                        } else if (edit_field == 2) ed_ext.al3_min = (uint8_t)((ed_ext.al3_min + delta * (int)key_step + 60) % 60);
                        else if (edit_field == ampm_f) ed_ext.al3_hour = (uint8_t)((ed_ext.al3_hour + 12u) % 24u);
                        else if (edit_field == mode_f) ed_ext.al3_mode = (uint8_t)((ed_ext.al3_mode + delta + 4) % 4);
                        else ed_ext.al3_gentle = (uint8_t)!ed_ext.al3_gentle;
                    } else if (btn == BTN_INPUT) {
                        uint8_t last_f = st.settings.fmt_24h ? 4u : 5u;
                        if (edit_field < last_f) edit_field++;
                        else {
                            if (ed_ext.al3_en) {
                                uint16_t today = days_since_2000(st.year, st.month, st.date);
                                uint16_t now_m = (uint16_t)st.hour * 60u + st.min;
                                uint16_t tgt_m = (uint16_t)ed_ext.al3_hour * 60u + ed_ext.al3_min;
                                ed_ext.al3_anchor_day = (tgt_m > now_m) ? today : (uint16_t)(today + 1u);
                            }
                            send_ext_cmd(shared, lock, &ed_ext);
                            send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                            st.ext = ed_ext;
                            saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                            screen = VIEW_CLOCK;
                        }
                    }
                    break;

                case VIEW_EDIT_LOCK:
                    if (btn == BTN_MENU || btn == BTN_POWER) { send_audio_cue(shared, lock, AUDIO_CUE_BACK); cancel_hud_until_ms = now_ms + 500u; screen = VIEW_SUB_SETUP; }
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        menu_old_str = ed_ext.desk_lock ? STR_LOCK_ON : STR_LOCK_OFF;
                        ed_ext.desk_lock = (uint8_t)!ed_ext.desk_lock;
                        menu_new_str = ed_ext.desk_lock ? STR_LOCK_ON : STR_LOCK_OFF;
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        send_ext_cmd(shared, lock, &ed_ext);
                        send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                        st.ext.desk_lock = ed_ext.desk_lock;
                        saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                        screen = VIEW_CLOCK;
                    }
                    break;

                case VIEW_EDIT_TEMP_CAL:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_SETUP;
                    } else if ((btn == BTN_UP && ed_ext.temp_offset_q2 < 20) ||
                               (btn == BTN_DOWN && ed_ext.temp_offset_q2 > -20)) {
                        int16_t oq0 = ed_ext.temp_offset_q2;
                        int16_t ao0 = (oq0 < 0) ? (int16_t)(-oq0) : oq0;
                        snprintf(slide_old_buf, sizeof(slide_old_buf), "CAL %s%d.%02dC",
                                 (oq0 < 0) ? "-" : "+", ao0 / 4, (ao0 % 4) * 25);
                        if (btn == BTN_UP) ed_ext.temp_offset_q2++;
                        else ed_ext.temp_offset_q2--;
                        int16_t oq1 = ed_ext.temp_offset_q2;
                        int16_t ao1 = (oq1 < 0) ? (int16_t)(-oq1) : oq1;
                        snprintf(slide_new_buf, sizeof(slide_new_buf), "CAL %s%d.%02dC",
                                 (oq1 < 0) ? "-" : "+", ao1 / 4, (ao1 % 4) * 25);
                        menu_old_str = slide_old_buf; menu_new_str = slide_new_buf;
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        send_ext_cmd(shared, lock, &ed_ext);
                        send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                        st.ext.temp_offset_q2 = ed_ext.temp_offset_q2;
                        saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                        screen = VIEW_CLOCK;
                    }
                    break;

                case VIEW_EDIT_SMART:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_SETUP;
                    } else if (btn == BTN_UP || btn == BTN_DOWN) {
                        uint8_t prev_sm = (uint8_t)EXT_GET_SMART(ed_ext);
                        uint8_t next_sm = (uint8_t)(prev_sm ^ 1u);
                        EXT_SET_SMART(ed_ext, next_sm);
                        menu_old_str = prev_sm ? STR_SMART_ON : STR_SMART_OFF;
                        menu_new_str = next_sm ? STR_SMART_ON : STR_SMART_OFF;
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        ext_settings_t out = st.ext;
                        EXT_SET_SMART(out, EXT_GET_SMART(ed_ext));
                        st.ext.smart_mode = out.smart_mode;
                        send_ext_cmd(shared, lock, &out);
                        send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                        saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                        screen = VIEW_CLOCK;
                    }
                    break;

                case VIEW_EDIT_ANIM_SPEED: {
                    static const char *const SPD_NAMES[4] = {
                        STR_SPD_SMOOTH, STR_SPD_ZEN, STR_SPD_CLASSIC, STR_SPD_TURBO
                    };
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_SETUP;
                    } else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int d = (btn == BTN_UP) ? 1 : 3;
                        uint8_t prev_s = (uint8_t)EXT_GET_ANIM_SPEED(ed_ext);
                        uint8_t s = (uint8_t)((prev_s + d) & 0x03u);
                        EXT_SET_ANIM_SPEED(ed_ext, s);
                        menu_old_str = SPD_NAMES[prev_s];
                        menu_new_str = SPD_NAMES[s];
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        anim_set_global_speed((anim_speed_t)EXT_GET_ANIM_SPEED(ed_ext));
                        send_ext_cmd(shared, lock, &ed_ext);
                        send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                        st.ext.anim_cfg = ed_ext.anim_cfg;
                        saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                        screen = VIEW_CLOCK;
                    }
                } break;

                case VIEW_EDIT_DIGIT_FX:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        cancel_hud_until_ms = now_ms + 500u;
                        screen = VIEW_SUB_SETUP;
                    } else if (btn == BTN_UP || btn == BTN_DOWN) {
                        uint8_t cur_x = (uint8_t)EXT_GET_FX_EXT(ed_ext);
                        uint8_t idx = cur_x ? (uint8_t)(4u + cur_x) : (uint8_t)EXT_GET_DIGIT_FX(ed_ext);
                        int d = (btn == BTN_UP) ? 1 : 21;
                        idx = (uint8_t)((idx + d) % 22u);
                        if (idx < 5u) { EXT_SET_DIGIT_FX(ed_ext, idx); EXT_SET_FX_EXT(ed_ext, 0u); }
                        else { EXT_SET_FX_EXT(ed_ext, (uint8_t)(idx - 4u)); }
                    } else if (btn == BTN_INPUT) {
                        ext_settings_t out_ext = st.ext;
                        out_ext.anim_cfg = ed_ext.anim_cfg;
                        EXT_SET_FX_EXT(out_ext, EXT_GET_FX_EXT(ed_ext));
                        st.ext = out_ext;
                        send_ext_cmd(shared, lock, &out_ext);
                        send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                        saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                        screen = VIEW_CLOCK;
                    }
                    break;

                case VIEW_EDIT_CHIME:
                    if (btn == BTN_MENU || btn == BTN_POWER) { send_audio_cue(shared, lock, AUDIO_CUE_BACK); cancel_hud_until_ms = now_ms + 500u; screen = VIEW_SUB_ALRMS; }
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        menu_old_str = ed_cfg.chime_en ? STR_CHIME_ON : STR_CHIME_OFF;
                        ed_cfg.chime_en = (uint8_t)!ed_cfg.chime_en;
                        menu_new_str = ed_cfg.chime_en ? STR_CHIME_ON : STR_CHIME_OFF;
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) { clock_settings_t out = st.settings; out.chime_en = ed_cfg.chime_en; st.settings.chime_en = out.chime_en; send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out); send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    break;

                case VIEW_EDIT_FMT:
                    if (btn == BTN_MENU || btn == BTN_POWER) { send_audio_cue(shared, lock, AUDIO_CUE_BACK); cancel_hud_until_ms = now_ms + 500u; screen = VIEW_SUB_SETUP; }
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        menu_old_str = ed_cfg.fmt_24h ? STR_FMT_24H : STR_FMT_12H;
                        ed_cfg.fmt_24h = (uint8_t)!ed_cfg.fmt_24h;
                        menu_new_str = ed_cfg.fmt_24h ? STR_FMT_24H : STR_FMT_12H;
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) { clock_settings_t out = st.settings; out.fmt_24h = ed_cfg.fmt_24h; st.settings.fmt_24h = out.fmt_24h; send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out); send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    break;

                case VIEW_EDIT_BRT:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK); cancel_hud_until_ms = now_ms + 500u;
                        if (st.usb_present) fader_set_target(&fader, compute_usb_brightness(&st), 0, false, now_ms);
                        screen = VIEW_SUB_SETUP;
                    } else if ((btn == BTN_UP && ed_cfg.brightness < 16u) ||
                               (btn == BTN_DOWN && ed_cfg.brightness > 0u)) {
                        if (ed_cfg.brightness == 0u) snprintf(slide_old_buf, sizeof(slide_old_buf), "%s", STR_AUTO_BRIGHT);
                        else snprintf(slide_old_buf, sizeof(slide_old_buf), "BRIGHT %02u", ed_cfg.brightness);
                        if (btn == BTN_UP) ed_cfg.brightness++;
                        else ed_cfg.brightness--;
                        if (ed_cfg.brightness == 0u) snprintf(slide_new_buf, sizeof(slide_new_buf), "%s", STR_AUTO_BRIGHT);
                        else snprintf(slide_new_buf, sizeof(slide_new_buf), "BRIGHT %02u", ed_cfg.brightness);
                        menu_old_str = slide_old_buf; menu_new_str = slide_new_buf;
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        clock_settings_t out = st.settings;
                        out.brightness = ed_cfg.brightness;
                        send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out);
                        send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                        st.settings.brightness = out.brightness;
                        saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                        screen = VIEW_CLOCK;
                    }
                    if (btn != BTN_MENU && btn != BTN_POWER && st.usb_present) {
                        uint8_t preview_b = compute_usb_brightness_val(ed_cfg.brightness, (uint8_t)EXT_GET_SMART(st.ext),
                                                                       st.hour, st.min);
                        fader_set_target(&fader, preview_b, 0, false, now_ms);
                    }
                    break;

                case VIEW_EDIT_SND:
                    if (btn == BTN_MENU || btn == BTN_POWER) { send_audio_cue(shared, lock, AUDIO_CUE_BACK); cancel_hud_until_ms = now_ms + 500u; screen = VIEW_SUB_SETUP; }
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        menu_old_str = ed_cfg.sound_en ? STR_SOUND_ON : STR_SOUND_OFF;
                        ed_cfg.sound_en = (uint8_t)!ed_cfg.sound_en;
                        menu_new_str = ed_cfg.sound_en ? STR_SOUND_ON : STR_SOUND_OFF;
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) { clock_settings_t out = st.settings; out.sound_en = ed_cfg.sound_en; st.settings.sound_en = out.sound_en; send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out); send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    break;
            }
        }

        // Deferred EEPROM save after AUTO brightness adjustment settles -> show SAVED
        if (brt_dirty && (int32_t)(now_ms - brt_save_at_ms) >= 0) {
            brt_dirty = false;
            brt_hud_until_ms = 0;
            saved_hud_until_ms = now_ms + SAVED_HUD_MS;
            clock_settings_t out = st.settings;
            out.brightness = ed_cfg.brightness;
            send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out);
            send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
            st.settings.brightness = out.brightness; // Prevent EMI_REFRESH_MS reverting before Core 0 ticks
        }

        // Pre-alarm visual sunrise (USB, 1..3 min before AL1/AL2)
        if (is_pre_alarm_sunrise(&st)) {
            if (!sunrise_active) {
                sunrise_active = true;
                if (disp_sleep) { disp_sleep = false; max7219_set_shutdown(false); }
                fader_set_target(&fader, 0x0Fu, 12000u, false, now_ms);
            }
        } else {
            sunrise_active = false;
        }

        // Periodic MAX7219 register refresh (10s, skip during active show breathing or AUTO drag)
        if ((int32_t)(now_ms - next_emi_ms) >= 0) {
            if (screen != VIEW_PLAY_SHOW && !brt_dirty) {
                uint8_t brt = st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS;
                if (st.usb_present && !disp_sleep && !sunrise_active && !fader.pending_shutdown && fader.cur == fader.target && screen != VIEW_EDIT_BRT && st.alarm_ringing == 0 && peek_until_ms == 0) {
                    fader_set_target(&fader, brt, 1500u, false, now_ms);
                }
                max7219_refresh_registers_per_mod(active_mod_brt, disp_sleep);
            }
            next_emi_ms = now_ms + EMI_REFRESH_MS;
        }

        // Tick hardware-intensity fader when not in ambient show mode
        if (screen != VIEW_PLAY_SHOW && !brt_dirty && fader_tick(&fader, now_ms)) {
            disp_sleep = true;
            max7219_set_shutdown(true);
        }

        // Update uniform hardware intensity across all 5 modules (with optional hourly shimmer wave)
        if (screen != VIEW_PLAY_SHOW && screen != VIEW_SKY && !disp_sleep) {
            bool hud_active = pwr_stopping || (usb_anim_kind != 0u) ||
                              hud_active_until(&snz_off_until_ms, now_ms) ||
                              hud_active_until(&off_hud_until_ms, now_ms) ||
                              hud_active_until(&snooze_hud_until_ms, now_ms) ||
                              hud_active_until(&saved_hud_until_ms, now_ms) ||
                              hud_active_until(&al_eta_until_ms, now_ms) ||
                              hud_active_until(&brt_hud_until_ms, now_ms);
            uint8_t base_b = fader.cur;
            if (hud_active_until(&lp_pulse_until_ms, now_ms)) {
                uint8_t pv = (uint8_t)(base_b + 3u);
                base_b = (pv > 15u) ? 15u : pv;
            }
            for (int m = 0; m < MAX7219_NUM_MODULES; m++) active_mod_brt[m] = base_b;

            bool shimmer_active = false;
            if (screen == VIEW_CLOCK && st.usb_present && st.ext.smart_mode && !hud_active && shimmer_start_ms != 0) {
                uint32_t el = now_ms - shimmer_start_ms;
                if (el < 350u) {
                    int crest = (int)((el * 5u) / 350u);
                    if (crest >= 0 && crest < MAX7219_NUM_MODULES) {
                        uint8_t v = (uint8_t)(active_mod_brt[crest] + 4u);
                        active_mod_brt[crest] = (v > 15u) ? 15u : v;
                        shimmer_active = true;
                    }
                } else {
                    shimmer_start_ms = 0;
                }
            }
            if (shimmer_active) {
                max7219_set_module_intensities(active_mod_brt);
            } else {
                max7219_set_intensity(base_b);
            }
        }

        if (screen != prev_screen) {
            if (prev_screen == VIEW_EDIT_FONT) {
                uint8_t saved_fn = (uint8_t)EXT_GET_FONT(st.ext);
                font_bold7x8_set_style(saved_fn);
                font5x7_set_style(saved_fn);
            }
            if (screen == VIEW_CLOCK || screen == VIEW_PLAY_GAME || screen == VIEW_PLAY_SHOW) {
                menu_slide_step = 0;
            }
            edit_odo_init = false;
            tmr_odo_init = false;
            prev_edit_field = 0xFF;
            if (prev_screen == VIEW_CLOCK) clock_left_ms = now_ms;
            if (screen == VIEW_CLOCK && (uint32_t)(now_ms - clock_left_ms) > 2000u) { clock_resnap = true; memset(fx_cur, 0, sizeof(fx_cur)); }
            if (screen == VIEW_PLAY_SHOW || screen == VIEW_PLAY_GAME) {
                uint8_t base = st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS;
                uint8_t cap = (uint8_t)(base * APP_SHOW_CAP_SPAN + APP_SHOW_CAP_MIN);
                max7219_set_intensity_cap((cap > 15u) ? 15u : cap);
            } else if (prev_screen == VIEW_PLAY_SHOW || prev_screen == VIEW_PLAY_GAME) {
                max7219_set_intensity_cap(0x0Fu);
            }
            prev_screen = screen;
        }
        if (edit_field != prev_edit_field) { edit_odo_init = false; prev_edit_field = edit_field; }
        // Render active screen
        if (!disp_sleep) {
            char line[64];
            bool toast_cancel = hud_active_until(&cancel_hud_until_ms, now_ms);
            bool toast_lock   = hud_active_until(&lock_hud_until_ms, now_ms);
            bool toast_tmr    = tmr_done && screen != VIEW_TIMER && screen != VIEW_PLAY_GAME && ((now_ms / 500u) & 1u);
            if (screen != VIEW_CLOCK && (toast_cancel || toast_lock || toast_tmr)) {
                if (toast_cancel) max7219_draw_text(STR_CANCEL);
                else if (toast_lock) draw_or_scroll(lock_hud_str, now_ms);
                else max7219_draw_text(STR_TIMER_DONE);
            } else if (screen == VIEW_CLOCK) {
                uint8_t disp_hr = st.hour;
                if (!st.settings.fmt_24h) {
                    disp_hr = st.hour % 12u;
                    if (disp_hr == 0) disp_hr = 12;
                }
                int8_t target_d[4] = {
                    (int8_t)((!st.settings.fmt_24h && disp_hr < 10) ? -1 : (disp_hr / 10)),
                    (int8_t)(disp_hr % 10),
                    (int8_t)(st.min / 10),
                    (int8_t)(st.min % 10)
                };

                if (first_frame) {
                    anim_set_global_speed((anim_speed_t)EXT_GET_ANIM_SPEED(st.ext));
                    memcpy(cur_d, target_d, sizeof(cur_d));
                    for (int i = 0; i < 4; i++) {
                        old_d[i] = -1;
                        if (st.usb_present) {
                            anim_tween_start(&digit_tw[i], 0, (EXT_GET_DIGIT_FX(st.ext) == 2u) ? 11 : 8, 340u, (uint16_t)(i * 75u), EASE_OUT_BACK, now_ms);
                            slide_step[i] = 1;
                        } else {
                            digit_tw[i].active = false;
                            slide_step[i] = 0;
                        }
                    }
                    if (st.usb_present && !disp_sleep) {
                        fader_set_target(&fader, compute_usb_brightness(&st), 20u, false, now_ms);
                    }
                    first_frame = false;
                } else {
                    bool hr_chg = (target_d[0] != cur_d[0] || target_d[1] != cur_d[1]);
                    bool midnight = hr_chg && (st.hour == 0u && st.min == 0u);
                    uint8_t rfx = 0u;
                    bool any_chg = false;
                    for (int i = 0; i < 4; i++) if (target_d[i] != cur_d[i]) any_chg = true;
                    if (any_chg && st.usb_present) rfx = fx_resolve(&st, hr_chg, midnight, &fx_seed);
                    uint32_t k = 0;
                    for (int i = 3; i >= 0; i--) {
                        if (target_d[i] != cur_d[i]) {
                            if (st.usb_present && rfx != 0u) {
                                old_d[i] = cur_d[i];
                                cur_d[i] = target_d[i];
                                fx_cur[i] = rfx;
                                fx_dur[i] = anim_scale_dur(fx_base_dur_ms(rfx));
                                fx_t0[i] = now_ms + k * anim_scale_dur(60u);
                                digit_tw[i].active = false;
                                slide_step[i] = 0;
                                k++;
                            } else if (st.usb_present) {
                                old_d[i] = cur_d[i];
                                cur_d[i] = target_d[i];
                                fx_cur[i] = 0u;
                                anim_tween_start(&digit_tw[i], 0, (EXT_GET_DIGIT_FX(st.ext) == 2u) ? 11 : 8, 340u, 0u, EASE_IN_OUT_SINE, now_ms);
                                slide_step[i] = 1;
                            } else {
                                old_d[i] = target_d[i];
                                cur_d[i] = target_d[i];
                                fx_cur[i] = 0u;
                                digit_tw[i].active = false;
                                slide_step[i] = 0;
                            }
                        }
                    }
                }

                if (st.usb_present) {
                    for (int i = 0; i < 4; i++) {
                        if (digit_tw[i].active) {
                            int32_t px = anim_tween_eval_px(&digit_tw[i], now_ms);
                            if (!digit_tw[i].active || px >= ((EXT_GET_DIGIT_FX(st.ext) == 2u) ? 11 : 8)) {
                                slide_step[i] = 0;
                                old_d[i] = cur_d[i];
                            } else {
                                slide_step[i] = (uint8_t)((px < 1) ? 1 : px);
                            }
                        }
                    }
                }

                if (st.usb_present) {
                    if (st.ext.smart_mode && is_night_window(st.hour, st.min)) {
                        wave_frame = 0; // Nighttime zero-motion mode
                    } else if ((int32_t)(now_ms - next_anim_ms) >= 0) {
                        next_anim_ms = now_ms + 180u;
                        wave_frame = (uint8_t)((wave_frame + 1u) & 3u);
                    }
                }

                if (pwr_stopping) {
                    render_power_stop_bar(now_ms - pwr_stop_start_ms);
                } else if (usb_anim_kind == 1u) {
                    render_usb_plug_anim(now_ms - usb_anim_start_ms);
                } else if (usb_anim_kind == 2u) {
                    render_usb_unplug_anim(now_ms - usb_anim_start_ms);
                } else if (hud_active_until(&rst_done_until_ms, now_ms)) {
                    draw_or_scroll(STR_RST_DONE, now_ms);
                } else if (qt_active) {
                    max7219_draw_text(qt_buf);
                } else if (hud_active_until(&cancel_hud_until_ms, now_ms)) {
                    max7219_draw_text(STR_CANCEL);
                } else if (hud_active_until(&lock_hud_until_ms, now_ms)) {
                    draw_or_scroll(lock_hud_str, now_ms);
                } else if (hud_active_until(&snz_off_until_ms, now_ms)) {
                    draw_or_scroll(STR_SNOOZE_OFF, now_ms);
                } else if (hud_active_until(&off_hud_until_ms, now_ms)) {
                    draw_or_scroll(STR_ALARM_OFF, now_ms);
                } else if (hud_active_until(&snooze_hud_until_ms, now_ms)) {
                    render_snooze_anim(now_ms);
                } else if (hud_active_until(&saved_hud_until_ms, now_ms)) {
                    max7219_draw_text(STR_SAVED);
                } else if (hud_active_until(&al_eta_until_ms, now_ms)) {
                    draw_or_scroll(al_eta_buf, now_ms);
                } else if (hud_active_until(&brt_hud_until_ms, now_ms)) {
                    uint16_t bdur = anim_scale_dur(180u);
                    if (b_step_t > 0) {
                        uint32_t el = now_ms - b_slide_start_t_ms;
                        if (el >= bdur) { b_step_t = 0; b_old_t = b_cur_t; }
                        else { uint8_t px = ease_out_px(el, bdur, 8u); b_step_t = (px < 1u) ? 1u : px; }
                    }
                    if (b_step_o > 0) {
                        uint32_t el = now_ms - b_slide_start_o_ms;
                        if (el >= bdur) { b_step_o = 0; b_old_o = b_cur_o; }
                        else { uint8_t px = ease_out_px(el, bdur, 8u); b_step_o = (px < 1u) ? 1u : px; }
                    }
                    uint8_t show_b = brt_dirty ? ed_cfg.brightness : st.settings.brightness;
                    render_brt_hud(b_old_t, b_cur_t, b_step_t,
                                   b_old_o, b_cur_o, b_step_o, show_b);
                } else if (!st.rtc_ok) {
                    draw_or_scroll(STR_NO_RTC, now_ms);
                } else if (key_fault) {
                    draw_or_scroll(STR_KEY_ERR, now_ms);
                } else if (st.rtc_osf && ((now_ms / 1000u) & 1u)) {
                    draw_or_scroll(STR_SET_TIME, now_ms);
                } else if (EXT_GET_FACE(st.ext) == 1u) {
                    // Face 1: HH:MM (5x7) + half-height SS (3x4, rows 4..7) + alarm badge above SS (rows 0..2)
                    bool blink_on = ((now_ms / 250u) & 1u) == 0;
                    uint8_t ffb[MAX7219_NUM_MODULES][8] = {0};
                    char hm[8];
                    snprintf(hm, sizeof(hm), "%02u:%02u", disp_hr, st.min);
                    int x = 0;
                    for (int i = 0; hm[i] != '\0'; i++) {
                        if (hm[i] == ':') {
                            fb_put(ffb, x, 2); fb_put(ffb, x, 5);
                            x += 2;
                        } else {
                            fb_draw_char5x7(ffb, x, 0, hm[i]);
                            x += 6;
                        }
                    }
                    // Bottom half: half-height SS at x=29..35 (rows 4..7)
                    fb_put(ffb, 27, 5); fb_put(ffb, 27, 6);
                    draw_mini_digit_3x4(ffb, 29, 4, (uint8_t)(st.sec / 10u));
                    draw_mini_digit_3x4(ffb, 33, 4, (uint8_t)(st.sec % 10u));
                    // Top half above SS: mini-bell (28..30) + AL1/AL2/AL3 vertical bars (32, 34, 36)
                    if (is_alarm_active(&st, 1u) || is_alarm_active(&st, 2u) || is_alarm_active(&st, 3u)) {
                        bool any_ring = (st.alarm_ringing >= 1u && st.alarm_ringing <= 3u);
                        if (!any_ring || blink_on) {
                            fb_put(ffb, 29, 0);
                            fb_put(ffb, 28, 1); fb_put(ffb, 29, 1); fb_put(ffb, 30, 1);
                            fb_put(ffb, 29, 2);
                        }
                        for (uint8_t aid = 1u; aid <= 3u; aid++) {
                            if (is_alarm_vis(&st, aid, now_ms, blink_on)) {
                                int cx = 32 + (int)(aid - 1u) * 2;
                                fb_put(ffb, cx, 0);
                                fb_put(ffb, cx, 1);
                                fb_put(ffb, cx, 2);
                            }
                        }
                    }
                    max7219_flush(ffb);
                } else if (EXT_GET_FACE(st.ext) == 2u) {
                    // Face 2: HH:MM / Temp + bell & alternating '1'/'2'/'3' badge on right
                    bool blink_on = ((now_ms / 250u) & 1u) == 0;
                    if (((now_ms / 1000u) % 6u) < 4u) snprintf(line, sizeof(line), "%u:%02u", disp_hr, st.min);
                    else { int16_t q = st.temp_c_q2; int16_t a = (q < 0) ? (int16_t)-q : q;
                           snprintf(line, sizeof(line), "%s%d.%dC", (q < 0) ? "-" : "", a / 4, ((a % 4) * 25 + 5) / 10); }
                    uint8_t ffb[MAX7219_NUM_MODULES][8] = {0};
                    text_to_fb(ffb, line);
                    draw_bell_alarm_badge(ffb, 31, 2, &st, now_ms, blink_on);
                    max7219_flush(ffb);
                } else if (EXT_GET_FACE(st.ext) == 3u) {
                    render_face_progress(&st, disp_hr, now_ms, ((now_ms / 250u) & 1u) == 0);
                } else if (EXT_GET_FACE(st.ext) == 4u) {
                    render_face_bcd(&st, disp_hr, now_ms, ((now_ms / 250u) & 1u) == 0);
                } else if (EXT_GET_FACE(st.ext) == 5u) {
                    render_face_day_date(&st, disp_hr, now_ms, ((now_ms / 250u) & 1u) == 0);
                } else if (EXT_GET_FACE(st.ext) == 6u) {
                    render_face_wordish(&st, disp_hr, now_ms, ((now_ms / 250u) & 1u) == 0);
                } else if (EXT_GET_FACE(st.ext) == 7u) {
                    render_face_neon_pulse(&st, disp_hr, now_ms, ((now_ms / 250u) & 1u) == 0);
                } else if (EXT_GET_FACE(st.ext) == 0u && EXT_GET_SMART(st.ext) &&
                           is_night_window(st.hour, st.min) && st.alarm_ringing == 0 && st.snooze_alarm_id == 0) {
                    // Smart Clock Anti-Burn-In Night Face: thin 5x7 digits + quiet bottom-right AL1/AL2/AL3 dots
                    if (!st.settings.fmt_24h) {
                        snprintf(line, sizeof(line), "%2u:%02u%c",
                                 disp_hr, st.min, (st.hour >= 12) ? 'P' : 'A');
                    } else {
                        snprintf(line, sizeof(line), "%02u:%02u", disp_hr, st.min);
                    }
                    uint8_t nfb[MAX7219_NUM_MODULES][8] = {0};
                    text_to_fb(nfb, line);
                    if (st.settings.al1_en) set_px(nfb[4], 7, 7);
                    if (st.settings.al2_en) set_px(nfb[4], 5, 7);
                    if (st.ext.al3_en)      set_px(nfb[4], 3, 7);
                    max7219_flush(nfb);
                } else {
                    render_clock_screen(&st, old_d, cur_d, slide_step,
                                        wave_frame, now_ms, ((now_ms / 250u) & 1u) == 0,
                                        tmr_run, tmr_rem_ms, tmr_set_sec, clock_resnap,
                                        fx_cur, fx_t0, fx_dur, fx_seed);
                    clock_resnap = false;
                }
            } else if (screen == VIEW_PLAY_GAME) {
                uint16_t sc = 0;
                bool eat = false;
                if (!mini_games_step(map_game_btn(btn), down_held, now_ms, &sc, &eat)) {
                    if (game_session_best > sc) sc = game_session_best;
                    if (active_game == GAME_SNAKE && sc > st.settings.snake_hi) {
                        clock_settings_t out = st.settings;
                        out.snake_hi = sc;
                        st.settings.snake_hi = sc;
                        send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out);
                    } else {
                        game_scores_t ns = st.scores;
                        bool dirty = false;
                        if (active_game == GAME_BREAKOUT && sc > ns.breakout_hi) { ns.breakout_hi = sc; dirty = true; }
                        else if (active_game == GAME_SPACE && sc > ns.space_hi) { ns.space_hi = sc; dirty = true; }
                        else if (active_game == GAME_DINO && sc > ns.dino_hi) { ns.dino_hi = sc; dirty = true; }
                        else if (active_game == GAME_JUMP && sc > ns.jump_hi) { ns.jump_hi = sc; dirty = true; }
                        else if (active_game == GAME_PONG && sc > ns.pong_hi) { ns.pong_hi = sc; dirty = true; }
                        if (dirty) {
                            st.scores = ns;
                            send_scores_cmd(shared, lock, &ns);
                        }
                    }
                    fader_set_target(&fader, (st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS), 0, false, now_ms);
                    screen = VIEW_SUB_GAMES;
                } else {
                    if (sc > game_session_best) game_session_best = sc;
                    if (eat && st.settings.sound_en) {
                        send_audio_cue(shared, lock, AUDIO_CUE_TICK);
                    }
                }
            } else if (screen == VIEW_PLAY_SHOW) {
                if (hud_active_until(&shuffle_hud_until_ms, now_ms)) {
                    draw_or_scroll(show_shuffle ? STR_SHUFFLE_ON : STR_SHUFFLE_OFF, now_ms);
                } else {
                    if (show_shuffle && (int32_t)(now_ms - next_shuffle_ms) >= 0) {
                        active_show = (show_id_t)((active_show + 1) % SHOW_COUNT);
                        ambient_shows_start(active_show, now_ms);
                        next_shuffle_ms = now_ms + 45000u;
                    }
                    ambient_shows_step(active_show, now_ms);
                }
            } else if (screen == VIEW_TIMER) {
                uint32_t s = (tmr_rem_ms + 999u) / 1000u;
                snprintf(line, sizeof(line), "%02lu:%02lu",
                         (unsigned long)(s / 60u), (unsigned long)(s % 60u));
                if (tmr_done) {
                    tmr_odo_init = false;
                    max7219_draw_text(STR_TIMER_DONE);
                } else {
                    uint16_t tdur = !st.usb_present ? 0u : (tmr_run ? anim_scale_dur(ODO_EDIT_DUR_MS) : edit_roll_dur(&st, now_ms, last_rep_ms));
                    int8_t tdir = tmr_run ? -1 : edit_dir;
                    draw_odo_text(&tmr_odo, line, tdir, now_ms, tdur, !tmr_odo_init, -1, -1);
                    tmr_odo_init = true;
                }
            } else if (screen == VIEW_STOPWATCH) {
                uint32_t s = sw_elap_ms / 1000u;
                uint32_t tenths = (sw_elap_ms / 100u) % 10u;
                snprintf(line, sizeof(line), "%02lu:%02lu.%lu",
                         (unsigned long)((s / 60u) % 100u), (unsigned long)(s % 60u),
                         (unsigned long)tenths);
                max7219_draw_text(line);
            } else if (hud_active_until(&reboot_hud_until_ms, now_ms)) {
                draw_or_scroll(STR_REBOOTING, now_ms);
            } else if (menu_slide_step > 0 && screen != VIEW_CLOCK &&
                       screen != VIEW_PLAY_GAME && screen != VIEW_PLAY_SHOW) {
                uint16_t mdur = st.usb_present ? anim_scale_dur(menu_slide_dur) : 0u;
                odo_cell_t mc = { .from = 0, .to = 1, .dir = menu_slide_dir, .ovs = 0,
                                  .t0 = menu_slide_start_ms, .dur = mdur };
                int step = odo_cell_off(&mc, 7 + ODO_GAP_ROWS, now_ms);
                if (step >= 7 + ODO_GAP_ROWS) {
                    menu_slide_step = 0;
                    render_menu_transition(menu_old_str, menu_new_str, (uint8_t)(7 + ODO_GAP_ROWS), menu_slide_dir);
                } else {
                    menu_slide_step = (step <= 0) ? 1u : (uint8_t)step;
                    render_menu_transition(menu_old_str, menu_new_str, menu_slide_step, menu_slide_dir);
                }
            } else if (screen == VIEW_INFO) {
                static const char *const DOW_NAMES[8] = {
                    "DAY", "SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY",
                    "THURSDAY", "FRIDAY", "SATURDAY"
                };
                static const char *const MON_NAMES[13] = {
                    "---", "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE",
                    "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"
                };
                // Manual UP/DOWN pagination (no auto-refresh or auto-exit)
                uint8_t pg = info_page;
                if (pg == 0) {
                    const char *dow_str = (st.day >= 1 && st.day <= 7) ? DOW_NAMES[st.day] : DOW_NAMES[0];
                    const char *mon_str = (st.month >= 1 && st.month <= 12) ? MON_NAMES[st.month] : MON_NAMES[0];
                    snprintf(line, sizeof(line), "%s %02u %s 20%02u",
                             dow_str, st.date, mon_str, st.year);
                    draw_or_scroll(line, now_ms);
                } else if (pg == 1) {
                    int16_t q2 = st.temp_c_q2;
                    int16_t hi = st.temp_hi_q2;
                    int16_t lo = st.temp_lo_q2;
                    int16_t mq = st.mcu_temp_q2;
                    int16_t aq = (q2 < 0) ? (int16_t)(-q2) : q2;
                    int16_t ah = (hi < 0) ? (int16_t)(-hi) : hi;
                    int16_t al = (lo < 0) ? (int16_t)(-lo) : lo;
                    int16_t am = (mq < 0) ? (int16_t)(-mq) : mq;
                    snprintf(line, sizeof(line), "TEMP %s%d.%dC  H:%s%d.%d L:%s%d.%d  MCU %s%d.%dC",
                             (q2 < 0) ? "-" : "", aq / 4, ((aq % 4) * 25 + 5) / 10,
                             (hi < 0) ? "-" : "", ah / 4, ((ah % 4) * 25 + 5) / 10,
                             (lo < 0) ? "-" : "", al / 4, ((al % 4) * 25 + 5) / 10,
                             (mq < 0) ? "-" : "", am / 4, ((am % 4) * 25 + 5) / 10);
                    draw_or_scroll(line, now_ms);
                } else if (pg == 2) {
                    if (st.snooze_alarm_id != 0) {
                        snprintf(line, sizeof(line), "SNOOZE %02uM", st.snooze_rem_min);
                    } else if (st.settings.al1_en) {
                        uint8_t h = st.settings.al1_hour;
                        if (!st.settings.fmt_24h) {
                            uint8_t h12 = (h % 12u) ? (h % 12u) : 12u;
                            snprintf(line, sizeof(line), "AL1 %02u:%02u%c", h12, st.settings.al1_min, (h >= 12) ? 'P' : 'A');
                        } else {
                            snprintf(line, sizeof(line), "AL1 %02u:%02u", h, st.settings.al1_min);
                        }
                    } else if (st.settings.al2_en) {
                        uint8_t h = st.settings.al2_hour;
                        if (!st.settings.fmt_24h) {
                            uint8_t h12 = (h % 12u) ? (h % 12u) : 12u;
                            snprintf(line, sizeof(line), "AL2 %02u:%02u%c", h12, st.settings.al2_min, (h >= 12) ? 'P' : 'A');
                        } else {
                            snprintf(line, sizeof(line), "AL2 %02u:%02u", h, st.settings.al2_min);
                        }
                    } else if (st.ext.al3_en) {
                        uint8_t h = st.ext.al3_hour;
                        if (!st.settings.fmt_24h) {
                            uint8_t h12 = (h % 12u) ? (h % 12u) : 12u;
                            snprintf(line, sizeof(line), "AL3 %02u:%02u%c", h12, st.ext.al3_min, (h >= 12) ? 'P' : 'A');
                        } else {
                            snprintf(line, sizeof(line), "AL3 %02u:%02u", h, st.ext.al3_min);
                        }
                    } else {
                        snprintf(line, sizeof(line), "ALARMS OFF");
                    }
                    draw_or_scroll(line, now_ms);
                } else if (pg == 3) {
                    if (st.last_outage_min > 0 || st.cum_bat_min > 0) {
                        snprintf(line, sizeof(line), "CUT %02uM  BAT %02uH%02uM",
                                 st.last_outage_min, st.cum_bat_min / 60u, st.cum_bat_min % 60u);
                        draw_or_scroll(line, now_ms);
                    } else {
                        draw_or_scroll(st.usb_present ? STR_USB_POWER : STR_BATTERY, now_ms);
                    }
                } else {
                    uint8_t pq = moon_phase_q8(st.year, st.month, st.date, st.hour, st.min, st.sec);
                    uint8_t pct = moon_illum_pct(pq);
                    uint8_t age_d = (uint8_t)(((uint32_t)pq * 30u + 128u) >> 8);
                    snprintf(line, sizeof(line), "%s %u%% D%u/29", moon_phase_name(pq), (unsigned)pct, (unsigned)age_d);
                    if ((uint32_t)(now_ms - info_enter_ms) < 2500u) {
                        uint8_t mfb[MAX7219_NUM_MODULES][8] = {0};
                        moon_draw_disc(pq, 1, moon_put_fb, mfb);
                        char pbuf[8];
                        snprintf(pbuf, sizeof(pbuf), "%u%%", (unsigned)pct);
                        int pw = font5x7_measure_text(pbuf);
                        int px = 11 + ((29 > pw) ? (29 - pw) / 2 : 0);
                        for (int i = 0; pbuf[i] != '\0' && px < 40; i++) {
                            const uint8_t *cols = NULL;
                            uint8_t gw = font5x7_get_glyph(pbuf[i], &cols);
                            for (int c = 0; c < (int)gw && px < 40; c++, px++) {
                                for (int r = 0; r < 7; r++) {
                                    if (cols[c] & (1u << r)) set_px(mfb[px / 8], px % 8, r);
                                }
                            }
                            px++;
                        }
                        max7219_flush(mfb);
                    } else {
                        draw_or_scroll(line, now_ms);
                    }
                }
                // Auto-cycle & return to clock only when opened from clock quick-peek (not MENU -> INFO)
                if (info_ret_screen == VIEW_CLOCK) {
                    int w = font5x7_measure_text(line);
                    uint32_t info_dur = (w <= 40) ? 4000u :
                                        (APP_SCROLL_LEAD_MS + APP_SCROLL_TAIL_MS + 2u * (uint32_t)(w - 40) * APP_SCROLL_PX_MS);
                    if (info_page == 4u) info_dur += 2500u;
                    if ((uint32_t)(now_ms - info_enter_ms) >= info_dur) {
                        uint8_t next_pg = (uint8_t)((info_page + 1u) % 5u);
                        if (info_page == 4u && next_pg == 0u) {
                            screen = VIEW_CLOCK;
                        }
                        info_page = next_pg;
                        info_enter_ms = now_ms;
                    }
                }
            } else if (screen == VIEW_SKY) {
                uint8_t sh = (uint8_t)(((int)st.hour + (int)sky_hr_off + 24) % 24);
                bool is_day = (sh >= 6u && sh < 18u);
                uint32_t half_mins = is_day ? (uint32_t)(sh - 6u) * 60u + st.min
                                            : (uint32_t)((sh + 6u) % 12u) * 60u + st.min;
                int x_tgt = 1 + (int)((half_mins * 37u) / 720u);
                if (x_tgt > 38) x_tgt = 38;
                uint32_t el = now_ms - sky_enter_ms;
                int x_cur = x_tgt;
                if (st.usb_present && el < 800u) {
                    x_cur = 1 + (int)(((uint32_t)(x_tgt - 1) * el) / 800u);
                }
                int uc = x_cur - 19;
                int y_cur = (uc * uc * 6) / 361;

                uint8_t sfb[MAX7219_NUM_MODULES][8] = {0};
                /* Tracking dots from left horizon (x=1) up to current body position */
                for (int x = 1; x < x_cur - 2; x += 3) {
                    int u = x - 19;
                    int y = (u * u * 6) / 361;
                    set_px(sfb[x / 8], x % 8, y);
                }

                bool anim_ok = st.usb_present && !(st.ext.smart_mode && is_night_window(st.hour, st.min));
                /* Evening-to-night progressive twinkling starfield (18:00 -> 05:59) */
                if (!is_day) {
                    static const uint8_t SX[10] = {2, 6, 10, 14, 24, 28, 32, 36, 5, 34};
                    static const uint8_t SY[10] = {1, 0,  2,  0,  0,  2,  0,  1, 4,  4};
                    int n_stars = 10;
                    if (sh == 18u) n_stars = 2 + (int)(st.min / 20u);       /* 2..4 at dusk */
                    else if (sh == 19u) n_stars = 5 + (int)(st.min / 12u);  /* 5..9 thickening */
                    else if (sh == 4u) n_stars = 9 - (int)(st.min / 15u);   /* 9..6 pre-dawn */
                    else if (sh == 5u) n_stars = 5 - (int)(st.min / 12u);   /* 5..1 fading out */
                    if (n_stars < 0) n_stars = 0;
                    if (n_stars > 10) n_stars = 10;
                    for (int i = 0; i < n_stars; i++) {
                        int sx = SX[i], sy = SY[i];
                        /* Keep clear of Moon 3x3 icon and human bust */
                        if (sx >= x_cur - 2 && sx <= x_cur + 2 && sy >= y_cur - 2 && sy <= y_cur + 2) continue;
                        if (sx >= 17 && sx <= 21 && sy >= 4) continue;
                        bool on = !anim_ok || (((now_ms / 250u + (uint32_t)i * 3u) & 7u) != 0u);
                        if (on) set_px(sfb[sx / 8], sx % 8, sy);
                    }
                }

                /* Dynamic per-module brightness following the Sun/Moon across modules 0..4 */
                {
                    uint8_t sky_b[MAX7219_NUM_MODULES];
                    int base = (int)fader.cur;
                    int peak = base + (st.usb_present ? (is_day ? 4 : 2) : 0);
                    if (peak > 15) peak = 15;
                    for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
                        int mc = m * 8 + 4;
                        int d = mc - x_cur;
                        if (d < 0) d = -d;
                        /* Falloff: full peak under body, -1 per ~6 columns away */
                        int v = peak - (d / 6);
                        int floor_b = (base > 1) ? (base - 1) : 0;
                        if (v < floor_b) v = floor_b;
                        if (v < 0) v = 0;
                        if (v > 15) v = 15;
                        sky_b[m] = (uint8_t)v;
                    }
                    max7219_set_module_intensities(sky_b);
                }

                /* Compact human bust (head + chest + 2 hands, rows 5..7) */
                set_px(sfb[19 / 8], 19 % 8, 5); /* head */
                set_px(sfb[19 / 8], 19 % 8, 6); /* chest */
                set_px(sfb[19 / 8], 19 % 8, 7); /* base */
                int ly = (x_cur < 17) ? 5 : 6;  /* raise left hand if body is west */
                int ry = (x_cur > 21) ? 5 : 6;  /* raise right hand if body is east */
                set_px(sfb[18 / 8], 18 % 8, ly);
                set_px(sfb[20 / 8], 20 % 8, ry);

                /* Sun (3x3 rotating +/x) or Moon (3x3 crescent + twinkling star) */
                if (is_day) {
                    bool diag = anim_ok && (((now_ms / 800u) & 1u) != 0);
                    static const int8_t DX_PLUS[4] = {0, 0, -1, 1};
                    static const int8_t DY_PLUS[4] = {-1, 1, 0, 0};
                    static const int8_t DX_DIAG[4] = {-1, 1, -1, 1};
                    static const int8_t DY_DIAG[4] = {-1, -1, 1, 1};
                    const int8_t *dx = diag ? DX_DIAG : DX_PLUS;
                    const int8_t *dy = diag ? DY_DIAG : DY_PLUS;
                    if (x_cur >= 0 && x_cur < 40 && y_cur >= 0 && y_cur < 8)
                        set_px(sfb[x_cur / 8], x_cur % 8, y_cur);
                    for (int k = 0; k < 4; k++) {
                        int px = x_cur + dx[k], py = y_cur + dy[k];
                        if (px >= 0 && px < 40 && py >= 0 && py < 8)
                            set_px(sfb[px / 8], px % 8, py);
                    }
                } else {
                    uint8_t pq = moon_phase_q8(st.year, st.month, st.date, st.hour, st.min, st.sec);
                    bool star_on = !anim_ok || (((now_ms / 1000u) & 1u) == 0);
                    draw_moon_3x3(sfb, x_cur, y_cur, pq, star_on);
                }

                max7219_flush(sfb);
                if (sky_ret_screen == VIEW_CLOCK && sky_hr_off == 0 && el >= 8000u) {
                    screen = VIEW_CLOCK;
                }
            } else if (screen == VIEW_SYS_STATS) {
                bool stale = (st.sys.last_ms == 0u) || ((uint32_t)(now_ms - st.sys.last_ms) > 5000u);
                if (stale) {
                    draw_or_scroll(STR_NO_HOST, now_ms);
                } else if (sys_page == 0) {
                    render_sys_stats_4q(&st.sys);
                } else if (sys_page == 1) {
                    snprintf(line, sizeof(line), (st.sys.cpu_pct >= 100u) ? "CPU:%u" : "CPU %u%%", st.sys.cpu_pct);
                    uint8_t sfb[MAX7219_NUM_MODULES][8] = {0};
                    text_to_fb(sfb, line);
                    int lit = (int)((st.sys.cpu_pct * 40u + 50u) / 100u);
                    for (int x = 0; x < lit && x < 40; x++) fb_put(sfb, x, 7);
                    max7219_flush(sfb);
                } else if (sys_page == 2) {
                    snprintf(line, sizeof(line), (st.sys.gpu_pct >= 100u) ? "GPU:%u" : "GPU %u%%", st.sys.gpu_pct);
                    uint8_t sfb[MAX7219_NUM_MODULES][8] = {0};
                    text_to_fb(sfb, line);
                    int lit = (int)((st.sys.gpu_pct * 40u + 50u) / 100u);
                    for (int x = 0; x < lit && x < 40; x++) fb_put(sfb, x, 7);
                    max7219_flush(sfb);
                } else if (sys_page == 3) {
                    snprintf(line, sizeof(line), "RAM %lu.%lu/%lu.%luG",
                             (unsigned long)(st.sys.ram_used_mb / 1024u),
                             (unsigned long)(((st.sys.ram_used_mb % 1024u) * 10u) / 1024u),
                             (unsigned long)(st.sys.ram_total_mb / 1024u),
                             (unsigned long)(((st.sys.ram_total_mb % 1024u) * 10u) / 1024u));
                    draw_or_scroll(line, now_ms);
                } else if (sys_page == 4) {
                    snprintf(line, sizeof(line), "DSK %lu/%luG",
                             (unsigned long)st.sys.disk_used_gb,
                             (unsigned long)st.sys.disk_total_gb);
                    draw_or_scroll(line, now_ms);
                } else {
                    if (st.sys.down_kbps >= 1024u) {
                        snprintf(line, sizeof(line), "DN %lu.%luM UP %luK",
                                 (unsigned long)(st.sys.down_kbps / 1024u),
                                 (unsigned long)(((st.sys.down_kbps % 1024u) * 10u) / 1024u),
                                 (unsigned long)st.sys.up_kbps);
                    } else {
                        snprintf(line, sizeof(line), "DN %luK UP %luK",
                                 (unsigned long)st.sys.down_kbps,
                                 (unsigned long)st.sys.up_kbps);
                    }
                    draw_or_scroll(line, now_ms);
                }
            } else if (screen == VIEW_TOP_MENU) {
                if (font5x7_measure_text(TOP_MENU[top_idx]) <= 38) {
                    draw_text_with_scrollbar(TOP_MENU[top_idx], top_idx, 9);
                } else {
                    draw_or_scroll(TOP_MENU[top_idx], now_ms);
                }
            } else if (screen == VIEW_SUB_ALRMS) {
                draw_or_scroll(SUB_ALRMS[sub_idx], now_ms);
            } else if (screen == VIEW_SUB_GAMES) {
                draw_or_scroll(SUB_GAMES[sub_idx], now_ms);
            } else if (screen == VIEW_SUB_SHOW) {
                if (font5x7_measure_text(SUB_SHOW[sub_idx]) <= 38) {
                    draw_text_with_scrollbar(SUB_SHOW[sub_idx], sub_idx, SHOW_COUNT);
                } else {
                    draw_or_scroll(SUB_SHOW[sub_idx], now_ms);
                }
            } else if (screen == VIEW_SUB_SETUP) {
                draw_or_scroll(SUB_SETUP[sub_idx], now_ms);
            } else if ((screen >= VIEW_EDIT_TIME && screen <= VIEW_EDIT_SMART) &&
                       (uint32_t)(now_ms - last_input_ms) >= 6000u &&
                       (uint32_t)(now_ms - last_input_ms) < 12000u) {
                // One-shot micro-hint after 6 s idle in any editor
                draw_or_scroll(STR_EDIT_HINT, now_ms);
            } else if (screen == VIEW_EDIT_TIME) {
                bool blk = ((now_ms / 250u) & 1u) != 0 && (uint32_t)(now_ms - last_input_ms) > 600u && !odo_row_busy(&edit_odo, now_ms);
                if (!st.settings.fmt_24h) {
                    uint8_t h12 = (ed_h % 12u) ? (ed_h % 12u) : 12u;
                    snprintf(line, sizeof(line), "%02u:%02u%c", h12, ed_m, (ed_h >= 12) ? 'P' : 'A');
                } else {
                    snprintf(line, sizeof(line), "%02u:%02u", ed_h, ed_m);
                }
                int8_t bf = blk ? ((edit_field == 0) ? 0 : 3) : -1;
                int8_t bt = blk ? ((edit_field == 0) ? 1 : 4) : -1;
                draw_odo_text(&edit_odo, line, edit_dir, now_ms, edit_roll_dur(&st, now_ms, last_rep_ms), !edit_odo_init, bf, bt);
                edit_odo_init = true;
            } else if (screen == VIEW_EDIT_DATE) {
                if (edit_field == 0) snprintf(line, sizeof(line), "DAY %02u", ed_d);
                else if (edit_field == 1) snprintf(line, sizeof(line), "MON %02u", ed_mo);
                else snprintf(line, sizeof(line), "Y:20%02u", ed_y);
                draw_odo_text(&edit_odo, line, edit_dir, now_ms, edit_roll_dur(&st, now_ms, last_rep_ms), !edit_odo_init, -1, -1);
                edit_odo_init = true;
            } else if (screen == VIEW_EDIT_AL1 || screen == VIEW_EDIT_AL2) {
                uint8_t en = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_en : ed_cfg.al2_en;
                uint8_t ah = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_hour : ed_cfg.al2_hour;
                uint8_t am = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_min : ed_cfg.al2_min;
                uint8_t md = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_mode : ed_cfg.al2_mode;
                static const char *const AL_MODES[4] = {
                    STR_MODE_DAILY, STR_MODE_WEEKDAYS, STR_MODE_WEEKENDS, STR_MODE_ONCE
                };
                uint8_t time_max_f = st.settings.fmt_24h ? 2u : 3u;
                if (edit_field == 0) draw_or_scroll(en ? STR_ALARM_ON : STR_ALARM_OFF, now_ms);
                else if (edit_field <= time_max_f) {
                    bool blk = ((now_ms / 250u) & 1u) != 0 && (uint32_t)(now_ms - last_input_ms) > 600u && !odo_row_busy(&edit_odo, now_ms);
                    if (!st.settings.fmt_24h) {
                        uint8_t h12 = (ah % 12u) ? (ah % 12u) : 12u;
                        snprintf(line, sizeof(line), "%02u:%02u%c", h12, am, (ah >= 12) ? 'P' : 'A');
                    } else {
                        snprintf(line, sizeof(line), "%02u:%02u", ah, am);
                    }
                    int8_t bf = blk ? ((edit_field == 1) ? 0 : (edit_field == 2) ? 3 : 5) : -1;
                    int8_t bt = blk ? ((edit_field == 1) ? 1 : (edit_field == 2) ? 4 : 5) : -1;
                    draw_odo_text(&edit_odo, line, edit_dir, now_ms, edit_roll_dur(&st, now_ms, last_rep_ms), !edit_odo_init, bf, bt);
                    edit_odo_init = true;
                } else draw_or_scroll(AL_MODES[md & 3u], now_ms);
            } else if (screen == VIEW_EDIT_AL3) {
                static const char *const AL3_MODES[4] = {
                    STR_AL3_ALT_DAY, STR_AL3_WEEKLY, STR_AL3_ALT_WEEK, STR_AL3_MONTHLY
                };
                uint8_t time_max_f = st.settings.fmt_24h ? 2u : 3u;
                uint8_t mode_f     = st.settings.fmt_24h ? 3u : 4u;
                if (edit_field == 0) draw_or_scroll(ed_ext.al3_en ? STR_ALARM_ON : STR_ALARM_OFF, now_ms);
                else if (edit_field <= time_max_f) {
                    bool blk = ((now_ms / 250u) & 1u) != 0 && (uint32_t)(now_ms - last_input_ms) > 600u && !odo_row_busy(&edit_odo, now_ms);
                    if (!st.settings.fmt_24h) {
                        uint8_t h12 = (ed_ext.al3_hour % 12u) ? (ed_ext.al3_hour % 12u) : 12u;
                        snprintf(line, sizeof(line), "%02u:%02u%c", h12, ed_ext.al3_min, (ed_ext.al3_hour >= 12) ? 'P' : 'A');
                    } else {
                        snprintf(line, sizeof(line), "%02u:%02u", ed_ext.al3_hour, ed_ext.al3_min);
                    }
                    int8_t bf = blk ? ((edit_field == 1) ? 0 : (edit_field == 2) ? 3 : 5) : -1;
                    int8_t bt = blk ? ((edit_field == 1) ? 1 : (edit_field == 2) ? 4 : 5) : -1;
                    draw_odo_text(&edit_odo, line, edit_dir, now_ms, edit_roll_dur(&st, now_ms, last_rep_ms), !edit_odo_init, bf, bt);
                    edit_odo_init = true;
                } else if (edit_field == mode_f) {
                    draw_or_scroll(AL3_MODES[ed_ext.al3_mode & 3u], now_ms);
                } else {
                    draw_or_scroll(ed_ext.al3_gentle ? STR_AL3_GENTLE : STR_AL3_LOUD, now_ms);
                }
            } else if (screen == VIEW_EDIT_LOCK) {
                draw_or_scroll(ed_ext.desk_lock ? STR_LOCK_ON : STR_LOCK_OFF, now_ms);
            } else if (screen == VIEW_EDIT_TEMP_CAL) {
                int16_t oq = ed_ext.temp_offset_q2;
                int16_t ao = (oq < 0) ? (int16_t)(-oq) : oq;
                snprintf(line, sizeof(line), "CAL %s%d.%02dC",
                         (oq < 0) ? "-" : "+", ao / 4, (ao % 4) * 25);
                draw_or_scroll(line, now_ms);
            } else if (screen == VIEW_EDIT_FONT) {
                static const char *const FONT_NAMES[8] = {
                    STR_FONT_CLASSIC, STR_FONT_IBM, STR_FONT_ARCADE, STR_FONT_SPECTRUM,
                    STR_FONT_CHUNKY_8X6, STR_FONT_LIGHT_8X6, STR_FONT_CHUNKY_8X, STR_FONT_LIGHT_8X
                };
                draw_or_scroll(FONT_NAMES[EXT_GET_FONT(ed_ext) & 0x07u], now_ms);
            } else if (screen == VIEW_EDIT_SCROLL) {
                static const char *const SCR_SPD[3] = {
                    STR_SCROLL_NORM, STR_SCROLL_SLOW, STR_SCROLL_FAST
                };
                if (edit_field == 0) draw_or_scroll(SCR_SPD[EXT_GET_SCROLL_SPEED(ed_ext) % 3u], now_ms);
                else draw_or_scroll(EXT_GET_SCROLL_MODE(ed_ext) ? STR_SCROLL_LOOP : STR_SCROLL_PING, now_ms);
            } else if (screen == VIEW_BUILD_INFO) {
                if (edit_field == 0) {
                    snprintf(line, sizeof(line), "FW %s %s", __DATE__, __TIME__);
                } else {
                    snprintf(line, sizeof(line), "RP2040 4MB SDK %s", PICO_SDK_VERSION_STRING);
                }
                draw_or_scroll(line, now_ms);
            } else if (screen == VIEW_SUB_RESET) {
                draw_or_scroll(SUB_RESET[rst_idx % 5u], now_ms);
            } else if (screen == VIEW_CONFIRM_RESET) {
                if (rst_holding) {
                    uint32_t held = now_ms - rst_hold_start_ms;
                    render_power_stop_bar((held * ALARM_STOP_HOLD_MS) / 2000u);
                } else {
                    draw_or_scroll(STR_HOLD_INPUT, now_ms);
                }
            } else if (screen == VIEW_CONFIRM_REBOOT) {
                if (reboot_holding) {
                    uint32_t held = now_ms - reboot_hold_start_ms;
                    render_power_stop_bar((held * ALARM_STOP_HOLD_MS) / 2000u);
                } else {
                    draw_or_scroll(STR_REBOOT_ASK, now_ms);
                }
            } else if (screen == VIEW_EDIT_SMART) {
                draw_or_scroll(EXT_GET_SMART(ed_ext) ? STR_SMART_ON : STR_SMART_OFF, now_ms);
            } else if (screen == VIEW_EDIT_ANIM_SPEED) {
                static const char *const SPD_NAMES[4] = {
                    STR_SPD_SMOOTH, STR_SPD_ZEN, STR_SPD_CLASSIC, STR_SPD_TURBO
                };
                draw_or_scroll(SPD_NAMES[EXT_GET_ANIM_SPEED(ed_ext)], now_ms);
            } else if (screen == VIEW_EDIT_DIGIT_FX) {
                static const char *const FX_NAMES[5] = {
                    STR_FX_ROLL, STR_FX_DROP, STR_FX_RAIN, STR_FX_WIPE, STR_FX_ODOMETER
                };
                uint8_t cur_x = (uint8_t)EXT_GET_FX_EXT(ed_ext);
                if (st.usb_present && cur_x >= 1u && cur_x <= 15u && (uint32_t)(now_ms - last_input_ms) >= 1200u) {
                    uint8_t pfb[MAX7219_NUM_MODULES][8] = {0};
                    const int pdx[4] = {8, 16, 25, 33};
                    const uint8_t pd[4] = {1, 2, 3, 4};
                    for (int i = 0; i < 3; i++) {
                        fx_ctx_t k = { pfb, pdx[i] };
                        fx_render(cur_x, font_bold7x8_digit(pd[i]), font_bold7x8_digit(pd[i]), 256u, 1u, fx_put_clock, &k);
                    }
                    uint32_t cyc = (now_ms - last_input_ms - 1200u) % 1400u;
                    uint16_t dur = anim_scale_dur(fx_base_dur_ms(cur_x));
                    uint16_t pq = (dur > 0u && cyc < dur) ? (uint16_t)((cyc * 256u) / dur) : 256u;
                    fx_ctx_t k3 = { pfb, pdx[3] };
                    fx_render(cur_x, font_bold7x8_digit(4), font_bold7x8_digit(5), pq, 7u, fx_put_clock, &k3);
                    set_px(pfb[2], 7, 2); set_px(pfb[3], 0, 2);
                    set_px(pfb[2], 7, 5); set_px(pfb[3], 0, 5);
                    max7219_flush(pfb);
                } else if (cur_x != 0u) {
                    draw_or_scroll(fx_name(cur_x), now_ms);
                } else {
                    uint8_t fi = EXT_GET_DIGIT_FX(ed_ext);
                    draw_or_scroll(FX_NAMES[(fi < 5u) ? fi : 0u], now_ms);
                }
            } else if (screen == VIEW_EDIT_CHIME) {
                draw_or_scroll(ed_cfg.chime_en ? STR_CHIME_ON : STR_CHIME_OFF, now_ms);
            } else if (screen == VIEW_EDIT_FMT) {
                draw_or_scroll(ed_cfg.fmt_24h ? STR_FMT_24H : STR_FMT_12H, now_ms);
            } else if (screen == VIEW_EDIT_BRT) {
                if (ed_cfg.brightness == 0) draw_or_scroll(STR_AUTO_BRIGHT, now_ms);
                else { snprintf(line, sizeof(line), "BRIGHT %02u", ed_cfg.brightness); draw_or_scroll(line, now_ms); }
            } else if (screen == VIEW_EDIT_SND) {
                draw_or_scroll(ed_cfg.sound_en ? STR_SOUND_ON : STR_SOUND_OFF, now_ms);
            }
        }

        // Fixed-timestep 120.0 Hz pacer (20.0 Hz while display is in shutdown)
        uint32_t frame_us = disp_sleep ? APP_SLEEP_FRAME_US : APP_UI_FRAME_US;
        next_frame = delayed_by_us(next_frame, frame_us);
        absolute_time_t now_abs = get_absolute_time();
        if (absolute_time_diff_us(now_abs, next_frame) < 0) {
            next_frame = delayed_by_us(now_abs, frame_us);
        }
        sleep_until(next_frame);
    }
}
```

## `src/anim_engine.h`

```h
#ifndef ANIM_ENGINE_H
#define ANIM_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#define ANIM_Q16_ONE 65536

typedef enum {
    EASE_LINEAR = 0,
    EASE_IN_OUT_SINE,   // (1 - cos(pi*t)) / 2 — symmetric 8-px digit rolls & breathing
    EASE_OUT_QUAD,      // 1 - (1 - t)^2 — snappy menu swipes & card pushes
    EASE_OUT_BACK,      // 1 + c3*(t-1)^3 + c1*(t-1)^2 — 1-px tactile overshoot settle
    EASE_IN_CUBIC,      // t^3 — magnetic CRT collapse & gravity drop exit
    EASE_OUT_BOUNCE     // Playful damped bounce
} anim_ease_t;

typedef enum {
    ANIM_SPEED_SMOOTH = 0,  // 1.5x duration (default)
    ANIM_SPEED_ZEN,         // 2.3x duration
    ANIM_SPEED_CLASSIC,     // 1.0x duration
    ANIM_SPEED_TURBO        // 0.65x duration
} anim_speed_t;

typedef struct {
    int32_t     from_q16;
    int32_t     to_q16;
    uint32_t    start_ms;
    uint16_t    dur_ms;
    uint16_t    delay_ms;   // Built-in stagger
    anim_ease_t ease;
    bool        active;     // Explicit state — prevents Frame-0 snap bug
} anim_tween_t;

typedef struct {
    int32_t pos_q16;
    int32_t vel_q16;
    int32_t target_q16;
    int32_t stiffness;      // k (e.g. 180)
    int32_t damping;        // c (e.g. 26 critical, 15 bouncy)
    bool    settled;
} anim_spring_t;

void     anim_set_global_speed(anim_speed_t spd);
uint16_t anim_scale_dur(uint16_t base_ms);
uint16_t anim_speed_q8_factor(void);

int32_t  anim_ease_eval(anim_ease_t ease, uint32_t t_q16);

void     anim_tween_start(anim_tween_t *tw, int32_t from_px, int32_t to_px,
                          uint16_t base_dur_ms, uint16_t delay_ms,
                          anim_ease_t ease, uint32_t now_ms);
int32_t  anim_tween_eval_q16(anim_tween_t *tw, uint32_t now_ms);
int32_t  anim_tween_eval_px(anim_tween_t *tw, uint32_t now_ms);

void     anim_spring_init(anim_spring_t *sp, int32_t pos_px, int32_t k, int32_t c);
void     anim_spring_set_target(anim_spring_t *sp, int32_t target_px);
int32_t  anim_spring_step_px(anim_spring_t *sp);

#endif // ANIM_ENGINE_H
```

## `src/anim_engine.c`

```c
// ============================================================================
// anim_engine.c — Fixed-point Q16 easing, tweening, and spring physics engine
// ============================================================================
// All arithmetic is integer-only (Q16.16) so it runs smoothly at 120 Hz on the
// RP2040 Cortex-M0+ without an FPU or heap allocation.
// ============================================================================

#include "anim_engine.h"

// 33-entry Q16 LUT for (1 - cos(pi * t)) / 2, t in [0..1]
static const uint16_t SINE_IN_OUT_LUT[33] = {
        0,   157,   628,  1408,  2491,  3867,  5523,  7442,
     9607, 11997, 14587, 17352, 20265, 23297, 26420, 29601,
    32768, 35935, 39116, 42239, 45271, 48184, 50949, 53539,
    55929, 58094, 60013, 61669, 63045, 64128, 64908, 65379,
    65535
};

// Active global animation speed preset (controlled via SETTINGS -> ANIM SPEED)
static anim_speed_t s_global_speed = ANIM_SPEED_SMOOTH;

// Set the global animation speed preset; invalid values fall back to SMOOTH.
void anim_set_global_speed(anim_speed_t spd) {
    if (spd > ANIM_SPEED_TURBO) spd = ANIM_SPEED_SMOOTH; // Clamp unknown IDs
    s_global_speed = spd;
}

// Scale a nominal duration in milliseconds by the active speed preset.
uint16_t anim_scale_dur(uint16_t base_ms) {
    uint32_t pct = 150u;
    switch (s_global_speed) {
        case ANIM_SPEED_SMOOTH:  pct = 150u; break; // Relaxed 1.5x duration
        case ANIM_SPEED_ZEN:     pct = 230u; break; // Ultra-slow 2.3x duration
        case ANIM_SPEED_CLASSIC: pct = 100u; break; // Nominal 1.0x duration
        case ANIM_SPEED_TURBO:   pct = 65u;  break; // Snappy 0.65x duration
    }
    uint32_t scaled = ((uint32_t)base_ms * pct + 50u) / 100u; // Rounded scale
    if (scaled < 16u) scaled = 16u;       // Enforce >= ~2 frames at 120 Hz
    if (scaled > 60000u) scaled = 60000u; // Guard against uint16_t overflow
    return (uint16_t)scaled;
}

// Return a Q8 velocity multiplier (256 = 1.0x) matching the active speed preset.
uint16_t anim_speed_q8_factor(void) {
    switch (s_global_speed) {
        case ANIM_SPEED_SMOOTH:  return 170u; // ~0.66x speed
        case ANIM_SPEED_ZEN:     return 110u; // ~0.43x speed
        case ANIM_SPEED_CLASSIC: return 256u; // 1.00x speed
        case ANIM_SPEED_TURBO:   return 390u; // ~1.52x speed
        default:                 return 170u;
    }
}

// Evaluate an easing curve at normalized Q16 progress t_q16 in [0..65536].
int32_t anim_ease_eval(anim_ease_t ease, uint32_t t_q16) {
    if (t_q16 >= (uint32_t)ANIM_Q16_ONE) return ANIM_Q16_ONE; // Clamp >= 1.0

    switch (ease) {
        case EASE_LINEAR:
            return (int32_t)t_q16;

        case EASE_IN_OUT_SINE: {
            // Linearly interpolate between adjacent entries in the 33-point LUT
            uint32_t idx  = t_q16 >> 11;    // Upper 5 bits select interval 0..31
            uint32_t frac = t_q16 & 0x7FFu; // Lower 11 bits are intra-interval weight
            uint32_t a    = SINE_IN_OUT_LUT[idx];
            uint32_t b    = SINE_IN_OUT_LUT[idx + 1u];
            return (int32_t)(a + (((b - a) * frac) >> 11));
        }

        case EASE_OUT_QUAD: {
            // 1 - (1 - t)^2
            int64_t inv = (int64_t)ANIM_Q16_ONE - (int64_t)t_q16;
            return (int32_t)(ANIM_Q16_ONE - (int32_t)((inv * inv) >> 16));
        }

        case EASE_IN_CUBIC: {
            // t^3
            int64_t t  = (int64_t)t_q16;
            int64_t t2 = (t * t) >> 16;
            return (int32_t)((t2 * t) >> 16);
        }

        case EASE_OUT_BACK: {
            // c1 = 1.70158 (111515 in Q16), c3 = 2.70158 (177051 in Q16)
            // 1 + c3 * (t - 1)^3 + c1 * (t - 1)^2
            int64_t u  = (int64_t)t_q16 - (int64_t)ANIM_Q16_ONE;
            int64_t u2 = (u * u) >> 16;
            int64_t u3 = (u2 * u) >> 16;
            int64_t res = (int64_t)ANIM_Q16_ONE + ((177051LL * u3) >> 16) + ((111515LL * u2) >> 16);
            return (int32_t)res;
        }

        case EASE_OUT_BOUNCE: {
            // Standard 4-segment quadratic bounce in Q16 (n1 = 7.5625, d1 = 2.75)
            uint32_t t = t_q16;
            if (t < 23831u) { // Segment 1: t < 1/2.75
                int64_t x = (int64_t)t;
                return (int32_t)((495616LL * ((x * x) >> 16)) >> 16);
            } else if (t < 47662u) { // Segment 2: t < 2/2.75
                int64_t x = (int64_t)t - 35747LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 49152LL);
            } else if (t < 59578u) { // Segment 3: t < 2.5/2.75
                int64_t x = (int64_t)t - 53620LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 61440LL);
            } else { // Segment 4: final settle
                int64_t x = (int64_t)t - 62557LL;
                return (int32_t)(((495616LL * ((x * x) >> 16)) >> 16) + 64512LL);
            }
        }

        default:
            return (int32_t)t_q16;
    }
}

// Start a new pixel-space tween from from_px to to_px with optional start delay.
void anim_tween_start(anim_tween_t *tw, int32_t from_px, int32_t to_px,
                      uint16_t base_dur_ms, uint16_t delay_ms,
                      anim_ease_t ease, uint32_t now_ms) {
    tw->from_q16 = from_px * ANIM_Q16_ONE;   // Convert start to Q16
    tw->to_q16   = to_px * ANIM_Q16_ONE;     // Convert target to Q16
    tw->start_ms = now_ms;                   // Record launch timestamp
    tw->dur_ms   = anim_scale_dur(base_dur_ms); // Apply global speed preset
    tw->delay_ms = delay_ms;                 // Stagger delay before motion begins
    tw->ease     = ease;                     // Selected easing curve
    tw->active   = true;                     // Mark tween as running
}

// Evaluate a tween at now_ms and return its interpolated Q16 position.
// Automatically marks tw->active = false once duration completes.
int32_t anim_tween_eval_q16(anim_tween_t *tw, uint32_t now_ms) {
    if (!tw->active) return tw->to_q16;      // Already settled at target
    uint32_t el = now_ms - tw->start_ms;     // Elapsed ms since start
    if (el < tw->delay_ms) return tw->from_q16; // Hold start value during delay
    uint32_t run = el - tw->delay_ms;        // Active elapsed ms
    if (run >= tw->dur_ms || tw->dur_ms == 0) {
        tw->active = false;                  // Mark complete
        return tw->to_q16;                   // Snap cleanly to final target
    }
    uint32_t t_q16 = (uint32_t)(((uint64_t)run * (uint64_t)ANIM_Q16_ONE) / (uint64_t)tw->dur_ms);
    int32_t e = anim_ease_eval(tw->ease, t_q16);
    int64_t span = (int64_t)tw->to_q16 - (int64_t)tw->from_q16;
    return tw->from_q16 + (int32_t)((span * (int64_t)e) >> 16);
}

// Evaluate a tween and round its Q16 result to the nearest integer pixel.
int32_t anim_tween_eval_px(anim_tween_t *tw, uint32_t now_ms) {
    int32_t q = anim_tween_eval_q16(tw, now_ms);
    return (q + 32768) >> 16; // Add 0.5 in Q16 before truncating
}

// Initialize a critically/under-damped spring at rest at pos_px.
void anim_spring_init(anim_spring_t *sp, int32_t pos_px, int32_t k, int32_t c) {
    sp->pos_q16    = pos_px * ANIM_Q16_ONE; // Initial position in Q16
    sp->vel_q16    = 0;                     // Zero initial velocity
    sp->target_q16 = sp->pos_q16;           // Start settled at target
    sp->stiffness  = k;                     // Spring constant k
    sp->damping    = c;                     // Viscous damping coefficient c
    sp->settled    = true;
}

// Assign a new target pixel position to the spring and wake it if changed.
void anim_spring_set_target(anim_spring_t *sp, int32_t target_px) {
    int32_t tgt = target_px * ANIM_Q16_ONE;
    if (tgt != sp->target_q16) {
        sp->target_q16 = tgt;
        sp->settled    = false; // Resume integration on next step
    }
}

// Advance the spring by one fixed 1/120 s step using semi-implicit Euler
// integration, returning the rounded pixel coordinate.
int32_t anim_spring_step_px(anim_spring_t *sp) {
    if (sp->settled) return (sp->pos_q16 + 32768) >> 16;
    // a = -k * (x - target) - c * v, integrated at dt = 1/120 s
    int64_t disp = (int64_t)sp->pos_q16 - (int64_t)sp->target_q16;
    int64_t accel = -((int64_t)sp->stiffness * disp) - ((int64_t)sp->damping * (int64_t)sp->vel_q16);
    sp->vel_q16 += (int32_t)(accel / 120); // Update velocity first (symplectic)
    sp->pos_q16 += sp->vel_q16 / 120;      // Then update position

    // Snap to rest when both position error and velocity are below deadband
    int32_t ad = (sp->pos_q16 >= sp->target_q16) ? (sp->pos_q16 - sp->target_q16) : (sp->target_q16 - sp->pos_q16);
    int32_t av = (sp->vel_q16 >= 0) ? sp->vel_q16 : -sp->vel_q16;
    if (ad < 3277 && av < 6554) { // < 0.05 px and < 0.1 px/s
        sp->pos_q16 = sp->target_q16;
        sp->vel_q16 = 0;
        sp->settled = true;
    }
    return (sp->pos_q16 + 32768) >> 16;
}
```

## `src/odo_engine.h`

```h
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define ODO_MAX_CELLS 12

typedef void (*odo_glyph_fn)(char ch, int x, int y, int clip_y0, int clip_y1, void *ctx);

typedef struct {
    char from, to;
    int8_t dir;
    uint8_t ovs;
    uint32_t t0;
    uint16_t dur;
} odo_cell_t;

typedef struct {
    odo_cell_t c[ODO_MAX_CELLS];
    uint8_t n;
} odo_row_t;

void odo_row_init(odo_row_t *r, const char *s);                 /* settled, no anim */
void odo_row_set(odo_row_t *r, const char *s, int8_t dir, uint32_t now,
                 uint16_t dur, uint16_t stagger, bool ovs);      /* dir +1 up, -1 down */
bool odo_row_busy(const odo_row_t *r, uint32_t now);
int  odo_cell_off(const odo_cell_t *c, int pitch, uint32_t now); /* px, 0..pitch(+1) */
void odo_cell_draw(const odo_cell_t *c, int x, int y, int h, int pitch,
                   uint32_t now, odo_glyph_fn g, void *ctx);
```

## `src/odo_engine.c`

```c
// ============================================================================
// odo_engine.c — Smooth mechanical odometer rolling-digit animation engine
// ============================================================================
// Integer-only cubic ease-out with optional 1-pixel overshoot settle and
// right-to-left carry stagger. Zero heap allocation.
// ============================================================================

#include "odo_engine.h"
#include <string.h>

// Initialize all cells of an odometer row directly to string s (no animation).
void odo_row_init(odo_row_t *r, const char *s) {
    memset(r, 0, sizeof(*r));               // Clear all cell state
    if (!s) return;                         // Guard against NULL pointer
    size_t len = strlen(s);                 // Measure source length
    if (len > ODO_MAX_CELLS) len = ODO_MAX_CELLS; // Clamp to fixed cell buffer
    r->n = (uint8_t)len;                    // Store active cell count
    for (uint8_t i = 0; i < r->n; i++) {
        r->c[i].from = s[i];                // Start == target (stationary)
        r->c[i].to = s[i];
        r->c[i].dir = 1;                    // Default upward roll direction
        r->c[i].ovs = 0;                    // No overshoot
        r->c[i].t0 = 0;
        r->c[i].dur = 0;
    }
}

// Transition an odometer row to string s, staggering changed cells right-to-left
// so carries ripple naturally from ones digit outward.
void odo_row_set(odo_row_t *r, const char *s, int8_t dir, uint32_t now,
                 uint16_t dur, uint16_t stagger, bool ovs) {
    if (!s) return;
    size_t len = strlen(s);
    if (len > ODO_MAX_CELLS) len = ODO_MAX_CELLS;
    if (len != r->n) {
        odo_row_init(r, s);                 // Length change -> snap cleanly
        return;
    }
    uint32_t k = 0;                         // Counter of changed cells for stagger
    for (int i = (int)r->n - 1; i >= 0; i--) {
        odo_cell_t *c = &r->c[i];
        if (c->from != c->to && (c->dur == 0 || (int32_t)(now - c->t0) >= (int32_t)c->dur)) {
            c->from = c->to;                // Finalize completed roll to prevent 24.85d wraparound
            c->dur = 0;
        }
        if (c->to != s[i]) {
            if (dur == 0) {
                c->from = s[i];             // Zero duration -> immediate snap
                c->to = s[i];
                c->dur = 0;
                c->t0 = now;
            } else {
                c->from = c->to;            // Roll from previous target
                c->to = s[i];
                c->dir = (dir >= 0) ? 1 : -1;
                c->ovs = ovs ? 1u : 0u;
                c->dur = dur;
                c->t0 = now + k * (uint32_t)stagger; // Delay by carry index
                k++;
            }
        }
    }
}

// Return true if any cell in the row is still mid-roll at timestamp now.
bool odo_row_busy(const odo_row_t *r, uint32_t now) {
    for (uint8_t i = 0; i < r->n; i++) {
        const odo_cell_t *c = &r->c[i];
        if (c->from != c->to && c->dur > 0 && (int32_t)(now - c->t0) < (int32_t)c->dur) {
            return true;                    // Active animation still running
        }
    }
    return false;
}

// Compute the vertical pixel offset (0..pitch, or pitch+1 with overshoot)
// for a single rolling cell using integer cubic ease-out: 1 - (1 - p)^3.
int odo_cell_off(const odo_cell_t *c, int pitch, uint32_t now) {
    if (c->from == c->to || c->dur == 0) return pitch; // Finished / static
    int32_t e = (int32_t)(now - c->t0);                // Elapsed ms (may be < 0)
    if (e <= 0) return 0;                              // Waiting for stagger delay
    if (e >= (int32_t)c->dur) return pitch;            // Animation complete

    if (!c->ovs) {
        uint32_t p = ((uint32_t)e * 256u) / c->dur;    // Q8 normalized progress 0..256
        uint32_t q = 256u - p;                         // Remaining fraction (1 - p)
        uint32_t eo = 256u - ((q * q * q) >> 16);      // Cubic ease-out in Q8
        return (int)((eo * (uint32_t)pitch + 128u) >> 8); // Rounded pixel offset
    }

    // Overshoot curve: first 70% eases to pitch + 1, final 30% settles back to pitch
    uint32_t split = ((uint32_t)c->dur * 7u) / 10u;
    if (split == 0) split = 1;                         // Guard against div-by-zero
    if ((uint32_t)e < split) {
        uint32_t p = ((uint32_t)e * 256u) / split;
        uint32_t q = 256u - p;
        uint32_t eo = 256u - ((q * q * q) >> 16);
        return (int)((eo * (uint32_t)(pitch + 1) + 128u) >> 8);
    } else {
        uint32_t rem = (uint32_t)c->dur - split;
        if (rem == 0) return pitch;
        uint32_t t = (uint32_t)e - split;
        int peak = pitch + 1;
        return peak - (int)((t * 1u + rem / 2u) / rem); // Linear settle back to pitch
    }
}

// Render one odometer cell clipped vertically to [y, y + h) using callback g.
void odo_cell_draw(const odo_cell_t *c, int x, int y, int h, int pitch,
                   uint32_t now, odo_glyph_fn g, void *ctx) {
    if (!g) return;
    int clip_y0 = y;                        // Top clip edge
    int clip_y1 = y + h;                    // Bottom clip edge (exclusive)
    if (c->from == c->to || c->dur == 0 || (int32_t)(now - c->t0) >= (int32_t)c->dur) {
        g(c->to, x, y, clip_y0, clip_y1, ctx); // Draw settled target glyph
        return;
    }
    int32_t e = (int32_t)(now - c->t0);
    if (e <= 0) {
        g(c->from, x, y, clip_y0, clip_y1, ctx); // Still waiting for stagger
        return;
    }
    int o = odo_cell_off(c, pitch, now);    // Current roll displacement in pixels
    if (c->dir > 0) {
        g(c->from, x, y - o, clip_y0, clip_y1, ctx);         // Outgoing scrolls up
        g(c->to,   x, y + pitch - o, clip_y0, clip_y1, ctx); // Incoming enters below
    } else {
        g(c->from, x, y + o, clip_y0, clip_y1, ctx);         // Outgoing scrolls down
        g(c->to,   x, y - pitch + o, clip_y0, clip_y1, ctx); // Incoming enters above
    }
}
```

## `src/fx_engine.h`

```h
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum {
    FXX_NONE = 0, FXX_DISSOLVE, FXX_SPARKLE, FXX_SPLIT, FXX_IRIS, FXX_BLINDS,
    FXX_CHECKER, FXX_FLIP, FXX_ZOOM, FXX_MORPH, FXX_GLITCH, FXX_TYPEWRITER,
    FXX_MATRIX, FXX_MELT, FXX_PACMAN, FXX_TANK,          /* 1..15 */
    FXX_SHUFFLE = 16, FXX_HOUR_SPECIAL = 17, FXX_COUNT_REAL = 16
};

/* Cell = 7 cols x 8 rows. Glyph columns: bit r of cols[c] = row r (row 0 top).
   old/new may be NULL (blank digit). p_q8 = progress 0..256. seed varies per transition.
   put(x,y,ctx) is called for every lit pixel; x 0..6, y 0..7 (the engine must clip). */
typedef void (*fx_put_fn)(int x, int y, void *ctx);

void     fx_render(uint8_t fx, const uint8_t *old_cols, const uint8_t *new_cols,
                   uint16_t p_q8, uint32_t seed, fx_put_fn put, void *ctx);
uint16_t fx_base_dur_ms(uint8_t fx);   /* nominal duration before anim_scale_dur */
const char *fx_name(uint8_t fx);       /* "DISSOLVE", ... */
```

## `src/fx_engine.c`

```c
// ============================================================================
// fx_engine.c — 15+ procedural 7x8 digit transition effects (integer-only)
// ============================================================================
// Renders each transition between old_cols and new_cols at progress p_q8
// (0 = fully old, 256 = fully new) via a caller-supplied pixel callback.
// Zero heap allocation; all randomness is deterministic from seed.
// ============================================================================

#include "fx_engine.h"

#define FX_W 7 // Glyph width in pixels
#define FX_H 8 // Glyph height in pixels

// Safely test whether pixel (c, r) is lit in a 7-column glyph buffer.
static inline bool px_lit(const uint8_t *cols, int c, int r) {
    if (!cols || c < 0 || c >= FX_W || r < 0 || r >= FX_H) return false;
    return (cols[c] & (1u << r)) != 0;
}

#define O(c, r) px_lit(old_cols, (c), (r))
#define N(c, r) px_lit(new_cols, (c), (r))
#define PUT(x, y) do { int _x = (x), _y = (y); if (_x >= 0 && _x < FX_W && _y >= 0 && _y < FX_H) put(_x, _y, ctx); } while (0)

// Fast 32-bit deterministic hash used for dissolve, sparkle, glitch, and melt.
static uint32_t hash32(uint32_t a, uint32_t b) {
    uint32_t h = a * 2654435761u ^ b * 2246822519u;
    h ^= h >> 15; h *= 2246822519u;
    h ^= h >> 13; h *= 3266489917u;
    h ^= h >> 16;
    return h;
}

// Q8 cubic ease-out: 1 - (1 - p)^3 for p in [0..256].
static uint32_t ease_q8(uint32_t p) {
    if (p >= 256u) return 256u;
    uint32_t q = 256u - p;
    return 256u - ((q * q * q) >> 16);
}

// Blit an entire 7x8 glyph via the caller's pixel callback.
static void draw_glyph(const uint8_t *cols, fx_put_fn put, void *ctx) {
    if (!cols) return;
    for (int c = 0; c < FX_W; c++) {
        for (int r = 0; r < FX_H; r++) {
            if (px_lit(cols, c, r)) put(c, r, ctx);
        }
    }
}

// Return the nominal base duration in ms for transition effect ID fx.
uint16_t fx_base_dur_ms(uint8_t fx) {
    static const uint16_t DUR[16] = {
        0, 420, 450, 380, 400, 360, 380, 460,
        420, 520, 300, 520, 560, 600, 600, 640
    };
    return (fx < 16u) ? DUR[fx] : 420u;
}

// Return the uppercase display name for transition effect ID fx (menu label).
const char *fx_name(uint8_t fx) {
    static const char *const NAMES[18] = {
        "NONE", "DISSOLVE", "SPARKLE", "SPLIT", "IRIS", "BLINDS",
        "CHECKER", "FLIP", "ZOOM", "MORPH", "GLITCH", "TYPEWRITER",
        "MATRIX", "MELT", "PACMAN", "TANK", "SHUFFLE", "HOUR SPECIAL"
    };
    return (fx < 18u) ? NAMES[fx] : "NONE";
}

// Render one frame of transition fx between old_cols and new_cols at p_q8.
void fx_render(uint8_t fx, const uint8_t *old_cols, const uint8_t *new_cols,
               uint16_t p_q8, uint32_t seed, fx_put_fn put, void *ctx) {
    if (!put) return;
    if (p_q8 == 0u) { draw_glyph(old_cols, put, ctx); return; }   // Start frame
    if (p_q8 >= 256u) { draw_glyph(new_cols, put, ctx); return; } // End frame
    uint32_t p = p_q8;

    switch (fx) {
        case FXX_DISSOLVE:
            // Deterministic per-pixel rank threshold cross-fade
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    uint32_t rank = hash32((uint32_t)(c * 8 + r), seed) % 56u;
                    bool lit = (rank * 256u < p * 56u) ? N(c, r) : O(c, r);
                    if (lit) PUT(c, r);
                }
            }
            break;

        case FXX_SPARKLE:
            // Random white noise flash peaking at midpoint p = 128
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    uint32_t i = (uint32_t)(c * 8 + r);
                    uint32_t h = hash32(i, seed + (p / 16u)) & 255u;
                    bool lit = (p < 128u) ? (O(c, r) || (h < p)) : (N(c, r) || (h < (256u - p)));
                    if (lit) PUT(c, r);
                }
            }
            break;

        case FXX_SPLIT: {
            // Left and right halves part outward, swap, and slide back together
            int k = (int)((ease_q8((p < 128u) ? p * 2u : (256u - p) * 2u) * 4u) / 256u);
            const uint8_t *src = (p < 128u) ? old_cols : new_cols;
            for (int c = 0; c < FX_W; c++) {
                int dx = (c <= 3) ? (c - k) : (c + k);
                for (int r = 0; r < FX_H; r++) {
                    if (px_lit(src, c, r)) PUT(dx, r);
                }
            }
            break;
        }

        case FXX_IRIS: {
            // Circular ring expands from center revealing the new glyph inside
            int R = (int)((ease_q8(p) * 10u) / 256u);
            int R2 = R * R;
            int Ro2 = (R + 2) * (R + 2);
            for (int c = 0; c < FX_W; c++) {
                int dx = 2 * c - 6;
                for (int r = 0; r < FX_H; r++) {
                    int dy = 2 * r - 7;
                    int d2 = dx * dx + dy * dy;
                    if (d2 >= R2 && d2 < Ro2) PUT(c, r);
                    else if (d2 < R2) { if (N(c, r)) PUT(c, r); }
                    else { if (O(c, r)) PUT(c, r); }
                }
            }
            break;
        }

        case FXX_BLINDS:
            // Alternating 4-row Venetian blinds flip progressively
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    uint32_t th = (uint32_t)((r & 3) * 56 + 16);
                    if ((p >= th) ? N(c, r) : O(c, r)) PUT(c, r);
                }
            }
            break;

        case FXX_CHECKER:
            // 2x2 checkerboard blocks swap in two staggered waves
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    int t = ((c >> 1) + (r >> 1)) & 1;
                    int th = t ? 180 : 90;
                    if ((int)p >= th - 12 && (int)p <= th + 12) continue;
                    if (((int)p >= th) ? N(c, r) : O(c, r)) PUT(c, r);
                }
            }
            break;

        case FXX_FLIP:
            // Mechanical split-flap card flip across the horizontal midline (row 4)
            if (p < 128u) {
                int h = 4 - (int)((ease_q8(p * 2u) * 4u) / 256u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < 4 - h; r++) { if (N(c, r)) PUT(c, r); }
                    if (h > 0) {
                        for (int d = 4 - h; d < 4; d++) {
                            int sr = ((d - (4 - h)) * 4) / h;
                            if (O(c, sr)) PUT(c, d);
                        }
                    }
                    for (int r = 4; r < 8; r++) { if (O(c, r)) PUT(c, r); }
                }
            } else {
                int h = (int)((ease_q8((p - 128u) * 2u) * 4u) / 256u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < 4; r++) { if (N(c, r)) PUT(c, r); }
                    for (int r = 4 + h; r < 8; r++) { if (O(c, r)) PUT(c, r); }
                    if (h > 0) {
                        for (int d = 4; d < 4 + h; d++) {
                            int sr = 4 + ((d - 4) * 4) / h;
                            if (N(c, sr)) PUT(c, d);
                        }
                    }
                }
            }
            break;

        case FXX_ZOOM: {
            // Shrink old glyph into center dot, then zoom new glyph out
            int s = (p < 128u) ? (256 - (int)ease_q8(p * 2u)) : (int)ease_q8((p - 128u) * 2u);
            if (s < 16) s = 16;
            if (s < 40) { PUT(3, 4); break; }
            const uint8_t *src = (p < 128u) ? old_cols : new_cols;
            for (int c = 0; c < FX_W; c++) {
                int sc = 3 + ((c - 3) * 256) / s;
                for (int r = 0; r < FX_H; r++) {
                    int sr = 4 + ((r - 4) * 256) / s;
                    if (px_lit(src, sc, sr)) PUT(c, r);
                }
            }
            break;
        }

        case FXX_MORPH: {
            // Pair lit pixels of old and new glyphs and linearly interpolate paths
            int8_t ax[56], ay[56], bx[56], by[56];
            int na = 0, nb = 0;
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    if (O(c, r)) { ax[na] = (int8_t)c; ay[na] = (int8_t)r; na++; }
                    if (N(c, r)) { bx[nb] = (int8_t)c; by[nb] = (int8_t)r; nb++; }
                }
            }
            int n = (na > nb) ? na : nb;
            int ep = (int)ease_q8(p);
            for (int i = 0; i < n; i++) {
                int x0 = (na > 0) ? ax[(i * na) / n] : 3;
                int y0 = (na > 0) ? ay[(i * na) / n] : 4;
                int x1 = (nb > 0) ? bx[(i * nb) / n] : 3;
                int y1 = (nb > 0) ? by[(i * nb) / n] : 4;
                int x = x0 + ((x1 - x0) * ep + ((x1 >= x0) ? 128 : -128)) / 256;
                int y = y0 + ((y1 - y0) * ep + ((y1 >= y0) ? 128 : -128)) / 256;
                PUT(x, y);
            }
            break;
        }

        case FXX_GLITCH: {
            // Horizontal row jitter and random dropped column before snapping clean
            uint32_t frame = p / 24u;
            bool blank_col = (hash32(99u, seed + frame) & 1u) != 0;
            int bcol = (int)(hash32(77u, seed + frame) % FX_W);
            const uint8_t *src = (p < 150u) ? old_cols : new_cols;
            bool do_shift = (p < 190u);
            for (int r = 0; r < FX_H; r++) {
                uint32_t h = hash32((uint32_t)r, seed + frame);
                int sh = (do_shift && (h & 4u)) ? ((int)(h % 3u) - 1) : 0;
                for (int c = 0; c < FX_W; c++) {
                    if (do_shift && blank_col && c == bcol) continue;
                    if (px_lit(src, c, r)) PUT(c + sh, r);
                }
            }
            break;
        }

        case FXX_TYPEWRITER:
            // Cursor sweeps left erasing old glyph, then sweeps right typing new
            if (p < 128u) {
                int k = 6 - (int)((p * 8u) / 128u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (c == k) PUT(c, r);
                        else if (c < k && O(c, r)) PUT(c, r);
                    }
                }
            } else {
                int k = (int)(((p - 128u) * 8u) / 128u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (c == k) PUT(c, r);
                        else if (c < k && N(c, r)) PUT(c, r);
                    }
                }
            }
            break;

        case FXX_MATRIX:
            // Old glyph drops off the bottom; new glyph rains down column-by-column
            if (p < 96u) {
                int drop = (int)((p * 8u) / 96u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (O(c, r)) PUT(c, r + drop);
                    }
                }
            }
            for (int c = 0; c < FX_W; c++) {
                uint32_t pc = 96u + (uint32_t)c * 14u;
                if (p > pc) {
                    uint32_t d = ((p - pc) * 8u) / 48u;
                    if (d > 8u) d = 8u;
                    int off = 8 - (int)d;
                    for (int r = 0; r < FX_H; r++) {
                        if (N(c, r)) PUT(c, r - off);
                    }
                }
            }
            break;

        case FXX_MELT:
            // Columns melt downward at pseudo-random speeds while new dissolves in
            if (p < 160u) {
                for (int c = 0; c < FX_W; c++) {
                    uint32_t vc = 1u + (hash32((uint32_t)c, seed) % 3u);
                    int drop = (int)((p * vc * 8u) / (3u * 160u));
                    for (int r = 0; r < FX_H; r++) {
                        if (O(c, r)) PUT(c, r + drop);
                    }
                }
            }
            if (p >= 128u) {
                uint32_t p2 = (p - 128u) * 2u;
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        uint32_t rank = hash32((uint32_t)(c * 8 + r), seed) % 56u;
                        if (rank * 256u < p2 * 56u && N(c, r)) PUT(c, r);
                    }
                }
            }
            break;

        case FXX_PACMAN: {
            // Animated chomping Pac-Man sweeps left-to-right eating old, leaving new
            static const uint8_t PAC_OPEN[5]   = {0x0E, 0x1C, 0x18, 0x1C, 0x0E};
            static const uint8_t PAC_CLOSED[5] = {0x0E, 0x1F, 0x1F, 0x1F, 0x0E};
            int px = -4 + (int)((p * 12u) / 256u);
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    if (c < px + 2) { if (N(c, r)) PUT(c, r); }
                    else if (c > px + 4) { if (O(c, r)) PUT(c, r); }
                }
            }
            const uint8_t *spr = ((p / 32u) & 1u) ? PAC_OPEN : PAC_CLOSED;
            for (int sr = 0; sr < 5; sr++) {
                for (int sc = 0; sc < 5; sc++) {
                    if (spr[sr] & (1u << (4 - sc))) PUT(px + sc, 2 + sr);
                }
            }
            break;
        }

        case FXX_TANK:
            // Projectile hits old glyph, blasts pixels outward, reforms into new
            if (p < 70u) {
                draw_glyph(old_cols, put, ctx);
                int bx = -2 + (int)((p * 6u) / 70u);
                PUT(bx, 4);
                PUT(bx + 1, 4);
            } else if (p < 170u) {
                int e = (int)((p - 70u) * 2u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (O(c, r)) {
                            int nx = c + ((c - 3) * e) / 128;
                            int ny = r + ((r - 4) * e) / 128;
                            PUT(nx, ny);
                        }
                    }
                }
            } else {
                uint32_t p2 = (p - 170u) * 3u;
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        uint32_t rank = hash32((uint32_t)(c * 8 + r), seed) % 56u;
                        if (rank * 256u < p2 * 56u && N(c, r)) PUT(c, r);
                    }
                }
            }
            break;

        default:
            draw_glyph(new_cols, put, ctx);
            break;
    }
}
```

## `src/moon_phase.h`

```h
#pragma once
#include <stdint.h>

typedef void (*moon_put_fn)(int x, int y, void *ctx);

/* Returns lunar phase in Q8: 0 = New, 64 = First Quarter, 128 = Full, 192 = Last Quarter. */
uint8_t     moon_phase_q8(uint8_t year, uint8_t month, uint8_t date,
                          uint8_t hour, uint8_t min, uint8_t sec);

/* Returns illuminated fraction in percent (0..100). */
uint8_t     moon_illum_pct(uint8_t phase_q8);

/* Returns short phase label (e.g., "NEW MOON", "WAX CRES", "FULL MOON"). */
const char *moon_phase_name(uint8_t phase_q8);

/* Draws an 8x8 lunar disc at x0..x0+7, y=0..7 using integer elliptical terminator math. */
void        moon_draw_disc(uint8_t phase_q8, int x0, moon_put_fn put, void *ctx);
```

## `src/moon_phase.c`

```c
#include "moon_phase.h"
#include <stdbool.h>

/* Meeus-based integer lunar phase calculator (zero float/double, zero <math.h>).
   Mean elongation D, Sun mean anomaly M, Moon mean anomaly Mp are tracked in
   units of 1/256 turn (0..255 == 0..360 deg), scaled in Q16 to avoid drift. */
static const uint16_t C90[17] = {
    256, 255, 251, 245, 237, 226, 213, 198,
    181, 162, 142, 121,  98,  74,  50,  25, 0
};

static int16_t moon_cos_q8(uint8_t angle_q8) {
    uint8_t q = angle_q8 & 63u;
    uint8_t quad = (angle_q8 >> 6) & 3u;
    uint8_t idx = (quad == 0 || quad == 2) ? q : (uint8_t)(64u - q);
    uint8_t seg = idx >> 2;
    uint8_t frac = idx & 3u;
    int32_t v = (int32_t)C90[seg] + (((int32_t)C90[seg + 1] - (int32_t)C90[seg]) * (int32_t)frac) / 4;
    return (quad == 1 || quad == 2) ? (int16_t)(-v) : (int16_t)v;
}

static int16_t moon_sin_q8(uint8_t angle_q8) {
    return moon_cos_q8((uint8_t)(angle_q8 - 64u));
}

static bool is_leap_y(uint16_t y) {
    return (y % 4u == 0u) && ((y % 100u != 0u) || (y % 400u == 0u));
}

static uint32_t days_from_2000(uint8_t year, uint8_t month, uint8_t date) {
    static const uint8_t MD[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint16_t fy = (uint16_t)(2000u + year);
    uint32_t days = 0;
    for (uint16_t y = 2000u; y < fy; y++) days += is_leap_y(y) ? 366u : 365u;
    for (uint8_t m = 1; m < month && m <= 12; m++) {
        days += MD[m - 1];
        if (m == 2 && is_leap_y(fy)) days++;
    }
    if (date >= 1) days += (uint32_t)(date - 1u);
    return days;
}

/* Converts days since J2000.0 (2000-01-01 12:00 UTC) into Q8 angle (0..255). */
static uint8_t angle_q8(int64_t d_s, int64_t base_deg_x1000, int64_t rate_deg_per_day_x1e6) {
    /* total_deg_x1e6 = base*1000 + d_s * rate / 86400 */
    int64_t deg_x1e6 = base_deg_x1000 * 1000LL + (d_s * rate_deg_per_day_x1e6) / 86400LL;
    int64_t mod = deg_x1e6 % 360000000LL;
    if (mod < 0) mod += 360000000LL;
    return (uint8_t)((mod * 256LL) / 360000000LL);
}

uint8_t moon_phase_q8(uint8_t year, uint8_t month, uint8_t date,
                      uint8_t hour, uint8_t min, uint8_t sec) {
    /* Seconds since J2000.0 (2000-01-01 12:00:00 UTC) */
    int64_t d_s = (int64_t)days_from_2000(year, month, date) * 86400LL
                + (int64_t)hour * 3600LL
                + (int64_t)min * 60LL
                + (int64_t)sec
                - 43200LL;

    /* Mean angles (degrees x 1000) and rates (deg/day x 1e6) from Meeus:
       D  = 297.8501921 + 12.1907491144 * d
       M  = 357.5291092 +  0.9856002818 * d
       Mp = 134.9633964 + 13.0649929502 * d */
    uint8_t D  = angle_q8(d_s, 297850LL, 12190749LL);
    uint8_t M  = angle_q8(d_s, 357529LL,   985600LL);
    uint8_t Mp = angle_q8(d_s, 134963LL, 13064993LL);

    /* Primary equation-of-center, evection & variation terms in Q8 turn units.
       1 deg = 256/360 = 0.7111 Q8 units -> coeff_mdeg * 256 / 360000. */
    int32_t corr_mdeg =
          6289 * (int32_t)moon_sin_q8(Mp) / 256
        - 2100 * (int32_t)moon_sin_q8(M)  / 256
        - 1274 * (int32_t)moon_sin_q8((uint8_t)(2u * D - Mp)) / 256
        -  658 * (int32_t)moon_sin_q8((uint8_t)(2u * D)) / 256
        -  214 * (int32_t)moon_sin_q8((uint8_t)(2u * Mp)) / 256
        -  110 * (int32_t)moon_sin_q8(D) / 256;

    int32_t elong_q8 = (int32_t)D + (corr_mdeg * 256) / 360000;
    return (uint8_t)(elong_q8 & 0xFF);
}

uint8_t moon_illum_pct(uint8_t phase_q8) {
    /* illum = (1 - cos(phase)) / 2 */
    int32_t c = moon_cos_q8(phase_q8);
    int32_t pct = ((256 - c) * 100 + 256) / 512;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return (uint8_t)pct;
}

const char *moon_phase_name(uint8_t phase_q8) {
    static const char *const NAMES[8] = {
        "NEW MOON", "WAX CRES", "1ST QTR",  "WAX GIB",
        "FULL MOON", "WAN GIB", "LAST QTR", "WAN CRES"
    };
    return NAMES[((uint8_t)(phase_q8 + 16u) >> 5) & 7u];
}

void moon_draw_disc(uint8_t phase_q8, int x0, moon_put_fn put, void *ctx) {
    if (!put) return;
    /* Half-width of an 8x8 disc centered at (3.5, 3.5) in doubled units */
    static const int8_t HALF_DX[8] = {4, 6, 7, 7, 7, 7, 6, 4};
    int16_t c = moon_cos_q8(phase_q8); /* +256 new, 0 quarter, -256 full */
    bool waxing = (phase_q8 < 128u);

    for (int y = 0; y < 8; y++) {
        int dy = 2 * y - 7;
        int hw = HALF_DX[y];
        int x_term = (hw * (int)c) / 256;
        for (int x = 0; x < 8; x++) {
            int dx = 2 * x - 7;
            if (dx * dx + dy * dy > 56) continue;
            bool lit = waxing ? (dx >= x_term) : (dx <= -x_term);
            if (lit) put(x0 + x, y, ctx);
        }
    }
}
```

## `src/font_bold7x8.h`

```h
#ifndef FONT_BOLD7X8_H
#define FONT_BOLD7X8_H

#include <stdint.h>

// Select active 7x8 clock digit font style (0=CLASSIC, 1=IBM BIOS, 2=ARCADE, 3=SPECTRUM)
void font_bold7x8_set_style(uint8_t style_id);

// Full-height 7x8 clock digits (bit0=top .. bit7=bottom)
const uint8_t *font_bold7x8_digit(uint8_t digit);

// 4x5 'A' / 'P' glyph for Module [0] AM/PM indicator (bits 0..4)
const uint8_t *font_bold7x8_ampm(char ch);

#endif // FONT_BOLD7X8_H
```

## `src/font_bold7x8.c`

```c
// ============================================================================
// font_bold7x8.c — Selectable 7x8 bold clock-digit font sets + 4x5 AM/PM
// ============================================================================
// Each digit is stored as 7 column bytes (LSB = top row 0, bit 7 = bottom row 7).
// Four selectable styles match SETTINGS -> FONT:
//   0 = CLASSIC, 1 = IBM BIOS, 2 = ARCADE, 3 = SPECTRUM
// ============================================================================

#include "font_bold7x8.h"
#include <stddef.h>

// Currently active clock-digit style (0..3)
static uint8_t s_font_style = 0;

// 0: CLASSIC (bold 2-px rounded, senior-citizen friendly default)
static const uint8_t DIGITS_CLASSIC[10][7] = {
    {0x7E, 0xFF, 0xC3, 0xC3, 0xC3, 0xFF, 0x7E}, // 0
    {0xC0, 0xC4, 0xC6, 0xFF, 0xFF, 0xC0, 0xC0}, // 1
    {0xE6, 0xF3, 0xDB, 0xDB, 0xDB, 0xCF, 0xC6}, // 2
    {0x66, 0xC3, 0xC3, 0xDB, 0xDB, 0xFF, 0x66}, // 3
    {0x3E, 0x3F, 0x30, 0x30, 0xFF, 0xFF, 0x30}, // 4
    {0xCF, 0xCF, 0xDB, 0xDB, 0xDB, 0xFB, 0x73}, // 5
    {0x7E, 0xFF, 0xDB, 0xDB, 0xDB, 0xF3, 0x62}, // 6
    {0x03, 0x03, 0x03, 0xE3, 0xFB, 0x1F, 0x0F}, // 7
    {0x66, 0xFF, 0xDB, 0xDB, 0xDB, 0xFF, 0x66}, // 8
    {0x46, 0xCF, 0xDB, 0xDB, 0xDB, 0xFF, 0x7E}, // 9
};

// 1: IBM BIOS (DOS/PC CP437 style: slashed 0, serifed 1, crisp 2-px vertical stems)
static const uint8_t DIGITS_IBM[10][7] = {
    {0x7C, 0xFE, 0x92, 0xA2, 0xC2, 0xFE, 0x7C}, // 0 (slashed)
    {0x00, 0x84, 0x82, 0xFF, 0xFF, 0x80, 0x80}, // 1 (serifed)
    {0xC2, 0xE3, 0xB1, 0x99, 0x8F, 0xC6, 0xC0}, // 2
    {0x42, 0xC3, 0x91, 0x91, 0x9B, 0xFE, 0x6C}, // 3
    {0x30, 0x38, 0x2C, 0x26, 0xFF, 0xFF, 0x20}, // 4
    {0x4F, 0xCF, 0x89, 0x89, 0x89, 0xF9, 0x71}, // 5
    {0x7C, 0xFE, 0x91, 0x89, 0x89, 0xF3, 0x62}, // 6
    {0x03, 0x03, 0xE1, 0xF1, 0x19, 0x0F, 0x07}, // 7
    {0x6C, 0xFE, 0x91, 0x91, 0x91, 0xFE, 0x6C}, // 8
    {0x46, 0xCF, 0x91, 0x91, 0x91, 0xFE, 0x7C}, // 9
};

// 2: ARCADE (chunky squared Namco/Atari cabinet style)
static const uint8_t DIGITS_ARCADE[10][7] = {
    {0xFF, 0xFF, 0xC3, 0xC3, 0xC3, 0xFF, 0xFF}, // 0
    {0x00, 0x06, 0x06, 0xFF, 0xFF, 0x00, 0x00}, // 1
    {0xF3, 0xF3, 0xDB, 0xDB, 0xDB, 0xDF, 0xDF}, // 2
    {0xC3, 0xC3, 0xDB, 0xDB, 0xDB, 0xFF, 0xFF}, // 3
    {0x1F, 0x1F, 0x18, 0x18, 0xFF, 0xFF, 0x18}, // 4
    {0xDF, 0xDF, 0xDB, 0xDB, 0xDB, 0xFB, 0xFB}, // 5
    {0xFF, 0xFF, 0xDB, 0xDB, 0xDB, 0xFB, 0xFB}, // 6
    {0x03, 0x03, 0x03, 0x03, 0xFF, 0xFF, 0x03}, // 7
    {0xFF, 0xFF, 0xDB, 0xDB, 0xDB, 0xFF, 0xFF}, // 8
    {0xDF, 0xDF, 0xDB, 0xDB, 0xDB, 0xFF, 0xFF}, // 9
};

// 3: SPECTRUM (crisp thin 1-px ZX Spectrum / CGA-thin style, full 8-row)
static const uint8_t DIGITS_SPECTRUM[10][7] = {
    {0x00, 0x7E, 0x81, 0x81, 0x81, 0x7E, 0x00}, // 0
    {0x00, 0x00, 0x82, 0xFF, 0x80, 0x00, 0x00}, // 1
    {0x00, 0xC2, 0xA1, 0x91, 0x89, 0x86, 0x00}, // 2
    {0x00, 0x42, 0x81, 0x89, 0x89, 0x76, 0x00}, // 3
    {0x00, 0x18, 0x14, 0x12, 0xFF, 0x10, 0x00}, // 4
    {0x00, 0x4F, 0x89, 0x89, 0x89, 0x71, 0x00}, // 5
    {0x00, 0x7E, 0x89, 0x89, 0x89, 0x72, 0x00}, // 6
    {0x00, 0x01, 0xE1, 0x19, 0x05, 0x03, 0x00}, // 7
    {0x00, 0x76, 0x89, 0x89, 0x89, 0x76, 0x00}, // 8
    {0x00, 0x46, 0x89, 0x89, 0x89, 0x7E, 0x00}, // 9
};

// 4: MatrixChunky8x6 (full 8-row adaptation from trip5/Matrix-Fonts)
static const uint8_t DIGITS_CHUNKY_8X6[10][7] = {
    {0x00, 0xFF, 0x81, 0x81, 0x81, 0xFF, 0x00}, // 0
    {0x00, 0x80, 0x82, 0xFF, 0x80, 0x80, 0x00}, // 1
    {0x00, 0xF9, 0x89, 0x89, 0x89, 0x8F, 0x00}, // 2
    {0x00, 0x89, 0x89, 0x89, 0x89, 0xFF, 0x00}, // 3
    {0x00, 0x0F, 0x08, 0x08, 0x08, 0xFF, 0x00}, // 4
    {0x00, 0x8F, 0x89, 0x89, 0x89, 0xF9, 0x00}, // 5
    {0x00, 0xFF, 0x89, 0x89, 0x89, 0xF9, 0x00}, // 6
    {0x00, 0x01, 0x01, 0x01, 0x01, 0xFF, 0x00}, // 7
    {0x00, 0xFF, 0x89, 0x89, 0x89, 0xFF, 0x00}, // 8
    {0x00, 0x8F, 0x89, 0x89, 0x89, 0xFF, 0x00}, // 9
};

// 5: MatrixLight8x6 (full 8-row adaptation from trip5/Matrix-Fonts)
static const uint8_t DIGITS_LIGHT_8X6[10][7] = {
    {0x00, 0x7E, 0x81, 0x81, 0x81, 0x7E, 0x00}, // 0
    {0x00, 0x00, 0x02, 0xFF, 0x00, 0x00, 0x00}, // 1
    {0x00, 0xF2, 0x89, 0x89, 0x89, 0x86, 0x00}, // 2
    {0x00, 0x42, 0x81, 0x89, 0x89, 0x76, 0x00}, // 3
    {0x00, 0x0C, 0x0A, 0x09, 0xFF, 0x08, 0x00}, // 4
    {0x00, 0x8F, 0x89, 0x89, 0x89, 0x71, 0x00}, // 5
    {0x00, 0x7E, 0x89, 0x89, 0x89, 0x72, 0x00}, // 6
    {0x00, 0x01, 0x01, 0xF1, 0x09, 0x07, 0x00}, // 7
    {0x00, 0x76, 0x89, 0x89, 0x89, 0x76, 0x00}, // 8
    {0x00, 0x46, 0x89, 0x89, 0x89, 0x7E, 0x00}, // 9
};

// 6: MatrixChunky8X (tall 8-row compact, from trip5/Matrix-Fonts)
static const uint8_t DIGITS_CHUNKY_8X[10][7] = {
    {0x00, 0x00, 0xFF, 0x81, 0xFF, 0x00, 0x00}, // 0
    {0x00, 0x00, 0x82, 0xFF, 0x80, 0x00, 0x00}, // 1
    {0x00, 0x00, 0xF9, 0x89, 0x8F, 0x00, 0x00}, // 2
    {0x00, 0x00, 0x89, 0x89, 0xFF, 0x00, 0x00}, // 3
    {0x00, 0x00, 0x0F, 0x08, 0xFF, 0x00, 0x00}, // 4
    {0x00, 0x00, 0x8F, 0x89, 0xF9, 0x00, 0x00}, // 5
    {0x00, 0x00, 0xFF, 0x89, 0xF9, 0x00, 0x00}, // 6
    {0x00, 0x00, 0x01, 0x01, 0xFF, 0x00, 0x00}, // 7
    {0x00, 0x00, 0xFF, 0x89, 0xFF, 0x00, 0x00}, // 8
    {0x00, 0x00, 0x8F, 0x89, 0xFF, 0x00, 0x00}, // 9
};

// 7: MatrixLight8X (tall 8-row rounded compact, from trip5/Matrix-Fonts)
static const uint8_t DIGITS_LIGHT_8X[10][7] = {
    {0x00, 0x00, 0x7E, 0x81, 0x7E, 0x00, 0x00}, // 0
    {0x00, 0x00, 0x02, 0xFF, 0x00, 0x00, 0x00}, // 1
    {0x00, 0x00, 0xF2, 0x89, 0x86, 0x00, 0x00}, // 2
    {0x00, 0x00, 0x42, 0x89, 0x76, 0x00, 0x00}, // 3
    {0x00, 0x00, 0x0C, 0x0A, 0xFF, 0x00, 0x00}, // 4
    {0x00, 0x00, 0x8F, 0x89, 0x71, 0x00, 0x00}, // 5
    {0x00, 0x00, 0x7E, 0x89, 0x72, 0x00, 0x00}, // 6
    {0x00, 0x00, 0x01, 0xF1, 0x0F, 0x00, 0x00}, // 7
    {0x00, 0x00, 0x76, 0x89, 0x76, 0x00, 0x00}, // 8
    {0x00, 0x00, 0x46, 0x89, 0x7E, 0x00, 0x00}, // 9
};

// Compact 4x5 AM/PM glyphs (used when Module [0] has room for the larger badge)
static const uint8_t GLYPH_A[4]  = {0x1E, 0x05, 0x05, 0x1E}; // 4x5 'A'
static const uint8_t GLYPH_P[4]  = {0x1F, 0x05, 0x05, 0x02}; // 4x5 'P'
static const uint8_t GLYPH_SP[4] = {0x00, 0x00, 0x00, 0x00}; // Blank fallback

// Select the active clock-digit font style (masked to 0..7).
void font_bold7x8_set_style(uint8_t style_id) {
    s_font_style = style_id & 0x07u;
}

// Return pointer to 7 column bytes for digit 0..9 in the active font style,
// or NULL if digit is out of range.
const uint8_t *font_bold7x8_digit(uint8_t digit) {
    if (digit > 9) return NULL;
    switch (s_font_style) {
        case 1:  return DIGITS_IBM[digit];
        case 2:  return DIGITS_ARCADE[digit];
        case 3:  return DIGITS_SPECTRUM[digit];
        case 4:  return DIGITS_CHUNKY_8X6[digit];
        case 5:  return DIGITS_LIGHT_8X6[digit];
        case 6:  return DIGITS_CHUNKY_8X[digit];
        case 7:  return DIGITS_LIGHT_8X[digit];
        default: return DIGITS_CLASSIC[digit];
    }
}

// Return pointer to 4 column bytes for 'A', 'P', or blank space.
const uint8_t *font_bold7x8_ampm(char ch) {
    if (ch == 'A') return GLYPH_A;
    if (ch == 'P') return GLYPH_P;
    return GLYPH_SP;
}
```

## `src/font_5x7.h`

```h
#ifndef FONT_5X7_H
#define FONT_5X7_H

#include <stdint.h>

// Select active UI/alphabet font style (0=CLASSIC, 1=IBM BIOS, 2=ARCADE, 3=SPECTRUM)
void font5x7_set_style(uint8_t style_id);

// Returns 5 column bytes (bit0 = top row, bit6 = bottom row) for ASCII 0x20..0x7A
const uint8_t *font5x7_get_cols(char ch);

// Returns trimmed proportional width (3 for space, 1..5 otherwise) and pointer to first non-empty col
uint8_t font5x7_get_glyph(char ch, const uint8_t **out_cols);

// Measures total pixel width of text using proportional widths + 1 px inter-glyph gap
int font5x7_measure_text(const char *text);

#endif // FONT_5X7_H
```

## `src/font_5x7.c`

```c
// ============================================================================
// font_5x7.c — Variable-width 5x7 ASCII font with 4 selectable styles
// ============================================================================
// Each glyph stores 5 column bytes (bit0 = top row 0 .. bit6 = bottom row 6).
// Styles match SETTINGS -> FONT: 0=CLASSIC, 1=IBM BIOS, 2=ARCADE, 3=SPECTRUM.
// ============================================================================

#include "font_5x7.h"
#include <stddef.h>

// Single ASCII glyph table entry
typedef struct {
    char ch;         // ASCII character code
    uint8_t cols[5]; // 5 vertical column bitmaps
} font_entry_t;

// 5x7 ASCII font (bit0 = top row .. bit6 = bottom row) with bold digits
static const font_entry_t FONT_TABLE[] = {
    {' ',  {0x00, 0x00, 0x00, 0x00, 0x00}},
    {'!',  {0x00, 0x00, 0x5F, 0x00, 0x00}},
    {'"',  {0x00, 0x07, 0x00, 0x07, 0x00}},
    {'#',  {0x14, 0x7F, 0x14, 0x7F, 0x14}},
    {'$',  {0x24, 0x2A, 0x7F, 0x2A, 0x12}},
    {'%',  {0x23, 0x13, 0x08, 0x64, 0x62}},
    {'&',  {0x36, 0x49, 0x55, 0x22, 0x50}},
    {'\'', {0x00, 0x05, 0x03, 0x00, 0x00}},
    {'(',  {0x00, 0x1C, 0x22, 0x41, 0x00}},
    {')',  {0x00, 0x41, 0x22, 0x1C, 0x00}},
    {'*',  {0x14, 0x08, 0x3E, 0x08, 0x14}},
    {'+',  {0x08, 0x08, 0x3E, 0x08, 0x08}},
    {',',  {0x00, 0x50, 0x30, 0x00, 0x00}},
    {'-',  {0x08, 0x08, 0x08, 0x08, 0x08}},
    {'.',  {0x00, 0x60, 0x60, 0x00, 0x00}},
    {'/',  {0x20, 0x10, 0x08, 0x04, 0x02}},
    {'0',  {0x3E, 0x7F, 0x41, 0x7F, 0x3E}},
    {'1',  {0x44, 0x42, 0x7F, 0x7F, 0x40}},
    {'2',  {0x62, 0x71, 0x59, 0x4F, 0x46}},
    {'3',  {0x22, 0x49, 0x49, 0x7F, 0x36}},
    {'4',  {0x18, 0x1C, 0x16, 0x7F, 0x7F}},
    {'5',  {0x4F, 0x4F, 0x49, 0x79, 0x31}},
    {'6',  {0x3E, 0x7F, 0x49, 0x7B, 0x32}},
    {'7',  {0x03, 0x03, 0x71, 0x7F, 0x0F}},
    {'8',  {0x36, 0x7F, 0x49, 0x7F, 0x36}},
    {'9',  {0x26, 0x6F, 0x49, 0x7F, 0x3E}},
    {':',  {0x00, 0x00, 0x36, 0x00, 0x00}},
    {';',  {0x00, 0x56, 0x36, 0x00, 0x00}},
    {'<',  {0x08, 0x14, 0x22, 0x41, 0x00}},
    {'=',  {0x14, 0x14, 0x14, 0x14, 0x14}},
    {'>',  {0x00, 0x41, 0x22, 0x14, 0x08}},
    {'?',  {0x02, 0x01, 0x51, 0x09, 0x06}},
    {'@',  {0x32, 0x49, 0x79, 0x41, 0x3E}},
    {'A',  {0x7E, 0x11, 0x11, 0x11, 0x7E}},
    {'B',  {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C',  {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'D',  {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E',  {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'F',  {0x7F, 0x09, 0x09, 0x09, 0x01}},
    {'G',  {0x3E, 0x41, 0x49, 0x49, 0x7A}},
    {'H',  {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I',  {0x00, 0x41, 0x7F, 0x41, 0x00}},
    {'J',  {0x20, 0x40, 0x41, 0x3F, 0x01}},
    {'K',  {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L',  {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'M',  {0x7F, 0x02, 0x0C, 0x02, 0x7F}},
    {'N',  {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O',  {0x3E, 0x41, 0x41, 0x41, 0x3E}},
    {'P',  {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'Q',  {0x3E, 0x41, 0x51, 0x21, 0x5E}},
    {'R',  {0x7F, 0x09, 0x19, 0x29, 0x46}},
    {'S',  {0x46, 0x49, 0x49, 0x49, 0x31}},
    {'T',  {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U',  {0x3F, 0x40, 0x40, 0x40, 0x3F}},
    {'V',  {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {'W',  {0x3F, 0x40, 0x38, 0x40, 0x3F}},
    {'X',  {0x63, 0x14, 0x08, 0x14, 0x63}},
    {'Y',  {0x07, 0x08, 0x70, 0x08, 0x07}},
    {'Z',  {0x61, 0x51, 0x49, 0x45, 0x43}},
    {'[',  {0x00, 0x7F, 0x41, 0x41, 0x00}},
    {'\\', {0x02, 0x04, 0x08, 0x10, 0x20}},
    {']',  {0x00, 0x41, 0x41, 0x7F, 0x00}},
    {'^',  {0x04, 0x02, 0x01, 0x02, 0x04}},
    {'_',  {0x40, 0x40, 0x40, 0x40, 0x40}},
    {'a',  {0x20, 0x54, 0x54, 0x54, 0x78}},
    {'b',  {0x7F, 0x48, 0x44, 0x44, 0x38}},
    {'c',  {0x38, 0x44, 0x44, 0x44, 0x20}},
    {'d',  {0x38, 0x44, 0x44, 0x48, 0x7F}},
    {'e',  {0x38, 0x54, 0x54, 0x54, 0x18}},
    {'f',  {0x08, 0x7E, 0x09, 0x01, 0x02}},
    {'g',  {0x0C, 0x52, 0x52, 0x52, 0x3E}},
    {'h',  {0x7F, 0x08, 0x04, 0x04, 0x78}},
    {'i',  {0x00, 0x44, 0x7D, 0x40, 0x00}},
    {'j',  {0x20, 0x40, 0x44, 0x3D, 0x00}},
    {'k',  {0x7F, 0x10, 0x28, 0x44, 0x00}},
    {'l',  {0x00, 0x41, 0x7F, 0x40, 0x00}},
    {'m',  {0x7C, 0x04, 0x18, 0x04, 0x78}},
    {'n',  {0x7C, 0x08, 0x04, 0x04, 0x78}},
    {'o',  {0x38, 0x44, 0x44, 0x44, 0x38}},
    {'p',  {0x7C, 0x14, 0x14, 0x14, 0x08}},
    {'q',  {0x08, 0x14, 0x14, 0x18, 0x7C}},
    {'r',  {0x7C, 0x08, 0x04, 0x04, 0x08}},
    {'s',  {0x48, 0x54, 0x54, 0x54, 0x20}},
    {'t',  {0x04, 0x3F, 0x44, 0x40, 0x20}},
    {'u',  {0x3C, 0x40, 0x40, 0x20, 0x7C}},
    {'v',  {0x1C, 0x20, 0x40, 0x20, 0x1C}},
    {'w',  {0x3C, 0x40, 0x30, 0x40, 0x3C}},
    {'x',  {0x44, 0x28, 0x10, 0x28, 0x44}},
    {'y',  {0x0C, 0x50, 0x50, 0x50, 0x3C}},
    {'z',  {0x44, 0x64, 0x54, 0x4C, 0x44}},
};

// Currently active 5x7 UI/scrolling font style (0..3)
static uint8_t s_font5x7_style = 0;

// IBM BIOS alternate glyphs (0-9 slashed/serifed, classic DOS terminals)
static const font_entry_t FONT_IBM_OVR[] = {
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}},
    {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},
    {'A', {0x7C, 0x12, 0x11, 0x12, 0x7C}},
    {'E', {0x7F, 0x49, 0x49, 0x41, 0x41}},
    {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I', {0x41, 0x41, 0x7F, 0x41, 0x41}},
    {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}},
    {'S', {0x26, 0x49, 0x49, 0x49, 0x32}},
    {'T', {0x03, 0x01, 0x7F, 0x01, 0x03}},
    {'W', {0x3F, 0x40, 0x30, 0x40, 0x3F}},
};

// Scratch buffer for procedurally transformed styles (ARCADE / SPECTRUM)
static uint8_t s_synth_cols[5];

// Set the active 5x7 UI/scrolling font style (masked to 0..7).
void font5x7_set_style(uint8_t style_id) {
    s_font5x7_style = style_id & 0x07u;
}

// Return 5 column bytes for ASCII character ch in the active font style.
// Falls back to space (' ') for unmapped characters.
const uint8_t *font5x7_get_cols(char ch) {
    const uint8_t *base = FONT_TABLE[0].cols; // Default to space
    for (unsigned i = 0; i < sizeof(FONT_TABLE) / sizeof(FONT_TABLE[0]); i++) {
        if (FONT_TABLE[i].ch == ch) {
            base = FONT_TABLE[i].cols;
            break;
        }
    }

    if (s_font5x7_style == 0 || ch == ' ') {
        return base; // CLASSIC style or space needs no transform
    }

    if (s_font5x7_style == 1) { // IBM BIOS: DOS CP437 overrides
        for (unsigned i = 0; i < sizeof(FONT_IBM_OVR) / sizeof(FONT_IBM_OVR[0]); i++) {
            if (FONT_IBM_OVR[i].ch == ch) return FONT_IBM_OVR[i].cols;
        }
        return base;
    }

    if (s_font5x7_style == 2 || s_font5x7_style == 4 || s_font5x7_style == 6) { // ARCADE / CHUNKY: bold double-stroke transform
        for (int c = 0; c < 5; c++) {
            uint8_t v = base[c];
            if (c > 0 && ch != ':' && ch != '.' && ch != ',' && ch != ';') {
                v = (uint8_t)((v | base[c - 1]) & 0x7Fu); // OR with previous column
            }
            s_synth_cols[c] = v;
        }
        return s_synth_cols;
    }

    // 3: SPECTRUM: sleek thin style (drop redundant doubled stems on digits)
    for (int c = 0; c < 5; c++) {
        uint8_t v = base[c];
        if (ch >= '0' && ch <= '9' && c > 0 && (base[c] == 0x7F && base[c - 1] == 0x7F)) {
            v = 0x00; // Thin out double-thick vertical bars
        }
        s_synth_cols[c] = (uint8_t)(v & 0x7Fu);
    }
    return s_synth_cols;
}

// Return trimmed proportional glyph pointer and pixel width (1..5 px).
// Control char '\x01' reserves a fixed 5 px blank slot.
uint8_t font5x7_get_glyph(char ch, const uint8_t **out_cols) {
    if (ch == '\x01') {
        if (out_cols) *out_cols = FONT_TABLE[0].cols;
        return 5u;
    }
    const uint8_t *cols = font5x7_get_cols(ch);
    if (ch == ' ') {
        if (out_cols) *out_cols = cols;
        return 3u; // Fixed 3 px word space
    }
    int first = 0;
    while (first < 5 && cols[first] == 0x00) first++; // Trim leading blank cols
    int last = 4;
    while (last >= first && cols[last] == 0x00) last--; // Trim trailing blank cols
    if (first > last) {
        if (out_cols) *out_cols = cols;
        return 3u; // All-blank fallback width
    }
    if (out_cols) *out_cols = &cols[first];
    return (uint8_t)(last - first + 1);
}

// Measure total pixel width of a null-terminated string with 1 px kerning gaps.
int font5x7_measure_text(const char *text) {
    if (!text || text[0] == '\0') return 0;
    int width = 0;
    for (int i = 0; text[i] != '\0'; i++) {
        if (i > 0) width += 1;                        // 1 px inter-glyph gap
        width += (int)font5x7_get_glyph(text[i], NULL);
    }
    return width;
}
```

## `src/ambient_shows.h`

```h
#ifndef AMBIENT_SHOWS_H
#define AMBIENT_SHOWS_H

#include <stdint.h>

typedef enum {
    SHOW_RAIN = 0,
    SHOW_WAVE,
    SHOW_LIFE,
    SHOW_STARS,
    SHOW_SAKURA,
    SHOW_KAMEH,
    SHOW_NEKO,
    SHOW_SWASTK,
    SHOW_OM,
    SHOW_JAGNT,
    SHOW_TRISHL,
    SHOW_DIYA,
    SHOW_BREATHE,
    SHOW_BREAKOUT,
    SHOW_BOUNCE,
    SHOW_HORIZON,
    SHOW_SCANNER,
    SHOW_EQUALIZER,
    SHOW_FIREWORKS,
    SHOW_WARP,
    SHOW_PENDULUM,
    SHOW_HELIX,
    SHOW_RIPPLES,
    SHOW_FIREFLIES,
    SHOW_LAVA,
    SHOW_WATER,
    SHOW_SAND,
    SHOW_CRADLE,
    SHOW_ORBIT,
    SHOW_STRING,
    SHOW_FIRE,
    SHOW_MATRIX,
    SHOW_ANT,
    SHOW_MAZE,
    SHOW_SORT,
    SHOW_HEART,
    SHOW_ECG,
    SHOW_AI_SNAKE,
    SHOW_AI_JUMP,
    SHOW_AI_PONG,
    SHOW_AI_SPACE,
    SHOW_AI_DINO,
    SHOW_AQUARIUM,
    SHOW_MOON,
    SHOW_COUNT
} show_id_t;

void ambient_shows_start(show_id_t id, uint32_t seed);
void ambient_shows_step(show_id_t id, uint32_t now_ms);

#endif // AMBIENT_SHOWS_H
```

## `src/ambient_shows.c`

```c
// ============================================================================
// ambient_shows.c — 42 full-screen 120 Hz 5-zone ambient & AI demo shows
// ============================================================================
// Includes classic ambient effects, Hindu iconography, Q16 physics simulations
// (LAVA, WATER, SAND, CRADLE, ORBIT, STRING), HEART/ECG, and AI auto-play demos
// for all 6 arcade games. Uses switch(id) jump tables and zero heap allocation.
// ============================================================================

#include "ambient_shows.h"
#include "moon_phase.h"
#include "anim_engine.h"
#include "config.h"
#include "max7219.h"
#include "mini_games.h"
#include <string.h>

#define W 40
#define H 8

static uint32_t s_rng = 0xCAFEBABEu;
// Advance xorshift32 PRNG and return a pseudo-random 32-bit value.
static uint32_t next_rng(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

// Safely set pixel (x, y) inside the 40x8 ambient show framebuffer.
static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < W && y >= 0 && y < H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static uint32_t s_next_ms = 0;
static bool     s_started = false;
static uint16_t s_tick = 0;
#define STAR_N 18
static uint8_t star_x[STAR_N], star_y[STAR_N], star_ph[STAR_N];

// New shows state (P12)
static uint8_t fire_h[H + 1][W];
static int16_t mtx_y[W];
static uint8_t mtx_spd[W], mtx_len[W];
static uint8_t ant_g[H][W];
static uint8_t ant_x, ant_y, ant_dir, ant_stall;
static uint16_t ant_moves, ant_last_pop;
#define MZ_W 19
#define MZ_H 3
static uint8_t mz_walls[H][W];
static uint8_t mz_vis[MZ_W * MZ_H];
static uint8_t mz_stk[MZ_W * MZ_H];
static uint8_t mz_prev[MZ_W * MZ_H];
static uint8_t mz_path[MZ_W * MZ_H];
static int8_t  mz_sp, mz_plen, mz_pidx;
static uint8_t mz_phase;
static uint32_t mz_hold_ms;
static uint8_t srt_v[W];
static uint8_t srt_alg, srt_i, srt_j, srt_lo, srt_hi, srt_dir, srt_phase;
static uint32_t srt_hold_ms;

static void mz_reset(void) {
    memset(mz_walls, 1, sizeof(mz_walls));
    memset(mz_vis, 0, sizeof(mz_vis));
    mz_stk[0] = 0; mz_sp = 0; mz_vis[0] = 1;
    mz_walls[1][1] = 0;
    mz_phase = 0; mz_plen = 0; mz_pidx = 0;
}

static void srt_reset(void) {
    for (int i = 0; i < W; i++) srt_v[i] = (uint8_t)((i % H) + 1);
    for (int i = W - 1; i > 0; i--) {
        int j = (int)(next_rng() % (uint32_t)(i + 1));
        uint8_t t = srt_v[i]; srt_v[i] = srt_v[j]; srt_v[j] = t;
    }
    srt_i = 0; srt_j = 0; srt_lo = 0; srt_hi = W - 1; srt_dir = 1; srt_phase = 0;
}

// Rain (Q8 fixed point y for silky 60 FPS motion)
static int32_t rain_y_q8[W];
static uint8_t rain_spd_q8[W];

// Life
static uint8_t life_grid[H][W];
static uint16_t life_gen = 0;

// Sakura (Q8 sub-pixel positions)
#define SAKURA_PETALS 16
static int32_t sak_x_q8[SAKURA_PETALS], sak_y_q8[SAKURA_PETALS];

// Neko (Q8 x position)
static int32_t neko_x_q8 = 0;

// Bounce (Single-LED DVD corner-hit)
static int8_t  bnc_x = 0, bnc_y = 0, bnc_dx = 1, bnc_dy = 1;
static uint8_t bnc_shade_idx = 0;
static uint32_t bnc_corner_until_ms = 0;
static const uint8_t BNC_SHADES[6] = {0x01, 0x04, 0x08, 0x02, 0x06, 0x0C};

// Breakout demo state
static int32_t sb_bx_q8 = 8 * 256, sb_by_q8 = 4 * 256, sb_dx_q8 = 100, sb_dy_q8 = 65;
static int8_t  sb_py = 3;
static uint8_t sb_bricks[15];
static uint8_t sb_stage = 0;
static uint8_t sb_charge_cnt = 0;
static bool    sb_blaster = false;
static int8_t  sb_bolt_x = -1, sb_bolt_y = 0;
static uint8_t sb_flash[MAX7219_NUM_MODULES] = {3, 3, 3, 3, 3};
static uint32_t sb_flash_ms = 0;

static void sb_load_stage(uint8_t stg) {
    uint8_t s = stg & 3u;
    for (int i = 0; i < 15; i++) {
        if (s == 0)      sb_bricks[i] = (i & 1) ? 0xAAu : 0x55u;         // Checkerboard
        else if (s == 1) sb_bricks[i] = (i % 2 == 0) ? 0xFFu : 0x00u;    // Vertical walls
        else if (s == 2) sb_bricks[i] = (i < 8) ? (uint8_t)(0xFFu >> i) : 0x3Cu; // Chevron
        else             sb_bricks[i] = 0xFFu;                           // Full solid wall
    }
}

// Equalizer state
static uint8_t eq_peak[13];

// Fireworks state (2 rockets)
static int32_t fw_x[2], fw_y_q8[2], fw_vy_q8[2];
static uint8_t fw_state[2]; // 0=idle, 1=rise, 2=burst
static uint32_t fw_burst_ms[2];

// Warp state (18 stars)
static int32_t wrp_x_q8[18], wrp_y_q8[18];
static int16_t wrp_vx_q8[18], wrp_vy_q8[18];

// Ripples (3 rings)
static int8_t  rip_x[3], rip_y[3], rip_r[3];
static bool    rip_act[3];

// Fireflies (12 boids)
static int32_t ff_x_q8[12], ff_y_q8[12];
static int16_t ff_vx_q8[12], ff_vy_q8[12];

// Lava (4 metaballs)
static int32_t lv_x[4], lv_y[4];
static int16_t lv_vx[4], lv_vy[4];

// Water (40 coupled columns)
static int16_t wt_h[W], wt_v[W];

// Sand hourglass (40x8)
static uint8_t sand_grid[H][W];
static bool    sand_drain = false;

// Orbit (3 comets)
static int32_t ob_x[3], ob_y[3], ob_vx[3], ob_vy[3];

// Plucked string (40 nodes)
static int16_t st_y[W], st_v[W];

// Precomputed (v * 5) / 7 lookup for v in 0..7 (avoids Cortex-M0+ division)
static const uint8_t SCALE_7_TO_5[8] = {0, 0, 1, 2, 2, 3, 4, 5};

// Smooth 32-step sine wave (0..7)
static const uint8_t SINE_32[32] = {
    3, 4, 5, 5, 6, 6, 7, 7, 7, 7, 6, 6, 5, 5, 4, 3,
    3, 2, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3
};

// Smooth 32-step luxury breathing intensity curve (0x01..0x08..0x01)
static const uint8_t BREATH_32[32] = {
    1, 1, 1, 2, 2, 3, 4, 4, 5, 6, 6, 7, 7, 8, 8, 8,
    8, 8, 8, 7, 7, 6, 6, 5, 4, 4, 3, 2, 2, 1, 1, 1
};

static const uint8_t NEKO_SPRITE[2][7] = {
    {0x42, 0xE7, 0x99, 0xFF, 0x7E, 0x3C, 0x24},
    {0x42, 0xE7, 0xFF, 0xFF, 0x7E, 0x3C, 0x18},
};

// 8x8 Swastik (2-px bold arms, 4-way symmetric across all 8x8 LEDs)
static const uint8_t SPRITE_SWASTIK[8] = {
    0xDF, 0xDF, 0xD8, 0xFF, 0xFF, 0x1B, 0xFB, 0xFB
};

// 8x8 Om symbol
static const uint8_t SPRITE_OM[8] = {
    0x0C, 0x1E, 0x60, 0x3C, 0x7F, 0xC3, 0x67, 0x3C
};

// 8x8 Trishul
static const uint8_t SPRITE_TRISHUL[8] = {
    0x99, 0x99, 0xFF, 0x18, 0x3C, 0x18, 0x18, 0x18
};

// 4-frame smooth dancing diya flame + full 8-row lamp base
static const uint8_t SPRITE_DIYA[4][8] = {
    {0x08, 0x1C, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
    {0x10, 0x18, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
    {0x08, 0x1C, 0x08, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
    {0x04, 0x0C, 0x1C, 0x08, 0x00, 0xFF, 0x7E, 0x3C},
};

// Aquarium state: 4 swimming fish + 4 rising air bubbles
typedef struct {
    int16_t x_q8;
    int16_t vx_q8;
    uint8_t base_y;
    uint8_t phase;
    uint8_t big;
} aq_fish_t;

typedef struct {
    uint8_t base_x;
    int16_t y_q8;
    uint8_t spd_q8;
    uint8_t phase;
} aq_bubble_t;

static aq_fish_t   aq_fish[4];
static aq_bubble_t aq_bub[4];

static void draw_8x8_at(uint8_t fb[MAX7219_NUM_MODULES][8], int x_off, const uint8_t rows[8]) {
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (rows[r] & (0x80u >> c)) fb_set(fb, x_off + c, r);
        }
    }
}

// Seed Conway's Game of Life grid with pseudo-random live cells.
static void seed_life(void) {
    life_gen = 0;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            life_grid[y][x] = (next_rng() & 3u) == 0 ? 1u : 0u;
        }
    }
}

// Initialize internal state for ambient show id with deterministic seed.
void ambient_shows_start(show_id_t id, uint32_t seed) {
    s_rng = seed ? seed : 0xCAFEBABEu;
    s_next_ms = 0;
    s_started = false;
    s_tick = 0;

    switch (id) {
    case SHOW_RAIN: {
        for (int x = 0; x < W; x++) {
            rain_y_q8[x]   = (int32_t)(-(int)(next_rng() % 12) * 256);
            rain_spd_q8[x] = (uint8_t)(11 + (next_rng() % 12));
        }
    } break;
    case SHOW_LIFE: {
        seed_life();
    } break;
    case SHOW_SAKURA: {
        for (int i = 0; i < SAKURA_PETALS; i++) {
            sak_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            sak_y_q8[i] = (int32_t)((next_rng() % H) * 256);
        }
    } break;
    case SHOW_NEKO: {
        neko_x_q8 = -8 * 256;
    } break;
    case SHOW_AI_SNAKE: {
        mini_games_start(GAME_SNAKE, seed);
    } break;
    case SHOW_AI_JUMP: {
        mini_games_start(GAME_JUMP, seed);
    } break;
    case SHOW_AI_PONG: {
        mini_games_start(GAME_PONG, seed);
    } break;
    case SHOW_AI_SPACE: {
        mini_games_start(GAME_SPACE, seed);
    } break;
    case SHOW_AI_DINO: {
        mini_games_start(GAME_DINO, seed);
    } break;
    case SHOW_BOUNCE: {
        bnc_x = 0; bnc_y = 0; bnc_dx = 1; bnc_dy = 1; bnc_shade_idx = 0; bnc_corner_until_ms = 0;
        max7219_set_intensity(BNC_SHADES[0]);
    } break;
    case SHOW_BREAKOUT: {
        sb_bx_q8 = 6 * 256; sb_by_q8 = 4 * 256;
        sb_dx_q8 = 54; sb_dy_q8 = 36;
        sb_py = 3; sb_stage = 0; sb_charge_cnt = 0;
        sb_blaster = false; sb_bolt_x = -1;
        sb_load_stage(0);
        memset(sb_flash, 3, sizeof(sb_flash));
        sb_flash_ms = 0;
    } break;
    case SHOW_EQUALIZER: {
        memset(eq_peak, 0, sizeof(eq_peak));
    } break;
    case SHOW_FIREWORKS: {
        fw_state[0] = 0; fw_state[1] = 0;
    } break;
    case SHOW_WARP: {
        for (int i = 0; i < 18; i++) {
            wrp_x_q8[i] = 20 * 256; wrp_y_q8[i] = 4 * 256;
            wrp_vx_q8[i] = (int16_t)((int)(next_rng() % 80) - 40);
            wrp_vy_q8[i] = (int16_t)((int)(next_rng() % 30) - 15);
            if (wrp_vx_q8[i] == 0 && wrp_vy_q8[i] == 0) wrp_vx_q8[i] = 20;
        }
    } break;
    case SHOW_RIPPLES: {
        memset(rip_act, 0, sizeof(rip_act));
    } break;
    case SHOW_FIREFLIES: {
        for (int i = 0; i < 12; i++) {
            ff_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            ff_y_q8[i] = (int32_t)((next_rng() % H) * 256);
            ff_vx_q8[i] = (int16_t)((int)(next_rng() % 30) - 15);
            ff_vy_q8[i] = (int16_t)((int)(next_rng() % 18) - 9);
        }
    } break;
    case SHOW_LAVA: {
        for (int i = 0; i < 4; i++) {
            lv_x[i] = (int32_t)((6 + i * 9) * 256);
            lv_y[i] = (int32_t)((2 + (i & 1) * 3) * 256);
            lv_vx[i] = (int16_t)((i & 1) ? 24 : -20);
            lv_vy[i] = (int16_t)((i & 1) ? -14 : 16);
        }
    } break;
    case SHOW_WATER: {
        memset(wt_h, 0, sizeof(wt_h));
        memset(wt_v, 0, sizeof(wt_v));
        wt_h[20] = 600;
    } break;
    case SHOW_SAND: {
        memset(sand_grid, 0, sizeof(sand_grid));
        sand_drain = false;
    } break;
    case SHOW_ORBIT: {
        ob_x[0] = 8 * 256;  ob_y[0] = 4 * 256; ob_vx[0] = 0;  ob_vy[0] = 16;
        ob_x[1] = 32 * 256; ob_y[1] = 4 * 256; ob_vx[1] = 0;  ob_vy[1] = -15;
        ob_x[2] = 20 * 256; ob_y[2] = 1 * 256; ob_vx[2] = 36; ob_vy[2] = 0;
    } break;
    case SHOW_STRING: {
        memset(st_y, 0, sizeof(st_y));
        memset(st_v, 0, sizeof(st_v));
        st_y[20] = 600;
    } break;
    case SHOW_STARS: {
        for (int i = 0; i < STAR_N; i++) {
            star_x[i] = (uint8_t)(next_rng() % W);
            star_y[i] = (uint8_t)(next_rng() % H);
            star_ph[i] = (uint8_t)(next_rng() & 63u);
        }
    } break;
    case SHOW_FIRE: {
        memset(fire_h, 0, sizeof(fire_h));
    } break;
    case SHOW_MATRIX: {
        for (int x = 0; x < W; x++) {
            mtx_y[x] = -(int16_t)(next_rng() % (8 * 256));
            mtx_spd[x] = (uint8_t)(40u + (next_rng() % 101u));
            mtx_len[x] = (uint8_t)(2u + (next_rng() % 4u));
        }
    } break;
    case SHOW_ANT: {
        memset(ant_g, 0, sizeof(ant_g));
        ant_x = W / 2; ant_y = H / 2; ant_dir = 0;
        ant_moves = 0; ant_last_pop = 0; ant_stall = 0;
    } break;
    case SHOW_MAZE: {
        mz_reset();
    } break;
    case SHOW_SORT: {
        srt_alg = 0; srt_reset();
    } break;
    case SHOW_AQUARIUM: {
        aq_fish[0] = (aq_fish_t){  4 * 256,  42, 2,  0, 1 };
        aq_fish[1] = (aq_fish_t){ 30 * 256, -34, 4, 11, 1 };
        aq_fish[2] = (aq_fish_t){ 14 * 256,  56, 1,  5, 0 };
        aq_fish[3] = (aq_fish_t){ 24 * 256, -50, 5, 21, 0 };
        aq_bub[0]  = (aq_bubble_t){ 14, 7 * 256, 26,  0 };
        aq_bub[1]  = (aq_bubble_t){ 15, 3 * 256, 32,  8 };
        aq_bub[2]  = (aq_bubble_t){ 27, 5 * 256, 22, 16 };
        aq_bub[3]  = (aq_bubble_t){  4, 2 * 256, 28, 24 };
    } break;
    default:
        break;
    }
}

static void fb_set_cb(int x, int y, void *ctx) {
    uint8_t (*buf)[8] = (uint8_t (*)[8])ctx;
    fb_set(buf, x, y);
}

// Advance and render one frame of ambient show id at timestamp now_ms.
void ambient_shows_step(show_id_t id, uint32_t now_ms) {
    if (id >= SHOW_AI_SNAKE && id <= SHOW_AI_DINO) {
        mini_games_ai_step(now_ms);
        return;
    }
    if (!s_started) {
        s_started = true;
        s_next_ms = now_ms;
        sb_flash_ms = now_ms;
    }
    if ((int32_t)(now_ms - s_next_ms) < 0) return;

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    s_tick++;

    switch (id) {
    case SHOW_RAIN: {
        s_next_ms = now_ms + 8u; // 120 FPS Q8 fluid rain
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + SCALE_7_TO_5[SINE_32[((s_tick >> 3) + m * 5u) & 31u]]);
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            rain_y_q8[x] += rain_spd_q8[x];
            int y = (int)(rain_y_q8[x] >> 8);
            if (y > 11) {
                rain_y_q8[x]   = (int32_t)(-(int)(next_rng() % 8) * 256);
                rain_spd_q8[x] = (uint8_t)(11 + (next_rng() % 12));
                y = (int)(rain_y_q8[x] >> 8);
            }
            for (int t = 0; t < 3; t++) fb_set(fb, x, y - t);
        }
    } break;
    case SHOW_WAVE: {
        s_next_ms = now_ms + 8u; // 120 FPS silky dual-sine ribbon
        uint8_t ph = (uint8_t)(s_tick >> 2);
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + SCALE_7_TO_5[SINE_32[(ph + m * 6u) & 31u]]);
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            uint8_t y1 = SINE_32[(x + ph) & 31u];
            uint8_t y2 = SINE_32[(x * 2 + ph + 8) & 31u];
            fb_set(fb, x, y1);
            fb_set(fb, x, y2);
        }
    } break;
    case SHOW_LIFE: {
        s_next_ms = now_ms + 130u;
        uint8_t next[H][W] = {0};
        uint16_t alive = 0;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int n = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        if (dx == 0 && dy == 0) continue;
                        n += life_grid[(y + dy + H) % H][(x + dx + W) % W];
                    }
                }
                uint8_t cell = life_grid[y][x];
                next[y][x] = (cell && (n == 2 || n == 3)) || (!cell && n == 3) ? 1u : 0u;
                if (next[y][x]) { alive++; fb_set(fb, x, y); }
            }
        }
        memcpy(life_grid, next, sizeof(life_grid));
        if (alive < 6 || ++life_gen > 140) seed_life();
    } break;
    case SHOW_SAKURA: {
        s_next_ms = now_ms + 8u; // 120 FPS Q8 wind drift
        for (int i = 0; i < SAKURA_PETALS; i++) {
            int sway = (SINE_32[(s_tick / 10 + i * 3) & 31u] > 3) ? 8 : 4;
            sak_x_q8[i] -= (9 + sway);
            sak_y_q8[i] += (5 + ((i & 1) * 4));
            if (sak_x_q8[i] < 0) sak_x_q8[i] += W * 256;
            if ((sak_y_q8[i] >> 8) >= H) {
                sak_y_q8[i] = 0;
                sak_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            }
            int px = (int)(sak_x_q8[i] >> 8);
            int py = (int)(sak_y_q8[i] >> 8);
            fb_set(fb, px, py);
            if ((i % 3) == 0) fb_set(fb, (px + 1) % W, py);
        }
    } break;
    case SHOW_KAMEH: {
        s_next_ms = now_ms + 8u; // 120 FPS anime charge & blast
        uint16_t t = (uint16_t)((s_tick >> 2) % 90u);

        // Fighter silhouette
        fb_set(fb, 2, 1); fb_set(fb, 2, 2);
        fb_set(fb, 1, 3); fb_set(fb, 2, 3); fb_set(fb, 3, 3);
        fb_set(fb, 2, 4); fb_set(fb, 2, 5);
        fb_set(fb, 1, 6); fb_set(fb, 3, 6);

        if (t < 36) {
            uint8_t z[MAX7219_NUM_MODULES] = {
                (uint8_t)(2 + (t * 8u) / 36u),
                (uint8_t)(1 + (t > 18 ? 1u : 0u)),
                1, 1, 1
            };
            max7219_set_module_intensities(z);
            // Inward-rushing energy sparks
            int sp = 14 - (int)(t % 12);
            fb_set(fb, 6 + sp, 1); fb_set(fb, 6 + sp, 6);
            fb_set(fb, 6, 3); fb_set(fb, 6, 4);
            if (t > 16) { fb_set(fb, 5, 3); fb_set(fb, 7, 3); fb_set(fb, 5, 4); fb_set(fb, 7, 4); }
        } else if (t < 74) {
            int reach = 6 + (int)(t - 36) * 2;
            if (reach > W) reach = W;
            int front_mod = (reach - 1) / 8;
            if (front_mod >= MAX7219_NUM_MODULES) front_mod = MAX7219_NUM_MODULES - 1;
            uint8_t z[MAX7219_NUM_MODULES];
            for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
                if (m == front_mod) z[m] = 0x0F;
                else if (m < front_mod) z[m] = 0x08;
                else z[m] = 0x01;
            }
            max7219_set_module_intensities(z);
            for (int x = 5; x < reach; x++) {
                fb_set(fb, x, 3); fb_set(fb, x, 4);
                if (((x + (int)t) & 3) == 0) { fb_set(fb, x, 2); fb_set(fb, x, 5); }
            }
            if (reach == W) {
                for (int y = 0; y < H; y++) if ((y + t) & 1u) fb_set(fb, 39, y);
            }
        } else {
            uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
            max7219_set_module_intensities(z);
        }
    } break;
    case SHOW_NEKO: {
        s_next_ms = now_ms + 8u; // 120 FPS Q8 chibi cat walk
        neko_x_q8 += 12;
        if ((neko_x_q8 >> 8) > W) neko_x_q8 = -8 * 256;
        int nx = (int)(neko_x_q8 >> 8);
        uint8_t frame = ((s_tick / 32u) & 3u) == 3u ? 1u : 0u;
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 8; c++) {
                if (NEKO_SPRITE[frame][r] & (0x80u >> c)) fb_set(fb, nx + c, 1 + r);
            }
        }
        int tail_y = SINE_32[(s_tick >> 2) & 31u] > 3 ? 4 : 5;
        fb_set(fb, nx - 1, 5);
        fb_set(fb, nx - 2, tail_y);
    } break;
    case SHOW_SWASTK: {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        draw_8x8_at(fb, 16, SPRITE_SWASTIK);
        int w = (int)((s_tick / 2u) % 14u);
        fb_set(fb, 13 - w, 2); fb_set(fb, 13 - w, 5);
        fb_set(fb, 26 + w, 2); fb_set(fb, 26 + w, 5);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } break;
    case SHOW_OM: {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        draw_8x8_at(fb, 16, SPRITE_OM);
        int w = (int)((s_tick / 2u) % 10u);
        fb_set(fb, 14 - w, 3); fb_set(fb, 14 - w, 4);
        fb_set(fb, 25 + w, 3); fb_set(fb, 25 + w, 4);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } break;
    case SHOW_JAGNT: {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        bool blink = (s_tick % 90u) < 4u;
        fb_set(fb, 19, 0); fb_set(fb, 20, 0);
        fb_set(fb, 19, 1); fb_set(fb, 20, 1);
        fb_set(fb, 19, 2); fb_set(fb, 20, 2);
        const int ex[2] = {13, 26};
        for (int e = 0; e < 2; e++) {
            int cx = ex[e];
            if (blink) {
                for (int dx = -2; dx <= 2; dx++) fb_set(fb, cx + dx, 2);
            } else {
                for (int dy = -2; dy <= 2; dy++) {
                    for (int dx = -2; dx <= 2; dx++) {
                        int d2 = dx * dx + dy * dy;
                        if (d2 >= 2 && d2 <= 5) fb_set(fb, cx + dx, 2 + dy);
                    }
                }
                fb_set(fb, cx, 2);
            }
        }
        for (int x = 14; x <= 25; x++) fb_set(fb, x, (x <= 15 || x >= 24) ? 6 : 7);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } break;
    case SHOW_TRISHL: {
        s_next_ms = now_ms + 32u;
        uint8_t c_brt = BREATH_32[(s_tick / 2u) & 31u];
        uint8_t aura  = (c_brt > 2u) ? (uint8_t)(c_brt - 2u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {
            (uint8_t)(2 + (SINE_32[(s_tick >> 1) & 31u] >> 1)),
            aura, c_brt, aura,
            (uint8_t)(2 + (SINE_32[((s_tick >> 1) + 12u) & 31u] >> 1))
        };
        max7219_set_module_intensities(z);
        draw_8x8_at(fb, 16, SPRITE_TRISHUL);
        int w = (int)((s_tick / 2u) % 14u);
        fb_set(fb, 14 - w, 2); fb_set(fb, 14 - w, 5);
        fb_set(fb, 25 + w, 2); fb_set(fb, 25 + w, 5);
    } break;
    case SHOW_DIYA: {
        s_next_ms = now_ms + 40u;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + (SINE_32[((s_tick >> 2) + (uint16_t)m * 6u) & 31u] >> 1));
            draw_8x8_at(fb, m * 8, SPRITE_DIYA[((s_tick / 3u) + m) & 3u]);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_BREATHE: {
        // 16 s guided box breathing at 120 Hz: 4s inhale, 4s hold, 4s exhale, 4s hold
        s_next_ms = now_ms + 8u;
        uint32_t ph = now_ms % 16000u;
        int half_w = 0;
        uint8_t level = 1;
        if (ph < 4000u) {
            half_w = (int)((ph * 20u) / 4000u);
            level  = (uint8_t)(1u + (ph * 9u) / 4000u);
        } else if (ph < 8000u) {
            half_w = 20;
            level  = (uint8_t)(9u + (SINE_32[(ph / 120u) & 31u] > 4 ? 1u : 0u));
        } else if (ph < 12000u) {
            uint32_t ex = 4000u - (ph - 8000u);
            half_w = (int)((ex * 20u) / 4000u);
            level  = (uint8_t)(1u + (ex * 9u) / 4000u);
        } else {
            half_w = 1;
            level  = 1u;
        }
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int dist = m - 2;
            if (dist < 0) dist = -dist;
            int lv = (int)level - dist;
            z[m] = (uint8_t)((lv < 1) ? 1 : (lv > 15 ? 15 : lv));
        }
        max7219_set_module_intensities(z);
        for (int dx = 0; dx < half_w; dx++) {
            int lx = 19 - dx;
            int rx = 20 + dx;
            for (int y = 2; y <= 5; y++) {
                fb_set(fb, lx, y);
                fb_set(fb, rx, y);
            }
        }
    } break;
    case SHOW_BREAKOUT: {
        s_next_ms = now_ms + 8u;
        // Smooth decaying 5-zone impact flash
        if ((int32_t)(now_ms - sb_flash_ms) >= 0) {
            sb_flash_ms = now_ms + 16u;
            for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
                if (sb_flash[m] > 3u) sb_flash[m]--;
            }
            max7219_set_module_intensities(sb_flash);
        }

        int prev_bx = (int)(sb_bx_q8 >> 8);
        sb_bx_q8 += sb_dx_q8;
        sb_by_q8 += sb_dy_q8;
        int bx = (int)(sb_bx_q8 >> 8);
        int by = (int)(sb_by_q8 >> 8);

        // Top, bottom, and right wall bounces
        if (sb_by_q8 <= 0) {
            sb_by_q8 = 0;
            sb_dy_q8 = (sb_dy_q8 < 0) ? -sb_dy_q8 : sb_dy_q8;
            if (sb_dy_q8 < 18) sb_dy_q8 = 18;
        } else if (sb_by_q8 >= 7 * 256) {
            sb_by_q8 = 7 * 256;
            sb_dy_q8 = (sb_dy_q8 > 0) ? -sb_dy_q8 : sb_dy_q8;
            if (sb_dy_q8 > -18) sb_dy_q8 = -18;
        }
        if (sb_bx_q8 >= 39 * 256) {
            sb_bx_q8 = 39 * 256;
            sb_dx_q8 = (sb_dx_q8 > 0) ? -sb_dx_q8 : sb_dx_q8;
        }
        bx = (int)(sb_bx_q8 >> 8);
        by = (int)(sb_by_q8 >> 8);

        // Predictive AI paddle tracking with oscillating aim offset (hits all 3 zones)
        if ((s_tick % 4u) == 0) {
            int aim = by - 1;
            if (sb_dx_q8 < 0) {
                int off = (int)((s_tick >> 6) % 3u) - 1; // -1, 0, +1
                aim = by - 1 + off;
            }
            if (aim < 0) aim = 0;
            if (aim > 5) aim = 5;
            if (sb_py < aim) sb_py++;
            else if (sb_py > aim) sb_py--;
        }

        // Paddle bounce with realistic variable deflection angles
        if (bx <= 1) {
            sb_bx_q8 = 2 * 256;
            sb_dx_q8 = 46 + (int32_t)(next_rng() % 16u);
            if (by <= sb_py) {
                sb_dy_q8 = -(56 + (int32_t)(next_rng() % 26u));
            } else if (by >= sb_py + 2) {
                sb_dy_q8 = (56 + (int32_t)(next_rng() % 26u));
            } else {
                int32_t mag = 22 + (int32_t)(next_rng() % 26u);
                sb_dy_q8 = (next_rng() & 1u) ? mag : -mag;
            }
            sb_flash[0] = 12u;
        }

        // Brick collision (handles horizontal & vertical faces + jitter to prevent loops)
        if (bx >= 24 && bx <= 38 && by >= 0 && by < 8 && (sb_bricks[bx - 24] & (1u << by))) {
            sb_bricks[bx - 24] &= (uint8_t)~(1u << by);
            if (prev_bx != bx) sb_dx_q8 = -sb_dx_q8;
            else               sb_dy_q8 = -sb_dy_q8;
            sb_dy_q8 += (int32_t)((int)(next_rng() % 11u) - 5);
            if (sb_dy_q8 > 85) sb_dy_q8 = 85;
            if (sb_dy_q8 < -85) sb_dy_q8 = -85;
            if (sb_dy_q8 >= 0 && sb_dy_q8 < 18) sb_dy_q8 = 18;
            if (sb_dy_q8 < 0 && sb_dy_q8 > -18) sb_dy_q8 = -18;
            sb_flash[bx / 8] = 0x0Fu;
            if (++sb_charge_cnt >= 5u) {
                sb_charge_cnt = 0;
                sb_blaster = true;
            }
        }

        // Auto-fire charged blaster at a row containing bricks
        if (sb_blaster && sb_bolt_x < 0) {
            int row = sb_py + 1;
            bool row_has_brick = false;
            for (int i = 0; i < 15; i++) {
                if (sb_bricks[i] & (1u << row)) { row_has_brick = true; break; }
            }
            if (row_has_brick) {
                sb_blaster = false;
                sb_bolt_x = 2;
                sb_bolt_y = (int8_t)row;
                sb_flash[0] = 11u;
            }
        }
        if (sb_bolt_x >= 0) {
            if ((s_tick & 1u) == 0) sb_bolt_x += 1; // Smooth readable bolt, every col 24..38
            if (sb_bolt_x >= 24 && sb_bolt_x <= 38) {
                int bi = sb_bolt_x - 24;
                if (sb_bricks[bi] & (1u << sb_bolt_y)) {
                    sb_bricks[bi] &= (uint8_t)~(1u << sb_bolt_y);
                    sb_flash[sb_bolt_x / 8] = 0x0Fu;
                    sb_bolt_x = -1;
                }
            }
            if (sb_bolt_x > 39) sb_bolt_x = -1;
        }

        // Stage clear -> celebrate flash & load next layout
        bool any = false;
        for (int i = 0; i < 15; i++) if (sb_bricks[i]) { any = true; break; }
        if (!any) {
            sb_stage++;
            sb_load_stage(sb_stage);
            sb_bx_q8 = 6 * 256;
            sb_by_q8 = (int32_t)((1 + (next_rng() % 6u)) * 256);
            sb_dx_q8 = 54;
            sb_dy_q8 = (next_rng() & 1u) ? 38 : -38;
            sb_bolt_x = -1;
            for (int m = 0; m < MAX7219_NUM_MODULES; m++) sb_flash[m] = 14u;
        }

        // Draw paddle (center blinks when blaster armed), bricks, bolt, ball
        for (int r = 0; r < 3; r++) {
            if (r == 1 && sb_blaster && ((now_ms / 83u) & 1u)) continue;
            fb_set(fb, 1, sb_py + r);
        }
        for (int i = 0; i < 15; i++) {
            for (int y = 0; y < 8; y++) if (sb_bricks[i] & (1u << y)) fb_set(fb, 24 + i, y);
        }
        if (sb_bolt_x >= 0) fb_set(fb, sb_bolt_x, sb_bolt_y);
        fb_set(fb, bx, by);
    } break;
    case SHOW_BOUNCE: {
        s_next_ms = now_ms + 8u;
        if (bnc_corner_until_ms != 0 && (int32_t)(now_ms - bnc_corner_until_ms) < 0) {
            uint8_t pulse = (((now_ms / 80u) & 1u) == 0) ? 0x0Fu : 0x00u;
            max7219_set_intensity(pulse);
        } else {
            if (bnc_corner_until_ms != 0) {
                bnc_corner_until_ms = 0;
                max7219_set_intensity(BNC_SHADES[bnc_shade_idx]);
            }
            if ((s_tick % 5u) == 0) {
                bnc_x = (int8_t)(bnc_x + bnc_dx);
                bnc_y = (int8_t)(bnc_y + bnc_dy);
                bool hx = (bnc_x <= 0 || bnc_x >= W - 1);
                bool hy = (bnc_y <= 0 || bnc_y >= H - 1);
                if (bnc_x <= 0) { bnc_x = 0; bnc_dx = 1; }
                else if (bnc_x >= W - 1) { bnc_x = W - 1; bnc_dx = -1; }
                if (bnc_y <= 0) { bnc_y = 0; bnc_dy = 1; }
                else if (bnc_y >= H - 1) { bnc_y = H - 1; bnc_dy = -1; }
                if (hx && hy) {
                    bnc_corner_until_ms = now_ms + 400u;
                } else if (hx || hy) {
                    bnc_shade_idx = (uint8_t)((bnc_shade_idx + 1u) % 6u);
                    max7219_set_intensity(BNC_SHADES[bnc_shade_idx]);
                }
            }
        }
        fb_set(fb, bnc_x, bnc_y); // Strictly 1 LED lit
    } break;
    case SHOW_HORIZON: {
        s_next_ms = now_ms + 8u;
        // Static hill silhouettes on Mod[0] (left) and Mod[4] (right)
        for (int x = 0; x <= 12; x++) {
            int top = (x * 7) / 12;
            for (int y = top; y < H; y++) fb_set(fb, x, y);
        }
        for (int x = 27; x < W; x++) {
            int top = ((39 - x) * 7) / 12;
            for (int y = top; y < H; y++) fb_set(fb, x, y);
        }
        uint32_t ph = now_ms % 24000u;
        bool is_day = (ph < 12000u);
        uint32_t t = is_day ? ph : (ph - 12000u);
        int cx = 6 + (int)((t * 28u) / 12000u);
        uint8_t arc = SINE_32[(t * 16u) / 12000u];
        int cy = 6 - (int)((arc * 5u) / 7u);
        int cm = cx / 8;
        if (cm >= MAX7219_NUM_MODULES) cm = MAX7219_NUM_MODULES - 1;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int d = m - cm; if (d < 0) d = -d;
            if (is_day) z[m] = (d == 0) ? 0x0Au : (d == 1 ? 0x04u : 0x01u);
            else        z[m] = (d == 0) ? 0x03u : (d == 1 ? 0x01u : 0x00u);
        }
        max7219_set_module_intensities(z);
        if (is_day) {
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if (dx == 0 || dy == 0) fb_set(fb, cx + dx, cy + dy);
        } else {
            // Crescent moon + twinkling stars
            fb_set(fb, cx, cy - 1); fb_set(fb, cx - 1, cy); fb_set(fb, cx, cy + 1);
            if (((now_ms / 400u) & 1u) == 0) fb_set(fb, 15, 1);
            if (((now_ms / 550u) & 1u) == 0) fb_set(fb, 22, 2);
            if (((now_ms / 700u) & 1u) == 0) fb_set(fb, 18, 0);
            if (((now_ms / 500u) & 1u) == 0) fb_set(fb, 25, 1);
        }
    } break;
    case SHOW_SCANNER: {
        s_next_ms = now_ms + 8u;
        uint8_t ph = (uint8_t)((s_tick >> 2) & 31u);
        int hx = (int)((SINE_32[ph] * (W - 1)) / 7);
        int hm = hx / 8;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            int d = m - hm; if (d < 0) d = -d;
            z[m] = (d == 0) ? 0x0Fu : (d == 1 ? 0x05u : 0x01u);
        }
        max7219_set_module_intensities(z);
        for (int t = -2; t <= 2; t++) for (int y = 2; y <= 5; y++) fb_set(fb, hx + t, y);
    } break;
    case SHOW_EQUALIZER: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {0};
        for (int b = 0; b < 13; b++) {
            uint8_t h = (uint8_t)(1u + SINE_32[((s_tick >> 2) + (uint16_t)b * 5u) & 31u]);
            if (h > eq_peak[b]) eq_peak[b] = h;
            else if ((s_tick & 7u) == 0 && eq_peak[b] > 0) eq_peak[b]--;
            int x0 = b * 3;
            for (int r = 0; r < h && r < 8; r++) {
                fb_set(fb, x0, 7 - r); fb_set(fb, x0 + 1, 7 - r);
            }
            if (eq_peak[b] > 0 && eq_peak[b] <= 8) fb_set(fb, x0, 8 - eq_peak[b]);
            int m = x0 / 8;
            if (m < MAX7219_NUM_MODULES && h > z[m]) z[m] = h;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_FIREWORKS: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int i = 0; i < 2; i++) {
            if (fw_state[i] == 0 && (next_rng() & 63u) == 0) {
                fw_state[i] = 1;
                fw_x[i] = (int32_t)(4 + (next_rng() % 32));
                fw_y_q8[i] = 7 * 256;
                fw_vy_q8[i] = -70;
            } else if (fw_state[i] == 1) {
                fw_y_q8[i] += fw_vy_q8[i];
                int fy = (int)(fw_y_q8[i] >> 8);
                fb_set(fb, fw_x[i], fy);
                if (fy <= 2) { fw_state[i] = 2; fw_burst_ms[i] = now_ms; }
            } else if (fw_state[i] == 2) {
                uint32_t el = now_ms - fw_burst_ms[i];
                int r = (int)(el / 60u);
                int m = fw_x[i] / 8;
                if (m >= 0 && m < MAX7219_NUM_MODULES) z[m] = (uint8_t)(r < 6 ? (15 - r * 2) : 1);
                fb_set(fb, fw_x[i] + r, 2); fb_set(fb, fw_x[i] - r, 2);
                fb_set(fb, fw_x[i], 2 + r); fb_set(fb, fw_x[i], 2 - r);
                fb_set(fb, fw_x[i] + r, 2 + r); fb_set(fb, fw_x[i] - r, 2 + r);
                if (el > 420u) fw_state[i] = 0;
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_WARP: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {0x0B, 0x04, 0x01, 0x04, 0x0B};
        max7219_set_module_intensities(z);
        for (int i = 0; i < 18; i++) {
            wrp_x_q8[i] += wrp_vx_q8[i]; wrp_y_q8[i] += wrp_vy_q8[i];
            int sx = (int)(wrp_x_q8[i] >> 8), sy = (int)(wrp_y_q8[i] >> 8);
            if (sx < 0 || sx >= W || sy < 0 || sy >= H) {
                wrp_x_q8[i] = 20 * 256; wrp_y_q8[i] = 4 * 256;
                wrp_vx_q8[i] = (int16_t)((int)(next_rng() % 80) - 40);
                wrp_vy_q8[i] = (int16_t)((int)(next_rng() % 30) - 15);
                if (wrp_vx_q8[i] == 0 && wrp_vy_q8[i] == 0) wrp_vx_q8[i] = 24;
            } else {
                fb_set(fb, sx, sy);
            }
        }
    } break;
    case SHOW_PENDULUM: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + (SINE_32[((s_tick >> 3) + (uint16_t)m * 6u) & 31u] >> 1));
        }
        max7219_set_module_intensities(z);
        for (int i = 0; i < 10; i++) {
            int y = SINE_32[((s_tick * (10u + (uint16_t)i)) >> 5) & 31u];
            fb_set(fb, 2 + i * 4, y);
        }
    } break;
    case SHOW_HELIX: {
        s_next_ms = now_ms + 8u;
        uint8_t ph = (uint8_t)(s_tick >> 2);
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            z[m] = (uint8_t)(2 + (SINE_32[(ph + (uint16_t)m * 6u) & 31u]));
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            uint8_t y1 = SINE_32[(x + ph) & 31u];
            uint8_t y2 = SINE_32[(x + ph + 16u) & 31u];
            fb_set(fb, x, y1); fb_set(fb, x, y2);
            if ((x & 3) == 0) {
                int lo = (y1 < y2) ? y1 : y2, hi = (y1 < y2) ? y2 : y1;
                for (int r = lo; r <= hi; r++) fb_set(fb, x, r);
            }
        }
    } break;
    case SHOW_RIPPLES: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int i = 0; i < 3; i++) {
            if (!rip_act[i] && (next_rng() & 63u) == 0) {
                rip_act[i] = true; rip_x[i] = (int8_t)(next_rng() % W);
                rip_y[i] = (int8_t)(next_rng() % H); rip_r[i] = 0;
            } else if (rip_act[i]) {
                if ((s_tick & 7u) == 0) rip_r[i]++;
                int m = rip_x[i] / 8;
                if (m >= 0 && m < MAX7219_NUM_MODULES && z[m] < 10) z[m] = 10;
                for (int y = 0; y < H; y++) {
                    for (int x = 0; x < W; x++) {
                        int d = (x > rip_x[i] ? x - rip_x[i] : rip_x[i] - x) +
                                (y > rip_y[i] ? y - rip_y[i] : rip_y[i] - y);
                        if (d == rip_r[i]) fb_set(fb, x, y);
                    }
                }
                if (rip_r[i] > 10) rip_act[i] = false;
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_FIREFLIES: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int i = 0; i < 12; i++) {
            ff_x_q8[i] += ff_vx_q8[i]; ff_y_q8[i] += ff_vy_q8[i];
            if (ff_x_q8[i] < 0) { ff_x_q8[i] = 0; ff_vx_q8[i] = (int16_t)-ff_vx_q8[i]; }
            if (ff_x_q8[i] >= W * 256) { ff_x_q8[i] = (W - 1) * 256; ff_vx_q8[i] = (int16_t)-ff_vx_q8[i]; }
            if (ff_y_q8[i] < 0) { ff_y_q8[i] = 0; ff_vy_q8[i] = (int16_t)-ff_vy_q8[i]; }
            if (ff_y_q8[i] >= H * 256) { ff_y_q8[i] = (H - 1) * 256; ff_vy_q8[i] = (int16_t)-ff_vy_q8[i]; }
            int fx = (int)(ff_x_q8[i] >> 8), fy = (int)(ff_y_q8[i] >> 8);
            fb_set(fb, fx, fy);
            int m = fx / 8;
            if (m >= 0 && m < MAX7219_NUM_MODULES && z[m] < 13) z[m] = (uint8_t)(z[m] + 2u);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_LAVA: {
        s_next_ms = now_ms + 8u;
        uint16_t sf = anim_speed_q8_factor();
        for (int i = 0; i < 4; i++) {
            lv_x[i] += ((int32_t)lv_vx[i] * (int32_t)sf) >> 8;
            lv_y[i] += ((int32_t)lv_vy[i] * (int32_t)sf) >> 8;
            if (lv_x[i] < 2 * 256 || lv_x[i] > 37 * 256) lv_vx[i] = (int16_t)-lv_vx[i];
            if (lv_y[i] < 1 * 256 || lv_y[i] > 6 * 256)  lv_vy[i] = (int16_t)-lv_vy[i];
        }
        uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int32_t field = 0;
                for (int i = 0; i < 4; i++) {
                    int32_t dx = x - (lv_x[i] >> 8);
                    int32_t dy = y - (lv_y[i] >> 8);
                    field += 200 / (dx * dx + dy * dy + 1);
                }
                if (field >= 65) {
                    fb_set(fb, x, y);
                    int m = x / 8;
                    if (field > 140 && z[m] < 12) z[m] = 12;
                }
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_WATER: {
        s_next_ms = now_ms + 8u;
        if ((s_tick % 300u) == 0) wt_h[2 + (next_rng() % 36)] = 700;
        for (int x = 0; x < W; x++) {
            int16_t hl = (x > 0) ? wt_h[x - 1] : wt_h[0];
            int16_t hr = (x < W - 1) ? wt_h[x + 1] : wt_h[W - 1];
            int32_t acc = ((int32_t)hl + hr - 2 * wt_h[x]) / 12 - wt_v[x] / 28 - wt_h[x] / 64;
            wt_v[x] = (int16_t)(wt_v[x] + acc);
        }
        uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
        for (int x = 0; x < W; x++) {
            wt_h[x] = (int16_t)(wt_h[x] + wt_v[x]);
            int sy = 4 - (wt_h[x] / 200);
            if (sy < 0) sy = 0;
            if (sy > 7) sy = 7;
            for (int r = sy; r < H; r++) fb_set(fb, x, r);
            int m = x / 8;
            uint8_t e = (uint8_t)(2 + (7 - sy));
            if (e > z[m]) z[m] = e;
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_SAND: {
        s_next_ms = now_ms + 16u;
        int ex = (int)(SINE_32[(s_tick >> 4) & 31u] * 5u + 2u);
        if (!sand_drain && sand_grid[0][ex] == 0) sand_grid[0][ex] = 1;
        if (sand_drain) {
            for (int x = 0; x < W; x++) if ((x & 3) == 0) sand_grid[H - 1][x] = 0;
        }
        uint16_t cnt = 0;
        uint8_t z[MAX7219_NUM_MODULES] = {1, 1, 1, 1, 1};
        for (int y = H - 2; y >= 0; y--) {
            for (int x = 0; x < W; x++) {
                if (!sand_grid[y][x]) continue;
                if (!sand_grid[y + 1][x]) { sand_grid[y][x] = 0; sand_grid[y + 1][x] = 1; }
                else if (x > 0 && !sand_grid[y + 1][x - 1]) { sand_grid[y][x] = 0; sand_grid[y + 1][x - 1] = 1; }
                else if (x < W - 1 && !sand_grid[y + 1][x + 1]) { sand_grid[y][x] = 0; sand_grid[y + 1][x + 1] = 1; }
            }
        }
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                if (sand_grid[y][x]) {
                    cnt++;
                    fb_set(fb, x, y);
                    int m = x / 8;
                    if (z[m] < 10) z[m]++;
                }
            }
        }
        if (cnt > 208) sand_drain = true;
        else if (cnt < 20) sand_drain = false;
        max7219_set_module_intensities(z);
    } break;
    case SHOW_CRADLE: {
        s_next_ms = now_ms + 8u;
        static const uint8_t SWING_16[16] = {0, 1, 2, 2, 3, 3, 4, 4, 4, 4, 3, 3, 2, 2, 1, 0};
        uint16_t ph = (uint16_t)((s_tick >> 1) % 64u);
        uint8_t z[MAX7219_NUM_MODULES] = {3, 3, 3, 3, 3};
        int off_l = 0, off_r = 0;
        if (ph < 16) off_l = (int)SWING_16[ph];
        else if (ph < 32) { int s = (ph - 16) / 3; if (s < 5) z[s] = 0x0F; }
        else if (ph < 48) { int r = (int)SWING_16[ph - 32]; off_r = (r > 3) ? 3 : r; }
        else { int s = 4 - (ph - 48) / 3; if (s >= 0 && s < 5) z[s] = 0x0F; }
        max7219_set_module_intensities(z);
        for (int m = 0; m < 5; m++) {
            int bx = 4 + m * 8 + (m == 0 ? -off_l : (m == 4 ? off_r : 0));
            int by = (m == 0 && off_l > 3) || (m == 4 && off_r > 3) ? 4 : 6;
            if (bx >= 0 && bx < W) {
                fb_set(fb, 4 + m * 8, 0);
                fb_set(fb, bx, by); fb_set(fb, bx, by - 1);
            }
        }
    } break;
    case SHOW_ORBIT: {
        s_next_ms = now_ms + 8u;
        uint8_t z[MAX7219_NUM_MODULES] = {2, 3, 7, 3, 2};
        fb_set(fb, 20, 4); fb_set(fb, 19, 4); fb_set(fb, 21, 4); fb_set(fb, 20, 3); fb_set(fb, 20, 5);
        for (int i = 0; i < 3; i++) {
            int32_t dx = 20 * 256 - ob_x[i];
            int32_t dy = 4 * 256 - ob_y[i];
            int32_t r2 = ((dx >> 8) * (dx >> 8)) + ((dy >> 8) * (dy >> 8)) + 4;
            ob_vx[i] += (dx / r2) >> 3;
            ob_vy[i] += (dy / r2) >> 3;
            ob_x[i] += ob_vx[i];
            ob_y[i] += ob_vy[i];
            int cx = (int)(ob_x[i] >> 8), cy = (int)(ob_y[i] >> 8);
            if (cx < -4 || cx > W + 3 || cy < -4 || cy > H + 3) {
                ob_x[i] = (i == 0) ? 8 * 256 : (i == 1 ? 32 * 256 : 20 * 256);
                ob_y[i] = (i == 2) ? 1 * 256 : 4 * 256;
                ob_vx[i] = (i == 2) ? 36 : 0;
                ob_vy[i] = (i == 0) ? 16 : (i == 1 ? -15 : 0);
                continue;
            }
            if (cx >= 0 && cx < W && cy >= 0 && cy < H) {
                fb_set(fb, cx, cy);
                int m = cx / 8;
                if (m == 2) z[2] = 0x0F;
                else if (z[m] < 10) z[m] = 10;
            }
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_STRING: {
        s_next_ms = now_ms + 8u;
        if ((s_tick % 360u) == 0) st_y[4 + (next_rng() % 32)] = 650;
        for (int x = 1; x < W - 1; x++) {
            int32_t acc = ((int32_t)st_y[x - 1] + st_y[x + 1] - 2 * st_y[x]) / 10 - st_v[x] / 36;
            st_v[x] = (int16_t)(st_v[x] + acc);
        }
        uint8_t z[MAX7219_NUM_MODULES] = {2, 2, 2, 2, 2};
        for (int x = 0; x < W; x++) {
            st_y[x] = (int16_t)(st_y[x] + st_v[x]);
            int sy = 4 - (st_y[x] / 220);
            if (sy < 0) sy = 0;
            if (sy > 7) sy = 7;
            fb_set(fb, x, sy);
            int m = x / 8;
            int e = 2 + (st_y[x] >= 0 ? st_y[x] : -st_y[x]) / 80;
            if (e > z[m]) z[m] = (uint8_t)(e > 15 ? 15 : e);
        }
        max7219_set_module_intensities(z);
    } break;
    case SHOW_STARS: {
        s_next_ms = now_ms + 40u;
        max7219_set_intensity(3);
        for (int i = 0; i < STAR_N; i++) {
            uint8_t p = (uint8_t)((s_tick + star_ph[i]) & 63u);
            if (p < 40u) fb_set(fb, star_x[i], star_y[i]);
            if (p == 63u) { star_x[i] = (uint8_t)(next_rng() % W); star_y[i] = (uint8_t)(next_rng() % H); }
        }
    } break;
    case SHOW_FIRE: {
        s_next_ms = now_ms + 33u;
        max7219_set_intensity(6);
        for (int x = 0; x < W; x++) fire_h[H][x] = ((next_rng() % 10u) < 9u) ? 7u : 5u;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int sx = x + (int)(next_rng() % 3u) - 1;
                if (sx < 0) sx = 0; else if (sx >= W) sx = W - 1;
                uint8_t src = fire_h[y + 1][sx];
                uint8_t dec = (uint8_t)((next_rng() & 1u) + ((y < 3) ? 1u : 0u));
                fire_h[y][x] = (src > dec) ? (uint8_t)(src - dec) : 0u;
                uint8_t h = fire_h[y][x];
                if (h >= 4u || (h >= 2u && ((s_tick + x + y) & 1u))) fb_set(fb, x, y);
            }
        }
    } break;
    case SHOW_MATRIX: {
        s_next_ms = now_ms + 16u;
        max7219_set_intensity(6);
        for (int x = 0; x < W; x++) {
            mtx_y[x] = (int16_t)(mtx_y[x] + mtx_spd[x]);
            int hy = mtx_y[x] >> 8;
            if (hy - (int)mtx_len[x] >= H) {
                mtx_y[x] = -(int16_t)(1 + (next_rng() % 4)) * 256;
                mtx_spd[x] = (uint8_t)(40u + (next_rng() % 101u));
                mtx_len[x] = (uint8_t)(2u + (next_rng() % 4u));
                hy = mtx_y[x] >> 8;
            }
            for (int k = 0; k <= (int)mtx_len[x]; k++) {
                int py = hy - k;
                if (k == 0 && ((s_tick + x) & 7u) == 0u) continue;
                if (py >= 0 && py < H) fb_set(fb, x, py);
            }
        }
    } break;
    case SHOW_ANT: {
        s_next_ms = now_ms + 16u;
        max7219_set_intensity(5);
        static const int8_t DX[4] = {0, 1, 0, -1}, DY[4] = {-1, 0, 1, 0};
        for (int m = 0; m < 6; m++) {
            if (ant_g[ant_y][ant_x]) { ant_dir = (uint8_t)((ant_dir + 3u) & 3u); ant_g[ant_y][ant_x] = 0; }
            else { ant_dir = (uint8_t)((ant_dir + 1u) & 3u); ant_g[ant_y][ant_x] = 1; }
            ant_x = (uint8_t)((ant_x + W + DX[ant_dir]) % W);
            ant_y = (uint8_t)((ant_y + H + DY[ant_dir]) % H);
            ant_moves++;
        }
        uint16_t pop = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (ant_g[y][x]) { fb_set(fb, x, y); pop++; }
        if (pop == ant_last_pop) ant_stall++; else { ant_stall = 0; ant_last_pop = pop; }
        if ((now_ms / 125u) & 1u) fb_set(fb, ant_x, ant_y);
        if (ant_moves >= 3000u || ant_stall >= 34u) {
            memset(ant_g, 0, sizeof(ant_g)); ant_x = W / 2; ant_y = H / 2; ant_dir = 0;
            ant_moves = 0; ant_last_pop = 0; ant_stall = 0;
        }
    } break;
    case SHOW_MAZE: {
        max7219_set_intensity(5);
        static const int8_t CDX[4] = {1, -1, 0, 0}, CDY[4] = {0, 0, 1, -1};
        if (mz_phase == 0) {
            s_next_ms = now_ms + 40u;
            if (mz_sp >= 0) {
                uint8_t cur = mz_stk[mz_sp];
                int cx = cur % MZ_W, cy = cur / MZ_W;
                uint8_t nbr[4]; int nn = 0;
                for (int d = 0; d < 4; d++) {
                    int nx = cx + CDX[d], ny = cy + CDY[d];
                    if (nx >= 0 && nx < MZ_W && ny >= 0 && ny < MZ_H && !mz_vis[ny * MZ_W + nx]) nbr[nn++] = (uint8_t)d;
                }
                if (nn > 0) {
                    int d = nbr[next_rng() % (uint32_t)nn];
                    int nx = cx + CDX[d], ny = cy + CDY[d];
                    mz_walls[cy * 2 + 1 + CDY[d]][cx * 2 + 1 + CDX[d]] = 0;
                    mz_walls[ny * 2 + 1][nx * 2 + 1] = 0;
                    uint8_t ni = (uint8_t)(ny * MZ_W + nx);
                    mz_vis[ni] = 1; mz_stk[++mz_sp] = ni;
                } else mz_sp--;
            } else {
                // BFS from 0 to (MZ_W-1, MZ_H-1)
                uint8_t q[MZ_W * MZ_H], qh = 0, qt = 0;
                memset(mz_vis, 0, sizeof(mz_vis));
                memset(mz_prev, 0xFF, sizeof(mz_prev));
                q[qt++] = 0; mz_vis[0] = 1;
                uint8_t goal = (uint8_t)(MZ_W * MZ_H - 1);
                while (qh < qt) {
                    uint8_t cur = q[qh++];
                    if (cur == goal) break;
                    int cx = cur % MZ_W, cy = cur / MZ_W;
                    for (int d = 0; d < 4; d++) {
                        int nx = cx + CDX[d], ny = cy + CDY[d];
                        if (nx >= 0 && nx < MZ_W && ny >= 0 && ny < MZ_H &&
                            !mz_walls[cy * 2 + 1 + CDY[d]][cx * 2 + 1 + CDX[d]]) {
                            uint8_t ni = (uint8_t)(ny * MZ_W + nx);
                            if (!mz_vis[ni]) { mz_vis[ni] = 1; mz_prev[ni] = cur; q[qt++] = ni; }
                        }
                    }
                }
                mz_plen = 0;
                for (uint8_t u = goal; u != 0xFF && mz_plen < MZ_W * MZ_H; u = mz_prev[u]) mz_path[mz_plen++] = u;
                mz_pidx = mz_plen - 1;
                mz_phase = 1;
            }
        } else if (mz_phase == 1) {
            s_next_ms = now_ms + 60u;
            if (mz_pidx > 0) mz_pidx--; else { mz_phase = 2; mz_hold_ms = now_ms + 2000u; }
        } else {
            s_next_ms = now_ms + 60u;
            if ((int32_t)(now_ms - mz_hold_ms) >= 0) mz_reset();
        }
        for (int y = 0; y < H; y++) for (int x = 0; x < 39; x++) if (mz_walls[y][x]) fb_set(fb, x, y);
        if (mz_phase >= 1 && ((now_ms / 150u) & 1u)) {
            for (int k = mz_plen - 1; k >= mz_pidx; k--) {
                uint8_t u = mz_path[k];
                fb_set(fb, (u % MZ_W) * 2 + 1, (u / MZ_W) * 2 + 1);
            }
        }
    } break;
    case SHOW_SORT: {
        max7219_set_intensity(6);
        int ca = -1, cb = -1;
        if (srt_phase == 0) {
            s_next_ms = now_ms + 12u;
            if (srt_alg == 0) { // bubble
                if (srt_i < W - 1) {
                    ca = srt_j; cb = srt_j + 1;
                    if (srt_v[srt_j] > srt_v[srt_j + 1]) { uint8_t t = srt_v[srt_j]; srt_v[srt_j] = srt_v[srt_j + 1]; srt_v[srt_j + 1] = t; }
                    if (++srt_j >= W - 1 - srt_i) { srt_j = 0; srt_i++; }
                } else { srt_phase = 1; srt_i = 0; }
            } else if (srt_alg == 1) { // insertion
                if (srt_i == 0) { srt_i = 1; srt_j = 1; }
                if (srt_i < W) {
                    if (srt_j > 0 && srt_v[srt_j - 1] > srt_v[srt_j]) {
                        ca = srt_j - 1; cb = srt_j;
                        uint8_t t = srt_v[srt_j - 1]; srt_v[srt_j - 1] = srt_v[srt_j]; srt_v[srt_j] = t;
                        srt_j--;
                    } else { srt_i++; srt_j = srt_i; }
                } else { srt_phase = 1; srt_i = 0; }
            } else { // cocktail
                if (srt_lo < srt_hi) {
                    if (srt_dir) {
                        ca = srt_j; cb = srt_j + 1;
                        if (srt_v[srt_j] > srt_v[srt_j + 1]) { uint8_t t = srt_v[srt_j]; srt_v[srt_j] = srt_v[srt_j + 1]; srt_v[srt_j + 1] = t; }
                        if (++srt_j >= srt_hi) { srt_hi--; srt_dir = 0; srt_j = srt_hi; }
                    } else {
                        if (srt_j > srt_lo) {
                            ca = srt_j - 1; cb = srt_j;
                            if (srt_v[srt_j - 1] > srt_v[srt_j]) { uint8_t t = srt_v[srt_j - 1]; srt_v[srt_j - 1] = srt_v[srt_j]; srt_v[srt_j] = t; }
                            srt_j--;
                        } else { srt_lo++; srt_dir = 1; srt_j = srt_lo; }
                    }
                } else { srt_phase = 1; srt_i = 0; }
            }
        } else if (srt_phase == 1) {
            s_next_ms = now_ms + 10u;
            if (srt_i < W) srt_i++; else { srt_phase = 2; srt_hold_ms = now_ms + 1000u; }
        } else {
            s_next_ms = now_ms + 20u;
            if ((int32_t)(now_ms - srt_hold_ms) >= 0) { srt_alg = (uint8_t)((srt_alg + 1u) % 3u); srt_reset(); }
        }
        bool hi_on = ((now_ms / 50u) & 1u) == 0u;
        for (int x = 0; x < W; x++) {
            if ((x == ca || x == cb) && !hi_on) continue;
            int bh = (srt_phase == 1 && x == (int)srt_i) ? H : (int)srt_v[x];
            for (int y = H - bh; y < H; y++) fb_set(fb, x, y);
        }
    } break;
    case SHOW_HEART: {
        // Classic betel-leaf heart with lub-dub heartbeat pulse + radiating waves
        s_next_ms = now_ms + 16u;
        static const uint8_t HEART_BIG[8] = {
            0x66, 0xFF, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00
        };
        static const uint8_t HEART_SML[8] = {
            0x00, 0x66, 0x7E, 0x7E, 0x3C, 0x18, 0x00, 0x00
        };
        uint32_t hb = now_ms % 1000u;
        bool beat = (hb < 110u) || (hb >= 210u && hb < 320u); // lub-dub double pulse
        uint8_t c_brt = beat ? 0x0Bu : (uint8_t)(2u + (SINE_32[(hb * 32u / 1000u) & 31u] >> 1));
        uint8_t mid_b = (c_brt > 3u) ? (uint8_t)(c_brt - 3u) : 1u;
        uint8_t out_b = (c_brt > 6u) ? (uint8_t)(c_brt - 6u) : 1u;
        uint8_t z[MAX7219_NUM_MODULES] = {out_b, mid_b, c_brt, mid_b, out_b};
        max7219_set_module_intensities(z);

        draw_8x8_at(fb, 16, beat ? HEART_BIG : HEART_SML);
        // Radiating side pulse arcs across [1|0] and [3|4]
        int w = (int)((hb * 14u) / 1000u);
        if (w < 14) {
            fb_set(fb, 14 - w, 3); fb_set(fb, 14 - w, 4);
            fb_set(fb, 25 + w, 3); fb_set(fb, 25 + w, 4);
            if (w >= 2 && w < 12) {
                fb_set(fb, 15 - w, 2); fb_set(fb, 15 - w, 5);
                fb_set(fb, 24 + w, 2); fb_set(fb, 24 + w, 5);
            }
        }
    } break;
    case SHOW_ECG: {
        // Live cardiac monitor P-Q-R-S-T sweep with erase gap & bright R-wave spotlight
        s_next_ms = now_ms + 8u;
        // 20-column repeating P-Q-R-S-T waveform (row 0 = top, row 7 = bottom)
        static const uint8_t ECG_WAVE[20] = {
            5, 5, 4, 4, 5, 5, 6, 1, 7, 5, 5, 4, 3, 4, 5, 5, 5, 5, 5, 5
        };
        int head = (int)((now_ms / 48u) % W);
        int hm = head / 8;
        uint8_t head_y = ECG_WAVE[head % 20];
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            if (m == hm) z[m] = (head_y <= 2) ? 0x0Fu : 0x0Au; // Flash bright on R-peak
            else {
                int dist = (hm - m + MAX7219_NUM_MODULES) % MAX7219_NUM_MODULES;
                z[m] = (dist == 1) ? 0x06u : (dist == 2 ? 0x04u : (dist == 3 ? 0x02u : 0x01u));
            }
        }
        max7219_set_module_intensities(z);
        for (int x = 0; x < W; x++) {
            // 5-pixel moving erase gap just ahead of the stylus
            int ahead = (x - head + W) % W;
            if (ahead >= 1 && ahead <= 5) continue;
            uint8_t y = ECG_WAVE[x % 20];
            uint8_t yp = ECG_WAVE[(x + 19) % 20];
            fb_set(fb, x, y);
            // Connect steep QRS vertical strokes cleanly
            int lo = (y < yp) ? y : yp;
            int hi = (y < yp) ? yp : y;
            if (ahead != 6 && hi - lo > 1) {
                for (int r = lo; r <= hi; r++) fb_set(fb, x, r);
            }
        }
    } break;
    case SHOW_AQUARIUM: {
        // 5-module underwater tank: swaying kelp, rising bubbles, 4 wagging fish
        s_next_ms = now_ms + 24u;

        // Subtle underwater caustic shimmer across the 5 modules
        uint8_t z[MAX7219_NUM_MODULES];
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            uint8_t wave = SINE_32[((s_tick >> 2) + (uint32_t)(m * 6)) & 31u];
            z[m] = (uint8_t)(2u + (wave >> 2)); // 2..5 intensity
        }
        max7219_set_module_intensities(z);

        // 4 swaying seaweed/kelp stalks along the tank floor
        static const uint8_t KELP_X[4] = { 3, 13, 27, 36 };
        static const uint8_t KELP_H[4] = { 3,  4,  3,  4 };
        for (int k = 0; k < 4; k++) {
            int sway = (SINE_32[((s_tick >> 3) + (uint32_t)(k * 9)) & 31u] >= 8u) ? 1 : 0;
            if (k & 1) sway = -sway;
            int kx = KELP_X[k];
            int kh = KELP_H[k];
            for (int r = 0; r < kh; r++) {
                int off = (r >= 2) ? sway : 0;
                fb_set(fb, kx + off, 7 - r);
            }
        }
        // Small bubbler stone at x=14..15, y=7
        fb_set(fb, 14, 7);
        fb_set(fb, 15, 7);

        // 4 rising air bubbles with gentle horizontal wobble
        for (int b = 0; b < 4; b++) {
            aq_bub[b].y_q8 -= (int16_t)aq_bub[b].spd_q8;
            if (aq_bub[b].y_q8 < -256) {
                aq_bub[b].y_q8 = 6 * 256 + (int16_t)(next_rng() & 0x7Fu);
            }
            int by = aq_bub[b].y_q8 >> 8;
            if (by >= 0 && by < H) {
                int wob = (SINE_32[((s_tick >> 2) + aq_bub[b].phase) & 31u] >= 8u) ? 1 : 0;
                fb_set(fb, (int)aq_bub[b].base_x + wob, by);
            }
        }

        // 4 swimming fish (2 big 5x3, 2 small 3x3) with wagging tails and gentle bob
        for (int f = 0; f < 4; f++) {
            aq_fish[f].x_q8 += aq_fish[f].vx_q8;
            if (aq_fish[f].vx_q8 > 0 && aq_fish[f].x_q8 > (W + 4) * 256) {
                aq_fish[f].vx_q8 = (int16_t)(-aq_fish[f].vx_q8);
            } else if (aq_fish[f].vx_q8 < 0 && aq_fish[f].x_q8 < -6 * 256) {
                aq_fish[f].vx_q8 = (int16_t)(-aq_fish[f].vx_q8);
            }

            int fx = aq_fish[f].x_q8 >> 8;
            int bob = (SINE_32[((s_tick >> 3) + aq_fish[f].phase) & 31u] >= 11u) ? 1 :
                      (SINE_32[((s_tick >> 3) + aq_fish[f].phase) & 31u] <= 4u)  ? -1 : 0;
            int fy = (int)aq_fish[f].base_y + bob;
            if (fy < 1) fy = 1;
            if (fy > 6) fy = 6;

            int dir = (aq_fish[f].vx_q8 >= 0) ? 1 : -1;
            bool wag = (((s_tick >> 2) + (uint32_t)f) & 1u) != 0;

            if (aq_fish[f].big) {
                // 5x3 big fish: nose at +2*dir, body at 0/+1*dir, peduncle at -1*dir, wagging tail at -2*dir
                fb_set(fb, fx + 2 * dir, fy);
                for (int dy = -1; dy <= 1; dy++) {
                    fb_set(fb, fx + 1 * dir, fy + dy);
                    fb_set(fb, fx,           fy + dy);
                }
                fb_set(fb, fx - 1 * dir, fy);
                if (wag) {
                    fb_set(fb, fx - 2 * dir, fy - 1);
                    fb_set(fb, fx - 2 * dir, fy + 1);
                } else {
                    fb_set(fb, fx - 2 * dir, fy);
                }
            } else {
                // 3x3 minnow: nose at +1*dir, body at 0, wagging tail at -1*dir
                fb_set(fb, fx + 1 * dir, fy);
                fb_set(fb, fx, fy - 1);
                fb_set(fb, fx, fy);
                fb_set(fb, fx, fy + 1);
                if (wag) {
                    fb_set(fb, fx - 1 * dir, fy - 1);
                    fb_set(fb, fx - 1 * dir, fy + 1);
                } else {
                    fb_set(fb, fx - 1 * dir, fy);
                }
            }
        }
    } break;
    case SHOW_MOON: {
        s_next_ms = now_ms + 75u;
        max7219_set_intensity(4);
        /* Gentle twinkling stars in left (0..13) and right (26..39) wings */
        static const uint8_t SX[10] = {1, 4, 7, 10, 12, 27, 30, 33, 36, 38};
        static const uint8_t SY[10] = {1, 5, 2, 6, 3, 2, 6, 1, 4, 6};
        for (int i = 0; i < 10; i++) {
            uint8_t ph = (uint8_t)((s_tick + (uint16_t)i * 7u) & 31u);
            if (ph < 22u) fb_set(fb, SX[i], SY[i]);
        }
        /* Full lunar cycle timelapse (256 phases -> ~19.2 s per full synodic cycle) */
        uint8_t phase = (uint8_t)(s_tick & 0xFFu);
        moon_draw_disc(phase, 16, (moon_put_fn)fb_set_cb, fb);
        /* Subtle rim cue at New Moon so the disc position stays readable */
        if (phase < 10u || phase > 246u) {
            fb_set(fb, 18, 0); fb_set(fb, 21, 0);
            fb_set(fb, 18, 7); fb_set(fb, 21, 7);
        }
    } break;
    default: {
        s_next_ms = now_ms + 40u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
        for (int i = 0; i < 20; i++) fb_set(fb, (int)(next_rng() % W), (int)(next_rng() % H));
    } break;
    }

    max7219_flush(fb);
}
```

## `src/mini_games.h`

```h
#ifndef MINI_GAMES_H
#define MINI_GAMES_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    GAME_SNAKE = 0,
    GAME_JUMP,
    GAME_PONG,
    GAME_BREAKOUT,
    GAME_SPACE,
    GAME_DINO,
    GAME_COUNT
} game_id_t;

typedef enum {
    GB_NONE = 0,
    GB_UP,
    GB_DOWN,
    GB_LEFT,
    GB_RIGHT,
    GB_OK,
    GB_BACK
} game_btn_t;

void mini_games_start(game_id_t id, uint32_t seed);

// Returns false if user pressed BACK (exit game), true otherwise.
// Sets *new_score > 0 when a score event occurs (e.g. food eaten).
bool mini_games_step(game_btn_t btn, bool down_held, uint32_t now_ms,
                     uint16_t *out_score, bool *eat_chirp);

// Advances the active game using an onboard AI controller (for ambient shows).
// Auto-restarts silently on game over; does not emit audio or save high scores.
void mini_games_ai_step(uint32_t now_ms);

#endif // MINI_GAMES_H
```

## `src/mini_games.c`

```c
// ============================================================================
// mini_games.c — 6 playable 40x8 arcade games + AI auto-play demo driver
// ============================================================================
// Games: SNAKE, JUMP, PONG, BREAKOUT, SPACE IMPACT, DINO RUN.
// Uses fixed-size static state, xorshift32 PRNG, and zero heap allocation.
// ============================================================================

#include "mini_games.h"
#include "config.h"
#include "max7219.h"
#include <stdio.h>
#include <string.h>

#define ARENA_W 40
#define ARENA_H 8
#define SNAKE_MAX 64

static uint32_t g_rng = 0x12345678u;
// Advance xorshift32 PRNG and return a pseudo-random 32-bit value.
static uint32_t rng_next(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

// Safely set pixel (x, y) inside the 40x8 game framebuffer.
static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < ARENA_W && y >= 0 && y < ARENA_H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static game_id_t g_game = GAME_SNAKE;
static bool g_game_over = false;
static bool g_tick_init = false;
static uint16_t g_score = 0;
static uint32_t g_next_tick_ms = 0;
static uint32_t g_ai_p_ms = 0;
static uint32_t g_ai_s_ms = 0;

// Snake state
static int8_t sn_x[SNAKE_MAX], sn_y[SNAKE_MAX];
static uint8_t sn_len;
static int8_t sn_dx, sn_dy;
static int8_t sn_last_dx, sn_last_dy;
static int8_t food_x, food_y;

// Jump state
static int8_t jmp_y, jmp_vy;
static int8_t obs_x, obs_h;

// Pong state
static int8_t p1_y, p2_y;
static int8_t ball_x, ball_y, ball_dx, ball_dy;

// 5-zone impact flash state
static uint8_t  g_mod_flash[MAX7219_NUM_MODULES];
static uint32_t g_flash_decay_ms = 0;
// Trigger a brief per-module hardware intensity flash at horizontal coordinate x.
static void flash_trigger(int x, uint8_t level) {
    int m = x / 8;
    if (m >= 0 && m < MAX7219_NUM_MODULES && level > g_mod_flash[m]) {
        g_mod_flash[m] = level;
    }
}
// Decay active per-module impact flashes back toward base brightness base_b.
static void flash_tick(uint32_t now_ms, uint8_t base_b) {
    if ((int32_t)(now_ms - g_flash_decay_ms) >= 0) {
        g_flash_decay_ms = now_ms + 16u;
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            if (g_mod_flash[m] > base_b) g_mod_flash[m]--;
            else g_mod_flash[m] = base_b;
        }
        max7219_set_module_intensities(g_mod_flash);
    }
}

// Breakout state (40x8, Q8 sub-pixel ball, 4 stages)
static int32_t brk_bx_q8, brk_by_q8, brk_dx_q8, brk_dy_q8;
static int8_t  brk_py;
static uint8_t brk_bricks[15];
static uint8_t brk_stage;
static uint8_t brk_charge_cnt;
static bool    brk_blaster_armed;
static int8_t  brk_bolt_x, brk_bolt_y;

static void brk_load_stage(uint8_t stg) {
    memset(brk_bricks, 0, sizeof(brk_bricks));
    uint8_t s = stg & 3u;
    for (int i = 0; i < 15; i++) {
        if (s == 0) brk_bricks[i] = (i % 2 == 0) ? 0xFFu : 0x00u;           // Wall
        else if (s == 1) brk_bricks[i] = (i & 1) ? 0xAAu : 0x55u;          // Checker
        else if (s == 2) brk_bricks[i] = (i < 8) ? (uint8_t)(0xFFu >> i) : 0x3Cu; // Chevron
        else brk_bricks[i] = (i == 0 || i == 1 || i == 6 || i == 7 || i == 12 || i == 13) ? 0xFFu : 0x00u;
    }
}

// Space Impact state (40x8)
static int8_t  sp_ship_y;
static int8_t  sp_bolt_x[4], sp_bolt_y[4];
static int32_t sp_en_x_q8[6];
static int8_t  sp_en_y[6];
static uint8_t sp_en_type[6]; // 0=dead, 1=drone, 2=cruiser, 3=gate
static uint32_t sp_spawn_ms;

// Dino Run state (40x8)
static int32_t dino_y_q8, dino_vy_q8;
static bool    dino_duck;
static int32_t dino_ox_q8[3];
static uint8_t dino_otype[3]; // 0=dead, 1=small, 2=tall, 3=ptero_hi, 4=ptero_lo
static uint32_t dino_spawn_ms;
static uint16_t dino_last_100;

static void spawn_food(void) {
    for (int tries = 0; tries < 50; tries++) {
        int8_t fx = (int8_t)(rng_next() % ARENA_W);
        int8_t fy = (int8_t)(rng_next() % ARENA_H);
        bool hit = false;
        for (uint8_t i = 0; i < sn_len; i++) {
            if (sn_x[i] == fx && sn_y[i] == fy) { hit = true; break; }
        }
        if (!hit) { food_x = fx; food_y = fy; return; }
    }
}

// Initialize and reset game state for the requested game_id_t.
void mini_games_start(game_id_t id, uint32_t seed) {
    g_game = id;
    g_rng = seed ? seed : 0xA5A55A5Au;
    g_game_over = false;
    g_tick_init = false;
    g_score = 0;
    g_next_tick_ms = 0;

    if (id == GAME_SNAKE) {
        sn_len = 4;
        for (uint8_t i = 0; i < sn_len; i++) {
            sn_x[i] = (int8_t)(12 - i);
            sn_y[i] = 4;
        }
        sn_dx = 1; sn_dy = 0;
        sn_last_dx = 1; sn_last_dy = 0;
        spawn_food();
    } else if (id == GAME_JUMP) {
        jmp_y = 6; jmp_vy = 0;
        obs_x = 39; obs_h = 2;
    } else if (id == GAME_BREAKOUT) {
        brk_py = 3;
        brk_bx_q8 = 8 * 256; brk_by_q8 = 4 * 256;
        brk_dx_q8 = 110; brk_dy_q8 = 70;
        brk_stage = 0; brk_charge_cnt = 0; brk_blaster_armed = false; brk_bolt_x = -1;
        brk_load_stage(0);
        memset(g_mod_flash, 6, sizeof(g_mod_flash));
    } else if (id == GAME_SPACE) {
        sp_ship_y = 4;
        for (int i = 0; i < 4; i++) sp_bolt_x[i] = -1;
        for (int i = 0; i < 6; i++) sp_en_type[i] = 0;
        sp_spawn_ms = 0;
        memset(g_mod_flash, 5, sizeof(g_mod_flash));
    } else if (id == GAME_DINO) {
        dino_y_q8 = 6 * 256; dino_vy_q8 = 0; dino_duck = false;
        for (int i = 0; i < 3; i++) dino_otype[i] = 0;
        dino_spawn_ms = 0; dino_last_100 = 0;
        memset(g_mod_flash, 5, sizeof(g_mod_flash));
    } else {
        p1_y = 3; p2_y = 3;
        ball_x = 20; ball_y = 4;
        ball_dx = 1; ball_dy = 1;
    }
}

// Advance the active game by one frame; returns false on game over.
bool mini_games_step(game_btn_t btn, bool down_held, uint32_t now_ms,
                     uint16_t *out_score, bool *eat_chirp) {
    *eat_chirp = false;
    if (btn == GB_BACK) { *out_score = g_score; return false; }

    if (g_game_over) {
        char buf[16];
        snprintf(buf, sizeof(buf), "SC:%03u", g_score);
        max7219_draw_text(buf);
        if (btn == GB_OK) {
            mini_games_start(g_game, now_ms ^ 0x55AAu);
        }
        *out_score = g_score;
        return true;
    }

    // Immediate input handling (guard against 180-deg reversal between ticks)
    if (g_game == GAME_SNAKE) {
        if (btn == GB_UP && sn_last_dy != 1)         { sn_dx = 0;  sn_dy = -1; }
        else if (btn == GB_DOWN && sn_last_dy != -1) { sn_dx = 0;  sn_dy = 1;  }
        else if (btn == GB_LEFT && sn_last_dx != 1)  { sn_dx = -1; sn_dy = 0;  }
        else if (btn == GB_RIGHT && sn_last_dx != -1){ sn_dx = 1;  sn_dy = 0;  }
    } else if (g_game == GAME_JUMP) {
        if ((btn == GB_UP || btn == GB_OK) && jmp_y == 6) {
            jmp_vy = -2;
        }
    } else if (g_game == GAME_PONG) {
        if (btn == GB_UP && p1_y > 0) p1_y--;
        else if (btn == GB_DOWN && p1_y < 5) p1_y++;
    } else if (g_game == GAME_BREAKOUT) {
        if (btn == GB_UP && brk_py > 0) brk_py--;
        else if (btn == GB_DOWN && brk_py < 5) brk_py++;
        else if (btn == GB_OK && brk_blaster_armed && brk_bolt_x < 0) {
            brk_blaster_armed = false;
            brk_bolt_x = 2; brk_bolt_y = (int8_t)(brk_py + 1);
            flash_trigger(1, 12);
        }
    } else if (g_game == GAME_SPACE) {
        if (btn == GB_UP && sp_ship_y > 1) sp_ship_y--;
        else if (btn == GB_DOWN && sp_ship_y < 6) sp_ship_y++;
        else if (btn == GB_OK) {
            for (int i = 0; i < 4; i++) {
                if (sp_bolt_x[i] < 0) {
                    sp_bolt_x[i] = 3; sp_bolt_y[i] = sp_ship_y;
                    flash_trigger(0, 10);
                    break;
                }
            }
        }
    } else if (g_game == GAME_DINO) {
        dino_duck = down_held;
        if ((btn == GB_UP || btn == GB_OK) && dino_y_q8 >= 6 * 256) {
            dino_vy_q8 = -310;
        } else if (btn == GB_DOWN && dino_y_q8 < 6 * 256) {
            dino_vy_q8 += 180; // fast drop
        }
    }

    if (!g_tick_init) {
        g_tick_init = true;
        g_next_tick_ms = now_ms;
        g_flash_decay_ms = now_ms;
        sp_spawn_ms = now_ms;
        dino_spawn_ms = now_ms;
        g_ai_p_ms = now_ms;
        g_ai_s_ms = now_ms;
    }

    if ((int32_t)(now_ms - g_next_tick_ms) < 0) {
        *out_score = g_score;
        return true;
    }

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    if (g_game == GAME_SNAKE) {
        uint32_t spd = (g_score < 20) ? (150u - (uint32_t)g_score * 3u) : 90u;
        g_next_tick_ms = now_ms + spd;

        int8_t nx = (int8_t)((sn_x[0] + sn_dx + ARENA_W) % ARENA_W);
        int8_t ny = (int8_t)((sn_y[0] + sn_dy + ARENA_H) % ARENA_H);
        sn_last_dx = sn_dx;
        sn_last_dy = sn_dy;

        for (uint8_t i = 0; i < sn_len; i++) {
            if (sn_x[i] == nx && sn_y[i] == ny) {
                g_game_over = true;
                *out_score = g_score;
                return true;
            }
        }

        bool ate = (nx == food_x && ny == food_y);
        if (ate && sn_len < SNAKE_MAX) sn_len++;
        for (int i = (int)sn_len - 1; i > 0; i--) {
            sn_x[i] = sn_x[i - 1];
            sn_y[i] = sn_y[i - 1];
        }
        sn_x[0] = nx; sn_y[0] = ny;

        if (ate) {
            g_score++;
            *eat_chirp = true;
            spawn_food();
        }

        for (uint8_t i = 0; i < sn_len; i++) fb_set(fb, sn_x[i], sn_y[i]);
        if ((now_ms / 150u) & 1u) fb_set(fb, food_x, food_y);
    } else if (g_game == GAME_JUMP) {
        g_next_tick_ms = now_ms + 75u;

        jmp_y += jmp_vy;
        if (jmp_y < 6) jmp_vy++;
        if (jmp_y >= 6) { jmp_y = 6; jmp_vy = 0; }

        if (--obs_x < 0) {
            obs_x = 39;
            obs_h = (int8_t)(1 + (rng_next() % 3));
            g_score++;
            *eat_chirp = true;
        }

        if (obs_x == 5 && jmp_y > (7 - obs_h)) {
            g_game_over = true;
            *out_score = g_score;
            return true;
        }

        for (int x = 0; x < ARENA_W; x++) fb_set(fb, x, 7);
        fb_set(fb, 5, jmp_y);
        fb_set(fb, 5, jmp_y - 1);
        for (int h = 0; h < obs_h; h++) fb_set(fb, obs_x, 6 - h);
    } else if (g_game == GAME_BREAKOUT) {
        g_next_tick_ms = now_ms + 8u; // 120 Hz Q8 physics
        flash_tick(now_ms, 6);
        brk_bx_q8 += brk_dx_q8;
        brk_by_q8 += brk_dy_q8;
        int bx = (int)(brk_bx_q8 >> 8);
        int by = (int)(brk_by_q8 >> 8);
        if (by <= 0) { brk_by_q8 = 0; brk_dy_q8 = (brk_dy_q8 < 0) ? -brk_dy_q8 : brk_dy_q8; }
        if (by >= 7) { brk_by_q8 = 7 * 256; brk_dy_q8 = (brk_dy_q8 > 0) ? -brk_dy_q8 : brk_dy_q8; }
        if (bx >= 39) { brk_bx_q8 = 39 * 256; brk_dx_q8 = -brk_dx_q8; }

        if (bx <= 1) {
            if (by >= brk_py && by <= brk_py + 2) {
                brk_bx_q8 = 2 * 256;
                brk_dx_q8 = (brk_dx_q8 < 0) ? -brk_dx_q8 : brk_dx_q8;
                if (by == brk_py) brk_dy_q8 = -180;
                else if (by == brk_py + 2) brk_dy_q8 = 180;
                else brk_dy_q8 = (brk_dy_q8 >= 0) ? 70 : -70;
                flash_trigger(1, 12);
            } else if (bx < 0) {
                g_game_over = true; *out_score = g_score; return true;
            }
        }
        if (bx >= 24 && bx <= 38 && by >= 0 && by < 8) {
            int bi = bx - 24;
            if (brk_bricks[bi] & (1u << by)) {
                brk_bricks[bi] &= (uint8_t)~(1u << by);
                brk_dx_q8 = -brk_dx_q8;
                g_score++; *eat_chirp = true;
                flash_trigger(bx, 15);
                if (++brk_charge_cnt >= 5) { brk_charge_cnt = 0; brk_blaster_armed = true; }
            }
        }
        if (brk_bolt_x >= 0) {
            brk_bolt_x += 1;
            if (brk_bolt_x >= 24 && brk_bolt_x <= 38) {
                int bi = brk_bolt_x - 24;
                if (brk_bricks[bi] & (1u << brk_bolt_y)) {
                    brk_bricks[bi] &= (uint8_t)~(1u << brk_bolt_y);
                    brk_bolt_x = -1;
                    g_score++; *eat_chirp = true;
                    flash_trigger(24 + bi, 15);
                }
            }
            if (brk_bolt_x > 39) brk_bolt_x = -1;
        }
        bool any = false;
        for (int i = 0; i < 15; i++) if (brk_bricks[i]) { any = true; break; }
        if (!any) { brk_stage++; brk_load_stage(brk_stage); brk_bx_q8 = 8 * 256; brk_dx_q8 = 120 + brk_stage * 10; }
        for (int r = 0; r < 3; r++) {
            if (r == 1 && brk_blaster_armed && ((now_ms / 83u) & 1u)) continue;
            fb_set(fb, 1, brk_py + r);
        }
        for (int i = 0; i < 15; i++) {
            for (int y = 0; y < 8; y++) if (brk_bricks[i] & (1u << y)) fb_set(fb, 24 + i, y);
        }
        if (brk_bolt_x >= 0) fb_set(fb, brk_bolt_x, brk_bolt_y);
        fb_set(fb, bx, by);
    } else if (g_game == GAME_SPACE) {
        g_next_tick_ms = now_ms + 8u;
        flash_tick(now_ms, 5);
        if ((int32_t)(now_ms - sp_spawn_ms) >= 0) {
            sp_spawn_ms = now_ms + (g_score < 30 ? (900u - g_score * 15u) : 450u);
            for (int i = 0; i < 6; i++) {
                if (sp_en_type[i] == 0) {
                    sp_en_type[i] = (uint8_t)(1 + (rng_next() % 3));
                    sp_en_x_q8[i] = 39 * 256;
                    sp_en_y[i] = (int8_t)(1 + (rng_next() % 6));
                    break;
                }
            }
        }
        for (int i = 0; i < 4; i++) {
            if (sp_bolt_x[i] >= 0) {
                sp_bolt_x[i] += 2;
                if (sp_bolt_x[i] > 39) sp_bolt_x[i] = -1;
            }
        }
        int32_t espd = 45 + (int32_t)(g_score > 40 ? 40 : g_score);
        for (int i = 0; i < 6; i++) {
            if (!sp_en_type[i]) continue;
            sp_en_x_q8[i] -= espd;
            int ex = (int)(sp_en_x_q8[i] >> 8);
            int ey = sp_en_y[i];
            if (ex < 0) { sp_en_type[i] = 0; continue; }
            for (int b = 0; b < 4; b++) {
                if (sp_bolt_x[b] >= 0 && sp_bolt_x[b] >= ex - 1 && sp_bolt_x[b] <= ex + 1 &&
                    sp_bolt_y[b] >= ey - 1 && sp_bolt_y[b] <= ey + 1) {
                    sp_bolt_x[b] = -1; sp_en_type[i] = 0;
                    g_score += 2; *eat_chirp = true;
                    flash_trigger(ex, 15);
                    break;
                }
            }
            if (!sp_en_type[i]) continue;
            if (ex <= 2 && ey >= sp_ship_y - 1 && ey <= sp_ship_y + 1) {
                g_game_over = true; *out_score = g_score; return true;
            }
            if (sp_en_type[i] == 1) fb_set(fb, ex, ey);
            else if (sp_en_type[i] == 2) { fb_set(fb, ex, ey); fb_set(fb, ex + 1, ey); fb_set(fb, ex, ey + 1); fb_set(fb, ex + 1, ey + 1); }
            else { fb_set(fb, ex, ey - 1); fb_set(fb, ex, ey); fb_set(fb, ex, ey + 1); }
        }
        fb_set(fb, 1, sp_ship_y - 1); fb_set(fb, 1, sp_ship_y + 1); fb_set(fb, 2, sp_ship_y);
        for (int i = 0; i < 4; i++) if (sp_bolt_x[i] >= 0) fb_set(fb, sp_bolt_x[i], sp_bolt_y[i]);
    } else if (g_game == GAME_DINO) {
        g_next_tick_ms = now_ms + 8u;
        flash_tick(now_ms, 5);
        dino_y_q8 += dino_vy_q8;
        if (dino_y_q8 < 6 * 256) dino_vy_q8 += 16;
        else { dino_y_q8 = 6 * 256; dino_vy_q8 = 0; }
        int dy = (int)(dino_y_q8 >> 8);
        if ((int32_t)(now_ms - dino_spawn_ms) >= 0) {
            dino_spawn_ms = now_ms + 850u + (rng_next() % 650u);
            for (int i = 0; i < 3; i++) {
                if (!dino_otype[i]) {
                    uint8_t mx = (g_score >= 25) ? 4u : 2u;
                    dino_otype[i] = (uint8_t)(1 + (rng_next() % mx));
                    dino_ox_q8[i] = 39 * 256;
                    break;
                }
            }
        }
        int32_t dspd = 70 + (int32_t)(g_score > 60 ? 60 : g_score);
        for (int i = 0; i < 3; i++) {
            if (!dino_otype[i]) continue;
            dino_ox_q8[i] -= dspd;
            int ox = (int)(dino_ox_q8[i] >> 8);
            if (ox < -2) {
                dino_otype[i] = 0; g_score++;
                if (g_score / 100u > dino_last_100) {
                    dino_last_100 = (uint16_t)(g_score / 100u);
                    *eat_chirp = true;
                    for (int m = 0; m < MAX7219_NUM_MODULES; m++) g_mod_flash[m] = 14;
                }
                continue;
            }
            if (dino_otype[i] == 1) { fb_set(fb, ox, 6); fb_set(fb, ox, 5); if (ox >= 4 && ox <= 6 && dy >= 5) { g_game_over = true; *out_score = g_score; return true; } }
            else if (dino_otype[i] == 2) { for (int r = 4; r <= 6; r++) { fb_set(fb, ox, r); fb_set(fb, ox + 1, r); } if (ox >= 3 && ox <= 6 && dy >= 4) { g_game_over = true; *out_score = g_score; return true; } }
            else {
                int py = (dino_otype[i] == 3) ? 3 : 5;
                int f = ((now_ms / 140u) & 1u);
                fb_set(fb, ox, py); fb_set(fb, ox + 1, py + f); fb_set(fb, ox + 2, py);
                if (ox >= 2 && ox <= 6) {
                    if (dino_otype[i] == 3 && !dino_duck) { g_game_over = true; *out_score = g_score; return true; }
                    if (dino_otype[i] == 4 && dy >= 4) { g_game_over = true; *out_score = g_score; return true; }
                }
            }
        }
        int scroll = (int)(now_ms / 35u);
        for (int x = 0; x < ARENA_W; x++) if (((x + scroll) & 3) != 0) fb_set(fb, x, 7);
        if (dino_duck && dy == 6) {
            fb_set(fb, 4, 5); fb_set(fb, 5, 5); fb_set(fb, 6, 5); fb_set(fb, 7, 5);
            fb_set(fb, 4, 6); fb_set(fb, 6, 6);
        } else {
            fb_set(fb, 5, dy - 3); fb_set(fb, 6, dy - 3);
            fb_set(fb, 4, dy - 2); fb_set(fb, 5, dy - 2);
            fb_set(fb, 4, dy - 1); fb_set(fb, 5, dy - 1);
            int leg = ((now_ms / 90u) & 1u);
            fb_set(fb, 4 + leg, dy);
        }
    } else {
        g_next_tick_ms = now_ms + 70u;

        ball_x += ball_dx;
        ball_y += ball_dy;
        if (ball_y <= 0) { ball_y = 0; ball_dy = 1; }
        if (ball_y >= 7) { ball_y = 7; ball_dy = -1; }

        // Simple AI for right paddle
        if (ball_y > p2_y + 1 && p2_y < 5) p2_y++;
        else if (ball_y < p2_y + 1 && p2_y > 0) p2_y--;

        if (ball_x <= 2) {
            if (ball_y >= p1_y && ball_y <= p1_y + 2) {
                ball_dx = 1;
                g_score++;
                *eat_chirp = true;
            } else {
                g_game_over = true;
                *out_score = g_score;
                return true;
            }
        } else if (ball_x >= 37) {
            if (ball_y >= p2_y && ball_y <= p2_y + 2) {
                ball_dx = -1;
            } else {
                ball_x = 20; ball_y = 4; ball_dx = -1;
                g_score += 3;
                *eat_chirp = true;
            }
        }

        for (int i = 0; i < 3; i++) {
            fb_set(fb, 1, p1_y + i);
            fb_set(fb, 38, p2_y + i);
        }
        fb_set(fb, ball_x, ball_y);
    }

    max7219_flush(fb);
    *out_score = g_score;
    return true;
}

static uint32_t g_ai_restart_ms = 0;

static bool snake_ai_safe(int8_t dx, int8_t dy) {
    // Reject 180-deg reversal
    if (dx == -sn_last_dx && dy == -sn_last_dy) return false;
    int8_t nx = (int8_t)((sn_x[0] + dx + ARENA_W) % ARENA_W);
    int8_t ny = (int8_t)((sn_y[0] + dy + ARENA_H) % ARENA_H);
    for (uint8_t i = 0; i < sn_len; i++) {
        if (sn_x[i] == nx && sn_y[i] == ny) return false;
    }
    return true;
}

// Drive one frame of the active game with an autonomous AI player (ambient shows).
void mini_games_ai_step(uint32_t now_ms) {
    if (g_game_over) {
        if (g_ai_restart_ms == 0) {
            g_ai_restart_ms = now_ms + 800u;
        } else if ((int32_t)(now_ms - g_ai_restart_ms) >= 0) {
            g_ai_restart_ms = 0;
            mini_games_start(g_game, now_ms ^ 0xA53Cu);
        }
        return;
    }
    g_ai_restart_ms = 0;

    game_btn_t btn = GB_NONE;
    bool down_held = false;

    if (g_game == GAME_SNAKE) {
        static const int8_t DIRS[4][2] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
        static const game_btn_t DBTN[4] = {GB_UP, GB_DOWN, GB_LEFT, GB_RIGHT};
        int best_dist = 9999;
        int best_i = -1;
        for (int i = 0; i < 4; i++) {
            if (!snake_ai_safe(DIRS[i][0], DIRS[i][1])) continue;
            int nx = (sn_x[0] + DIRS[i][0] + ARENA_W) % ARENA_W;
            int ny = (sn_y[0] + DIRS[i][1] + ARENA_H) % ARENA_H;
            int dx = nx - food_x; if (dx < 0) dx = -dx;
            int dy = ny - food_y; if (dy < 0) dy = -dy;
            if (dx > ARENA_W / 2) dx = ARENA_W - dx;
            if (dy > ARENA_H / 2) dy = ARENA_H - dy;
            int dist = dx + dy;
            if (dist < best_dist) { best_dist = dist; best_i = i; }
        }
        if (best_i >= 0) btn = DBTN[best_i];
    } else if (g_game == GAME_JUMP) {
        if (obs_x >= 7 && obs_x <= 9 && jmp_y == 6) {
            btn = GB_UP;
        }
    } else if (g_game == GAME_PONG) {
        if (!g_tick_init) g_ai_p_ms = now_ms;
        if ((int32_t)(now_ms - g_ai_p_ms) >= 0) {
            g_ai_p_ms = now_ms + 45u;
            int target = ball_y - 1;
            if (target < 0) target = 0;
            if (target > 5) target = 5;
            if (p1_y < target) btn = GB_DOWN;
            else if (p1_y > target) btn = GB_UP;
        }
    } else if (g_game == GAME_SPACE) {
        if (!g_tick_init) g_ai_s_ms = now_ms;
        int best_x = 999, tgt_y = sp_ship_y;
        for (int i = 0; i < 6; i++) {
            if (!sp_en_type[i]) continue;
            int ex = (int)(sp_en_x_q8[i] >> 8);
            if (ex >= 0 && ex < best_x) { best_x = ex; tgt_y = sp_en_y[i]; }
        }
        if ((int32_t)(now_ms - g_ai_s_ms) >= 0) {
            g_ai_s_ms = now_ms + 55u;
            if (best_x < 999) {
                if (sp_ship_y < tgt_y) btn = GB_DOWN;
                else if (sp_ship_y > tgt_y) btn = GB_UP;
                else btn = GB_OK;
            }
        }
    } else if (g_game == GAME_DINO) {
        for (int i = 0; i < 3; i++) {
            if (!dino_otype[i]) continue;
            int ox = (int)(dino_ox_q8[i] >> 8);
            if (ox >= 6 && ox <= 13) {
                if (dino_otype[i] == 3) {
                    down_held = true;
                    btn = GB_DOWN;
                } else if (dino_y_q8 >= 6 * 256) {
                    btn = GB_UP;
                }
                break;
            }
        }
    }

    uint16_t dummy_sc = 0;
    bool dummy_eat = false;
    (void)mini_games_step(btn, down_held, now_ms, &dummy_sc, &dummy_eat);
}
```

## `src/hw_selftest.h`

```h
#ifndef HW_SELFTEST_H
#define HW_SELFTEST_H

#include <stdbool.h>

typedef struct {
    bool rtc_ok;
    bool rtc_osf;
    bool eeprom_ok;
    bool usb_present;
    bool strap_eng;
    bool keys_idle_ok;
    bool keys_all_pressed;
} hw_selftest_report_t;

// Runs the interactive factory self-test on the 40x8 display + keypad + buzzer.
// Designed to be called standalone or from Settings -> Hardware Test in Phase 2.
hw_selftest_report_t hw_selftest_run(void);

#endif // HW_SELFTEST_H
```

## `src/hw_selftest.c`

```c
// ============================================================================
// hw_selftest.c — Interactive factory/engineering hardware self-test suite
// ============================================================================
// Triggered by grounding GP20 at boot, selecting SETTINGS -> HARDWARE TEST,
// or sending TEST over USB serial.
// Interactive checks with user confirmation:
//   1. Guided 6-key ADC keypad test + idle check
//   2. All-320-pixel LED & brightness test + user confirmation
//   3. Buzzer random beep-count quiz (2..5 beeps)
//   4. DS3231 RTC date/time/temp/OSF display + user confirmation
//   5. AT24C32 EEPROM non-destructive R/W + 1 Hz SQW edge check
//   6. Interactive USB plug-out & plug-in detection test
// ============================================================================

#include "hw_selftest.h"
#include "config.h"
#include "ds3231.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "power_mgr.h"
#include <stdio.h>
#include <string.h>
#include "hardware/i2c.h"
#include "hardware/watchdog.h"
#include "pico/stdlib.h"

#define SELFTEST_EEPROM_ADDR 0x0FF0u

#define NOM_K1_MENU   27
#define NOM_K1_AUTO   558
#define NOM_K1_DOWN   1300
#define NOM_K2_POWER  25
#define NOM_K2_UP     558
#define NOM_K2_INPUT  1285

typedef enum {
    ENG_NONE = 0,
    ENG_MENU,
    ENG_AUTO,
    ENG_DOWN,
    ENG_POWER,
    ENG_UP,
    ENG_INPUT
} eng_btn_t;

// Sleep while feeding the hardware watchdog so interactive prompts never reset.
static void sleep_wdt_ms(uint32_t ms) {
    while (ms > 0) {
        uint32_t step = (ms > 20u) ? 20u : ms;
        sleep_ms(step);
        watchdog_update();
        ms -= step;
    }
}

// Non-destructive 4-byte AT24C32 read/write/verify/restore test at 0x0FF0.
static bool eeprom_selftest(void) {
    uint8_t addr_buf[2] = {(uint8_t)(SELFTEST_EEPROM_ADDR >> 8),
                           (uint8_t)(SELFTEST_EEPROM_ADDR & 0xFFu)};
    uint8_t orig[4] = {0};

    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr_buf, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, orig, 4, false,
                            RTC_I2C_TIMEOUT_US) != 4) {
        return false;
    }

    uint8_t wr[6] = {addr_buf[0], addr_buf[1], 0xA5, 0x5A, 0x3C, 0xC3};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, wr, 6, false,
                             RTC_I2C_TIMEOUT_US) != 6) {
        return false;
    }
    sleep_wdt_ms(10);

    uint8_t rd[4] = {0};
    if (i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, addr_buf, 2, true,
                             RTC_I2C_TIMEOUT_US) != 2 ||
        i2c_read_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, rd, 4, false,
                            RTC_I2C_TIMEOUT_US) != 4) {
        return false;
    }
    bool match = (memcmp(&wr[2], rd, 4) == 0);

    uint8_t restore[6] = {addr_buf[0], addr_buf[1], orig[0], orig[1], orig[2], orig[3]};
    (void)i2c_write_timeout_us(RTC_I2C_PORT, AT24C32_I2C_ADDR, restore, 6, false,
                               RTC_I2C_TIMEOUT_US);
    sleep_wdt_ms(10);
    return match;
}

static void show_step(const char *label, uint32_t hold_ms) {
    max7219_draw_text(label);
    sleep_wdt_ms(hold_ms);
}

static void scroll_once(const char *msg, uint32_t step_ms) {
    int total = (int)strlen(msg) * 6;
    for (int x = 0; x < total; x++) {
        max7219_scroll_text_step(msg, x);
        sleep_wdt_ms(step_ms);
    }
}

// Debounced keypad edge detector for interactive self-test (called every ~10 ms).
static eng_btn_t eng_poll_btn_edge(uint16_t *out_raw) {
    static key1_id_t st1 = KEY1_IDLE, c1 = KEY1_IDLE;
    static key2_id_t st2 = KEY2_IDLE, c2 = KEY2_IDLE;
    static uint8_t cnt1 = 0, cnt2 = 0;

    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
    key1_id_t k1 = keypad_decode_key1(r1, st1);
    key2_id_t k2 = keypad_decode_key2(r2, st2);

    eng_btn_t pressed = ENG_NONE;
    if (k1 != st1) {
        if (k1 == c1 && ++cnt1 >= 3) {
            st1 = k1; cnt1 = 0;
            if (st1 == KEY1_MENU) pressed = ENG_MENU;
            else if (st1 == KEY1_AUTO) pressed = ENG_AUTO;
            else if (st1 == KEY1_DOWN) pressed = ENG_DOWN;
            if (pressed != ENG_NONE && out_raw) *out_raw = r1;
        } else if (k1 != c1) { c1 = k1; cnt1 = 1; }
    } else { cnt1 = 0; }

    if (k2 != st2) {
        if (k2 == c2 && ++cnt2 >= 3) {
            st2 = k2; cnt2 = 0;
            if (pressed == ENG_NONE) {
                if (st2 == KEY2_POWER) pressed = ENG_POWER;
                else if (st2 == KEY2_UP) pressed = ENG_UP;
                else if (st2 == KEY2_INPUT) pressed = ENG_INPUT;
                if (pressed != ENG_NONE && out_raw) *out_raw = r2;
            }
        } else if (k2 != c2) { c2 = k2; cnt2 = 1; }
    } else { cnt2 = 0; }

    return pressed;
}

// Wait until all keys are released so previous presses don't leak into next prompt.
static void eng_wait_release(void) {
    for (int i = 0; i < 100; i++) {
        uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
        uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
        (void)eng_poll_btn_edge(NULL);
        if (r1 >= ADC_THRESH_IDLE_MIN && r2 >= ADC_THRESH_IDLE_MIN) {
            sleep_wdt_ms(30);
            break;
        }
        sleep_wdt_ms(15);
    }
}

// Scroll or show prompt until any button is pressed or timeout_ms expires.
static eng_btn_t eng_prompt_wait(const char *msg, uint32_t timeout_ms, uint16_t *out_raw) {
    eng_wait_release();
    int len = (int)strlen(msg);
    bool scroll = (len * 6 > 40);
    int total = (len + 4) * 6;
    int px = 0;
    uint32_t last_scroll_ms = to_ms_since_boot(get_absolute_time());
    absolute_time_t deadline = make_timeout_time_ms(timeout_ms);

    if (!scroll) max7219_draw_text(msg);

    while (!time_reached(deadline)) {
        watchdog_update();
        if (scroll) {
            uint32_t now = to_ms_since_boot(get_absolute_time());
            if ((uint32_t)(now - last_scroll_ms) >= 42u) {
                last_scroll_ms = now;
                max7219_scroll_text_step(msg, px);
                px = (px + 1) % total;
            }
        }
        eng_btn_t b = eng_poll_btn_edge(out_raw);
        if (b != ENG_NONE) {
            power_mgr_buzzer_chirp(20);
            return b;
        }
        sleep_ms(10);
    }
    return ENG_NONE;
}

// Ask yes/no confirmation: INPUT = YES, MENU = NO, AUTO = replay.
static bool eng_ask_yn(const char *prompt, bool *out_replay) {
    if (out_replay) *out_replay = false;
    eng_btn_t b = eng_prompt_wait(prompt, 30000u, NULL);
    if (b == ENG_AUTO && out_replay) {
        *out_replay = true;
        return false;
    }
    return (b == ENG_INPUT);
}

// Run the full interactive engineering self-test sequence and return report.
hw_selftest_report_t hw_selftest_run(void) {
    hw_selftest_report_t rep = {0};
    char buf[36];

    printf("\n========================================\n");
    printf("  INTERACTIVE ENGINEERING SELF-TEST\n");
    printf("========================================\n");

    max7219_set_intensity(0x02);
    bool wd_reboot = watchdog_caused_reboot();
    show_step(wd_reboot ? "RST:WD" : "RST:PW", 900);
    printf("[INFO] Reset cause: %s\n", wd_reboot ? "WATCHDOG" : "POWER-ON/RESET");

    // 1. Guided Keypad ADC + Deviation test (proves all 6 buttons first)
    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
    rep.keys_idle_ok = (r1 >= ADC_THRESH_IDLE_MIN) && (r2 >= ADC_THRESH_IDLE_MIN);
    snprintf(buf, sizeof(buf), "I:%04u", r1);
    show_step(buf, 800);

    static const struct {
        eng_btn_t   expected;
        const char *prompt;
        int         nominal;
        char        tag;
    } KEY_STEPS[6] = {
        { ENG_MENU,  "PRS MENU",  NOM_K1_MENU,  'M' },
        { ENG_AUTO,  "PRS AUTO",  NOM_K1_AUTO,  'A' },
        { ENG_DOWN,  "PRS DOWN",  NOM_K1_DOWN,  'D' },
        { ENG_POWER, "PRS PWR",   NOM_K2_POWER, 'P' },
        { ENG_UP,    "PRS UP",    NOM_K2_UP,    'U' },
        { ENG_INPUT, "PRS INP",   NOM_K2_INPUT, 'I' },
    };

    uint8_t key_mask = 0;
    for (int i = 0; i < 6; i++) {
        uint16_t raw = 0;
        eng_btn_t got = eng_prompt_wait(KEY_STEPS[i].prompt, 10000u, &raw);
        if (got == KEY_STEPS[i].expected) {
            key_mask |= (uint8_t)(1u << i);
            int dev = (int)raw - KEY_STEPS[i].nominal;
            printf("  [PASS] KEY %c: raw=%u dev=%+d\n", KEY_STEPS[i].tag, raw, dev);
            snprintf(buf, sizeof(buf), "%c:%04u", KEY_STEPS[i].tag, raw);
            show_step(buf, 550);
            snprintf(buf, sizeof(buf), "DV:%+d", dev);
            show_step(buf, 550);
        } else {
            printf("  [FAIL] KEY %c: got=%d\n", KEY_STEPS[i].tag, (int)got);
            snprintf(buf, sizeof(buf), "%c ERR", KEY_STEPS[i].tag);
            show_step(buf, 700);
        }
    }
    rep.keys_all_pressed = (key_mask == 0x3Fu);
    show_step(rep.keys_all_pressed ? "KEY OK" : "KEY ER", 900);

    // 2. All-pixels lit & brightness sweep + user confirmation
    bool disp_ok = false;
    bool replay = true;
    while (replay) {
        replay = false;
        uint8_t all_on[MAX7219_NUM_MODULES][8];
        memset(all_on, 0xFF, sizeof(all_on));
        max7219_set_intensity(0x03);
        max7219_flush(all_on);
        sleep_wdt_ms(1400);

        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
            memset(fb[m], 0xFF, 8);
            max7219_flush(fb);
            sleep_wdt_ms(140);
        }
        static const uint8_t BRT_STEPS[] = {1, 6, 15, 2};
        for (unsigned i = 0; i < sizeof(BRT_STEPS); i++) {
            max7219_set_intensity(BRT_STEPS[i]);
            snprintf(buf, sizeof(buf), "BRT %02u", BRT_STEPS[i]);
            show_step(buf, 650);
        }
        max7219_set_intensity(0x02);
        disp_ok = eng_ask_yn("  ALL PIXELS OK? INP=Y MNU=N AUT=RE  ", &replay);
    }
    printf("[%s] Display all-pixels confirmation\n", disp_ok ? "PASS" : "FAIL");
    show_step(disp_ok ? "DSP OK" : "DSP ER", 800);

    // 3. Buzzer interactive beep-count quiz (2..5 beeps)
    bool buz_ok = false;
    replay = true;
    while (replay) {
        replay = false;
        uint8_t n_beeps = (uint8_t)(2u + (time_us_32() % 4u));
        show_step("LISTEN", 450);
        for (uint8_t b = 0; b < n_beeps; b++) {
            power_mgr_buzzer_chirp(70);
            sleep_wdt_ms(220);
        }

        uint8_t ans = 3;
        eng_wait_release();
        absolute_time_t dl = make_timeout_time_ms(20000u);
        while (!time_reached(dl)) {
            watchdog_update();
            snprintf(buf, sizeof(buf), "BEP:%u?", ans);
            max7219_draw_text(buf);
            eng_btn_t b = eng_poll_btn_edge(NULL);
            if (b == ENG_UP && ans < 6u) {
                ans++;
                power_mgr_buzzer_chirp(15);
            } else if (b == ENG_DOWN && ans > 0u) {
                ans--;
                power_mgr_buzzer_chirp(15);
            } else if (b == ENG_MENU) {
                replay = true;
                break;
            } else if (b == ENG_INPUT) {
                buz_ok = (ans == n_beeps);
                break;
            }
            sleep_ms(10);
        }
    }
    printf("[%s] Buzzer count quiz\n", buz_ok ? "PASS" : "FAIL");
    show_step(buz_ok ? "BUZ OK" : "BUZ ER", 900);

    // 4. DS3231 RTC live date, time, temp, OSF + user confirmation
    ds3231_state_t rtc = {0};
    rep.rtc_ok = ds3231_read_state(&rtc);
    rep.rtc_osf = rtc.osf;
    bool rtc_user_ok = false;
    if (rep.rtc_ok) {
        snprintf(buf, sizeof(buf), "%02u-%02u", rtc.date, rtc.month);
        show_step(buf, 1000);
        snprintf(buf, sizeof(buf), "20%02u", rtc.year);
        show_step(buf, 800);
        for (int t = 0; t < 2; t++) {
            (void)ds3231_read_state(&rtc);
            snprintf(buf, sizeof(buf), "%02u:%02u", rtc.hour, rtc.min);
            show_step(buf, 900);
        }
        int16_t q2 = rtc.temp_c_q2;
        bool neg = (q2 < 0);
        int16_t abs_q2 = neg ? (int16_t)(-q2) : q2;
        snprintf(buf, sizeof(buf), "T:%s%02d.%d", neg ? "-" : "", abs_q2 / 4, ((abs_q2 % 4) * 25 + 5) / 10);
        show_step(buf, 900);
        show_step(rtc.osf ? "OSF: 1" : "OSF: 0", 900);
        rtc_user_ok = eng_ask_yn("  RTC DATE/TIME OK? INP=Y MNU=N  ", NULL);
        printf("[%s] DS3231: 20%02u-%02u-%02u %02u:%02u:%02u | OSF=%u | user=%u\n",
               (rep.rtc_ok && rtc_user_ok) ? "PASS" : "FAIL",
               rtc.year, rtc.month, rtc.date, rtc.hour, rtc.min, rtc.sec,
               rtc.osf ? 1u : 0u, rtc_user_ok ? 1u : 0u);
    } else {
        printf("[FAIL] DS3231: No ACK\n");
        show_step("RTC ER", 1200);
    }

    // 5. AT24C32 EEPROM & 1 Hz SQW pulse check
    rep.eeprom_ok = eeprom_selftest();
    printf("[%s] AT24C32 EEPROM (0x57)\n", rep.eeprom_ok ? "PASS" : "FAIL");
    show_step(rep.eeprom_ok ? "EEP OK" : "EEP ER", 900);

    bool sqw0 = false, sqw1 = false;
    for (int i = 0; i < 130; i++) {
        if (power_mgr_rtc_sqw_level()) sqw1 = true;
        else sqw0 = true;
        if (sqw0 && sqw1) break;
        sleep_wdt_ms(10);
    }
    bool sqw_ok = (sqw0 && sqw1) || !power_mgr_usb_present();
    show_step((sqw0 && sqw1) ? "SQW OK" : (sqw1 ? "SQW: 1" : "SQW: 0"), 900);

    // 6. Interactive USB plug-out & plug-in test
    rep.usb_present = power_mgr_usb_present();
    rep.strap_eng = power_mgr_diag_strap_active();
    bool usb_test_ok = true;
    for (int phase = 0; phase < 2; phase++) {
        bool want_usb = (phase == 0) ? !rep.usb_present : rep.usb_present;
        const char *prompt = want_usb ? "  PLUG USB IN (MNU=SKIP)  "
                                      : "  UNPLUG USB (MNU=SKIP)  ";
        eng_wait_release();
        int len = (int)strlen(prompt);
        int total = (len + 4) * 6;
        int px = 0;
        uint32_t last_sc = to_ms_since_boot(get_absolute_time());
        absolute_time_t dl = make_timeout_time_ms(15000u);
        bool phase_ok = false;

        while (!time_reached(dl)) {
            watchdog_update();
            if (power_mgr_usb_present() == want_usb) {
                power_mgr_buzzer_chirp(50);
                phase_ok = true;
                break;
            }
            uint32_t now = to_ms_since_boot(get_absolute_time());
            if ((uint32_t)(now - last_sc) >= 40u) {
                last_sc = now;
                max7219_scroll_text_step(prompt, px);
                px = (px + 1) % total;
            }
            if (eng_poll_btn_edge(NULL) == ENG_MENU) {
                break;
            }
            sleep_ms(10);
        }
        if (!phase_ok) usb_test_ok = false;
        show_step(phase_ok ? (want_usb ? "USB IN" : "USB OF") : "USB SK", 700);
    }
    rep.usb_present = power_mgr_usb_present();

    // 7. Final Summary
    bool all_ok = rep.rtc_ok && !rep.rtc_osf && rtc_user_ok &&
                  rep.eeprom_ok && sqw_ok && rep.keys_idle_ok &&
                  rep.keys_all_pressed && disp_ok && buz_ok && usb_test_ok;

    if (all_ok) {
        power_mgr_buzzer_chirp(40);
        sleep_wdt_ms(40);
        power_mgr_buzzer_chirp(80);
        scroll_once("  ALL PASS - KEY DSP BUZ RTC EEP USB  ", 36);
        show_step("ALL OK", 1500);
    } else {
        power_mgr_buzzer_chirp(220);
        snprintf(buf, sizeof(buf), "FAIL:%s%s%s%s%s%s",
                 rep.keys_all_pressed ? "" : " KEY",
                 disp_ok ? "" : " DSP",
                 buz_ok ? "" : " BUZ",
                 (rep.rtc_ok && !rep.rtc_osf && rtc_user_ok) ? "" : " RTC",
                 rep.eeprom_ok ? "" : " EEP",
                 usb_test_ok ? "" : " USB");
        scroll_once(buf, 40);
        show_step("CHECK!", 1500);
    }

    printf("[SUMMARY] all_ok=%u | KEY=%u DSP=%u BUZ=%u RTC=%u EEP=%u USB=%u\n",
           all_ok ? 1u : 0u, rep.keys_all_pressed ? 1u : 0u, disp_ok ? 1u : 0u,
           buz_ok ? 1u : 0u, (rep.rtc_ok && !rep.rtc_osf && rtc_user_ok) ? 1u : 0u,
           rep.eeprom_ok ? 1u : 0u, usb_test_ok ? 1u : 0u);
    printf("========================================\n\n");
    return rep;
}
```
