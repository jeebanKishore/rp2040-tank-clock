# Code Bundle 2 - Display Driver, Core 1 UI, Games, Shows, Self-Test & Fonts (Phase 2.4)

## `src/max7219.h`

```c
#ifndef MAX7219_H
#define MAX7219_H

#include <stdint.h>
#include "config.h"

void max7219_init(uint8_t intensity);
void max7219_set_intensity(uint8_t intensity);
void max7219_set_shutdown(bool sleep);
void max7219_refresh_registers(uint8_t intensity, bool sleep);
void max7219_clear(void);
void max7219_flush(const uint8_t fb[MAX7219_NUM_MODULES][8]);
void max7219_show_module_indices(void);
void max7219_show_walking_pixel(uint8_t step);
void max7219_draw_text(const char *text);
void max7219_scroll_text_step(const char *text, int x_off);

#endif // MAX7219_H
```

## `src/max7219.c`

```c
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

    max7219_clear();
}

void max7219_set_intensity(uint8_t intensity) {
    write_all(REG_INTENSITY, intensity & 0x0F);
}

void max7219_set_shutdown(bool sleep) {
    write_all(REG_SHUTDOWN, sleep ? 0x00 : 0x01);
}

void max7219_refresh_registers(uint8_t intensity, bool sleep) {
    write_all(REG_DISPLAYTEST, 0x00);
    write_all(REG_DECODE_MODE, 0x00);
    write_all(REG_SCAN_LIMIT,  0x07);
    write_all(REG_INTENSITY,   intensity & 0x0F);
    write_all(REG_SHUTDOWN,    sleep ? 0x00 : 0x01);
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
    for (uint8_t row = 0; row < 8; row++) {
#if MAX7219_FLIP_Y
        uint8_t src_row = (uint8_t)(7u - row);
#else
        uint8_t src_row = row;
#endif
        cs_select();
        // Shift module N-1..0 so module 0 ends up closest to DIN after all shifts
        for (int mod = MAX7219_NUM_MODULES - 1; mod >= 0; mod--) {
            uint8_t row_bits = fb[mod][src_row];
#if MAX7219_MIRROR_X
            row_bits = bit_reverse8(row_bits);
#endif
            uint8_t pkt[2] = {(uint8_t)(REG_DIGIT0 + row), row_bits};
            spi_write_blocking(MAX7219_SPI_PORT, pkt, 2);
        }
        cs_deselect();
    }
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
```

## `src/ui_engine.h`

```c
#ifndef UI_ENGINE_H
#define UI_ENGINE_H

#include "shared_state.h"
#include "hardware/sync.h"

void ui_engine_run(shared_state_t *shared, spin_lock_t *lock);

#endif // UI_ENGINE_H
```

## `src/ui_engine.c`

```c
#include "ui_engine.h"
#include "ambient_shows.h"
#include "app_config.h"
#include "config.h"
#include "strings.h"
#include "font_5x7.h"
#include "font_bold7x8.h"
#include "hw_selftest.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "mini_games.h"
#include "pico/stdlib.h"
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
    VIEW_EDIT_CHIME,
    VIEW_EDIT_FMT,
    VIEW_EDIT_BRT,
    VIEW_EDIT_SND
} ui_screen_t;

// 4-frame AC sine wave (4x5, cols 0..3, rows 0..4)
static const uint8_t AC_WAVE_FRAMES[4][4] = {
    {0x04, 0x02, 0x04, 0x08},
    {0x02, 0x04, 0x08, 0x04},
    {0x04, 0x08, 0x04, 0x02},
    {0x08, 0x04, 0x02, 0x04},
};

// Static full-battery icon (4x5, cols 0..3, rows 0..4)
static const uint8_t BAT_FULL_ICON[4] = {0x1E, 0x1F, 0x1F, 0x1E};

// Sets a single pixel (col 0..7, row 0..7) in one 8x8 module framebuffer
static void set_px(uint8_t mod_fb[8], int col, int row) {
    if (col >= 0 && col < 8 && row >= 0 && row < 8) {
        mod_fb[row] |= (uint8_t)(0x80u >> col);
    }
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

static uint8_t compute_usb_brightness(const shared_state_t *state) {
    // Fixed brightness override from user settings (1..15)
    if (state->settings.brightness > 0) {
        return state->settings.brightness;
    }
    // AUTO mode: dim during configured night window, brighter during daytime
    bool is_night = (state->hour >= APP_NIGHT_START_HOUR) ||
                    (state->hour < APP_NIGHT_END_HOUR) ||
                    (state->hour == APP_NIGHT_END_HOUR && state->min < APP_NIGHT_END_MIN);
    return is_night ? APP_AUTO_BRT_NIGHT : APP_AUTO_BRT_DAY;
}

// Polls ADC0/ADC2 with 3-sample debounce, deadband hold, and hold-to-repeat on UP/DOWN/AUTO
static ui_btn_t poll_keypad(uint32_t now_ms, bool *is_repeat, bool *power_held) {
    static ui_btn_t stable = BTN_NONE, cand = BTN_NONE;
    static uint8_t cnt = 0;
    static uint32_t next_rep_ms = 0;

    *is_repeat = false;
    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);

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
            if (++cnt >= 3) {
                stable = raw_btn;
                cnt = 0;
                next_rep_ms = now_ms + APP_KEY_REPEAT_DELAY_MS;
                evt = stable;
            }
        } else {
            cand = raw_btn;
            cnt = 1;
        }
    } else {
        cnt = 0;
        if ((stable == BTN_UP || stable == BTN_DOWN || stable == BTN_AUTO) &&
            (int32_t)(now_ms - next_rep_ms) >= 0) {
            next_rep_ms = now_ms + ((stable == BTN_AUTO) ? APP_AUTO_REPEAT_RATE_MS : APP_KEY_REPEAT_RATE_MS);
            *is_repeat = true;
            evt = stable;
        }
    }
    *power_held = (stable == BTN_POWER);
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

// Sends a non-blocking audio cue in its own dedicated slot (never drops commands)
static void send_audio_cue(shared_state_t *shared, spin_lock_t *lock, audio_cue_t cue) {
    uint32_t irq = spin_lock_blocking(lock);
    shared->pending_cue = cue;
    spin_unlock(lock, irq);
}

// Handshakes exclusive ownership of I2C0/GP7/GP8 from Core 0 during hw_selftest_run()
static void run_selftest_with_yield(shared_state_t *shared, spin_lock_t *lock) {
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

    irq = spin_lock_blocking(lock);
    shared->core1_req_bus_yield = false;
    spin_unlock(lock, irq);
}

static void render_clock_screen(const shared_state_t *st,
                                const int8_t old_d[4], const int8_t new_d[4],
                                const uint8_t slide_step[4],
                                uint8_t wave_frame, uint32_t now_ms, bool blink_on) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    // Module [0]: Top-left = USB AC wave / Battery, Top-right = A/P, Bottom = AL1/AL2
    const uint8_t *pwr_icon = st->usb_present ? AC_WAVE_FRAMES[wave_frame & 3u] : BAT_FULL_ICON;
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 5; r++) {
            if (pwr_icon[c] & (1u << r)) set_px(fb[0], c, r);
        }
    }

    if (!st->settings.fmt_24h) {
        const uint8_t *ap = font_bold7x8_ampm((st->hour >= 12) ? 'P' : 'A');
        for (int c = 0; c < 4; c++) {
            for (int r = 0; r < 5; r++) {
                if (ap[c] & (1u << r)) set_px(fb[0], 4 + c, r);
            }
        }
    }

    bool al1_vis = (st->alarm_ringing == 1) ? blink_on :
                   (st->snooze_alarm_id == 1) ? (((now_ms / 500u) & 1u) == 0) :
                   (st->settings.al1_en != 0);
    bool al2_vis = (st->alarm_ringing == 2) ? blink_on :
                   (st->snooze_alarm_id == 2) ? (((now_ms / 500u) & 1u) == 0) :
                   (st->settings.al2_en != 0);
    if (al1_vis) {
        set_px(fb[0], 0, 6); set_px(fb[0], 1, 6); set_px(fb[0], 2, 6);
        set_px(fb[0], 0, 7); set_px(fb[0], 1, 7); set_px(fb[0], 2, 7);
    }
    if (al2_vis) {
        set_px(fb[0], 5, 6); set_px(fb[0], 6, 6); set_px(fb[0], 7, 6);
        set_px(fb[0], 5, 7); set_px(fb[0], 6, 7); set_px(fb[0], 7, 7);
    }

    // Modules [1..4]: 7x8 thick digits with lub-dub heartbeat colon across [2|3]
    draw_digit_slide(fb[1], 0, old_d[0], new_d[0], slide_step[0]);
    draw_digit_slide(fb[2], 0, old_d[1], new_d[1], slide_step[1]);

    bool top_outer = true, top_inner = true, bot_inner = true, bot_outer = true;
    if (st->usb_present) {
        uint32_t hb = st->sqw_locked ? ((now_ms - st->sqw_edge_ms) % 1000u) : (now_ms % 1000u);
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
    if (top_outer) { set_px(fb[2], 7, 1); set_px(fb[3], 0, 1); }
    if (top_inner) { set_px(fb[2], 7, 2); set_px(fb[3], 0, 2); }
    if (bot_inner) { set_px(fb[2], 7, 5); set_px(fb[3], 0, 5); }
    if (bot_outer) { set_px(fb[2], 7, 6); set_px(fb[3], 0, 6); }

    draw_digit_slide(fb[3], 1, old_d[2], new_d[2], slide_step[2]);
    draw_digit_slide(fb[4], 1, old_d[3], new_d[3], slide_step[3]);

    max7219_flush(fb);
}

static void render_brt_hud(int8_t old_t, int8_t new_t, uint8_t step_t,
                           int8_t old_o, int8_t new_o, uint8_t step_o,
                           uint8_t cur_b) {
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

static uint32_t fnv1a_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint8_t)(*s++);
        h *= 16777619u;
    }
    return h;
}

static void draw_or_scroll(const char *str, uint32_t now_ms) {
    static uint32_t s_last_hash = 0;
    static uint32_t s_start_ms = 0;

    if (!str || str[0] == '\0') { max7219_clear(); return; }
    uint32_t hash = fnv1a_hash(str);
    if (hash != s_last_hash) {
        s_last_hash = hash;
        s_start_ms = now_ms;
    }

    int total_w = font5x7_measure_text(str);
    if (total_w <= 40) {
        max7219_draw_text(str);
        return;
    }

    int max_off = total_w - 40;
    uint32_t elapsed_ms = now_ms - s_start_ms;
    uint32_t scroll_duration_ms = (uint32_t)max_off * APP_SCROLL_PX_MS;
    uint32_t cycle_duration_ms = APP_SCROLL_LEAD_MS + scroll_duration_ms + APP_SCROLL_TAIL_MS;
    uint32_t phase_ms = elapsed_ms % cycle_duration_ms;
    int pixel_offset_x = 0;
    if (phase_ms >= APP_SCROLL_LEAD_MS && phase_ms < APP_SCROLL_LEAD_MS + scroll_duration_ms) {
        pixel_offset_x = (int)((phase_ms - APP_SCROLL_LEAD_MS) / APP_SCROLL_PX_MS);
    } else if (phase_ms >= APP_SCROLL_LEAD_MS + scroll_duration_ms) {
        pixel_offset_x = max_off;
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
    int x = (total_w < 38) ? ((38 - total_w) / 2) : 0;
    for (int i = 0; text[i] != '\0' && x < 38; i++) {
        const uint8_t *cols = NULL;
        uint8_t w = font5x7_get_glyph(text[i], &cols);
        for (int c = 0; c < (int)w && x < 38; c++, x++) {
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
static void render_menu_transition(const char *old_str, const char *new_str,
                                   uint8_t step, int8_t dir) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    for (int i = 0; i < 6 && old_str && old_str[i] != '\0'; i++) {
        const uint8_t *cols = font5x7_get_cols(old_str[i]);
        int x0 = 1 + i * 6;
        for (int c = 0; c < 5 && (x0 + c) < 40; c++) {
            for (int r = 0; r < 7; r++) {
                if (cols[c] & (1u << r)) {
                    int dy = r + (dir > 0 ? -(int)step : (int)step);
                    if (dy >= 0 && dy < 8) set_px(fb[(x0 + c) / 8], (x0 + c) % 8, dy);
                }
            }
        }
    }
    for (int i = 0; i < 6 && new_str && new_str[i] != '\0'; i++) {
        const uint8_t *cols = font5x7_get_cols(new_str[i]);
        int x0 = 1 + i * 6;
        for (int c = 0; c < 5 && (x0 + c) < 40; c++) {
            for (int r = 0; r < 7; r++) {
                if (cols[c] & (1u << r)) {
                    int dy = r + (dir > 0 ? (8 - (int)step) : ((int)step - 8));
                    if (dy >= 0 && dy < 8) set_px(fb[(x0 + c) / 8], (x0 + c) % 8, dy);
                }
            }
        }
    }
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

void ui_engine_run(shared_state_t *shared, spin_lock_t *lock) {
    max7219_init(0x01);
    keypad_adc_init();

    shared_state_t st = {0};
    ui_screen_t screen = VIEW_CLOCK;
    uint8_t top_idx = 0, sub_idx = 0, edit_field = 0;
    uint8_t ed_h = 12, ed_m = 0, ed_y = 26, ed_mo = 12, ed_d = 18;
    clock_settings_t ed_cfg = {0};

    // Timer & Stopwatch state
    uint32_t tmr_set_sec = 300u, tmr_rem_ms = 300000u, tmr_last_ms = 0;
    bool tmr_run = false, tmr_done = false;
    uint32_t sw_elap_ms = 0, sw_last_ms = 0;
    bool sw_run = false;

    game_id_t active_game = GAME_SNAKE;
    show_id_t active_show = SHOW_RAIN;

    int8_t cur_d[4] = {-1, -1, -1, -1};
    int8_t old_d[4] = {-1, -1, -1, -1};
    uint8_t slide_step[4] = {0, 0, 0, 0};
    uint32_t slide_start_ms[4] = {0, 0, 0, 0};

    brt_fader_t fader = { .cur = 0, .target = 0, .step_ms = 20, .next_ms = 0, .pending_shutdown = false };
    uint32_t next_tmr_beep_ms = 0;
    absolute_time_t next_frame = get_absolute_time();

    bool prev_usb = true, disp_sleep = false, user_sleep = false, first_frame = true;
    uint32_t bat_start_ms = 0, bat_wake_until_ms = 0, last_input_ms = 0;
    uint32_t brt_hud_until_ms = 0, brt_save_at_ms = 0, saved_hud_until_ms = 0;
    uint32_t snooze_hud_until_ms = 0, off_hud_until_ms = 0;
    uint32_t al_eta_until_ms = 0, snz_off_until_ms = 0;
    char     al_eta_buf[20] = {0};
    uint32_t pwr_stop_start_ms = 0;
    bool pwr_stopping = false;
    bool brt_dirty = false;
    int8_t b_cur_t = -1, b_old_t = -1, b_cur_o = 1, b_old_o = 1;
    uint8_t b_step_t = 0, b_step_o = 0;
    uint32_t next_b_slide_ms = 0;
    const char *menu_old_str = NULL, *menu_new_str = NULL;
    uint8_t menu_slide_step = 0;
    int8_t menu_slide_dir = 1;
    uint32_t next_menu_slide_ms = 0;
    uint32_t next_anim_ms = 0, next_emi_ms = 0;
    uint32_t info_enter_ms = 0;
    uint8_t  info_page = 0;
    uint8_t  wave_frame = 0;

    static const char *const TOP_MENU[7]   = {
        STR_MENU_ALARMS, STR_MENU_TIMER, STR_MENU_STOPWATCH,
        STR_MENU_GAMES, STR_MENU_SHOWS, STR_MENU_INFO, STR_MENU_SETTINGS
    };
    static const char *const SUB_ALRMS[3]  = {
        STR_SUB_ALARM1, STR_SUB_ALARM2, STR_SUB_CHIME
    };
    static const char *const SUB_GAMES[3]  = {STR_GAME_SNAKE, STR_GAME_JUMP, STR_GAME_PONG};
    static const char *const SUB_SHOW[SHOW_COUNT] = {
        STR_SHOW_RAIN, STR_SHOW_WAVE, STR_SHOW_LIFE, STR_SHOW_STARS,
        STR_SHOW_SAKURA, STR_SHOW_KAMEH, STR_SHOW_NEKO,
        STR_SHOW_SWASTIK, STR_SHOW_OM, STR_SHOW_JAGANNATH, STR_SHOW_TRISHUL, STR_SHOW_DIYA
    };
    static const char *const SUB_SETUP[6]  = {
        STR_SET_TIME, STR_SET_DATE, STR_SET_FORMAT,
        STR_SET_BRIGHTNESS, STR_SET_SOUND, STR_SET_HWTEST
    };
    static const uint8_t SLIDE_STEP_MS[8]  = {0, 95, 70, 45, 35, 45, 70, 105};

    while (true) {
        uint32_t now_ms = to_ms_since_boot(get_absolute_time());

        uint32_t irq = spin_lock_blocking(lock);
        st = *shared;
        shared->core1_heartbeat++;
        spin_unlock(lock, irq);

        if (st.boot_eng_mode) {
            uint32_t irq2 = spin_lock_blocking(lock);
            shared->boot_eng_mode = false;
            spin_unlock(lock, irq2);
            run_selftest_with_yield(shared, lock);
            first_frame = true;
            continue;
        }

        // USB <-> Battery transitions
        if (first_frame || st.usb_present != prev_usb) {
            prev_usb = st.usb_present;
            if (!st.usb_present) {
                bat_start_ms = now_ms;
                bat_wake_until_ms = 0;
                brt_dirty = false;
                brt_hud_until_ms = 0;
                memset(slide_step, 0, sizeof(slide_step));
                screen = VIEW_CLOCK; // Battery preemption
                max7219_set_intensity(BAT_FIXED_BRIGHTNESS);
            } else {
                disp_sleep = user_sleep;
                max7219_set_shutdown(disp_sleep);
                max7219_set_intensity(compute_usb_brightness(&st));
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
                screen = VIEW_TIMER;
                if (disp_sleep) { disp_sleep = false; max7219_set_shutdown(false); }
            } else {
                tmr_rem_ms -= dt;
            }
        }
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
        bool is_rep = false, power_held = false;
        ui_btn_t btn = poll_keypad(now_ms, &is_rep, &power_held);
        if (btn != BTN_NONE) {
            last_input_ms = now_ms;
            if (tmr_done) {
                tmr_done = false;
                btn = BTN_NONE;
            } else if (!is_rep && st.settings.sound_en &&
                       screen != VIEW_PLAY_GAME) {
                send_audio_cue(shared, lock, AUDIO_CUE_TICK);
            }
            if (!st.usb_present) {
                bat_wake_until_ms = now_ms + BAT_KEY_WAKE_MS;
                if (disp_sleep) {
                    disp_sleep = false;
                    max7219_set_shutdown(false);
                    max7219_set_intensity(BAT_FIXED_BRIGHTNESS);
                    btn = BTN_NONE;
                }
            }
        }

        // Alarm preemption: any non-POWER key snoozes; hold POWER 3s stops alarm
        if (st.alarm_ringing != 0) {
            if (screen == VIEW_PLAY_SHOW && st.usb_present) {
                max7219_set_intensity(compute_usb_brightness(&st));
            }
            screen = VIEW_CLOCK;
            if (disp_sleep) { disp_sleep = false; max7219_set_shutdown(false); }
            if (power_held) {
                if (!pwr_stopping) {
                    pwr_stopping = true;
                    pwr_stop_start_ms = now_ms;
                }
                if ((uint32_t)(now_ms - pwr_stop_start_ms) >= ALARM_STOP_HOLD_MS) {
                send_cmd(shared, lock, CORE_CMD_STOP_ALARM, 0, 0, 0, NULL);
                    pwr_stopping = false;
                    off_hud_until_ms = now_ms + APP_ALARM_OFF_HUD_MS;
                }
                btn = BTN_NONE;
            } else {
                pwr_stopping = false;
                if (btn != BTN_NONE && btn != BTN_POWER) {
                    send_cmd(shared, lock, CORE_CMD_SNOOZE_ALARM, 0, 0, 0, NULL);
                    snooze_hud_until_ms = now_ms + SNOOZE_ANIM_MS;
                    btn = BTN_NONE;
                } else if (btn == BTN_POWER) {
                    btn = BTN_NONE; // Short POWER press does not stop alarm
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
            }
            btn = BTN_NONE;
        } else {
            pwr_stopping = false;
        }

        // Battery sleep policy (4s)
        if (!st.usb_present && st.alarm_ringing == 0 && screen == VIEW_CLOCK) {
            bool awake_key = (bat_wake_until_ms != 0) &&
                             ((int32_t)(bat_wake_until_ms - now_ms) > 0);
            bool should_sleep = !awake_key &&
                                ((uint32_t)(now_ms - bat_start_ms) >= BAT_SLEEP_DELAY_MS);
            if (should_sleep != disp_sleep) {
                disp_sleep = should_sleep;
                max7219_set_shutdown(disp_sleep);
            }
        }

        // 20-second Auto-Home on idle menus/info
        if (screen != VIEW_CLOCK && screen != VIEW_PLAY_GAME &&
            screen != VIEW_PLAY_SHOW && screen != VIEW_TIMER &&
            screen != VIEW_STOPWATCH &&
            (uint32_t)(now_ms - last_input_ms) >= MENU_AUTO_HOME_MS) {
            screen = VIEW_CLOCK;
        }

        // Handle button events per screen
        if (btn != BTN_NONE) {
            switch (screen) {
                case VIEW_CLOCK:
                    if (btn == BTN_MENU) { screen = VIEW_TOP_MENU; top_idx = 0; }
                    else if (btn == BTN_UP || btn == BTN_DOWN || btn == BTN_INPUT) { screen = VIEW_INFO; info_enter_ms = now_ms; }
                    else if (btn == BTN_AUTO && st.usb_present) {
                        uint8_t prev_b = brt_dirty ? ed_cfg.brightness : st.settings.brightness;
                        uint8_t b = prev_b;
                        if (b < 1 || b > 15) {
                            b = 1;
                        } else if (is_rep) {
                            b = (uint8_t)(((b - 1u + 3u) % 15u) + 1u);
                        } else {
                            b = (uint8_t)((b >= 15u) ? 1u : (b + 1u));
                        }
                        int8_t nt = (b >= 10) ? (int8_t)(b / 10) : -1;
                        int8_t no = (int8_t)(b % 10);
                        if (!brt_dirty) {
                            b_cur_t = (prev_b >= 10 && prev_b <= 15) ? (int8_t)(prev_b / 10) : -1;
                            b_cur_o = (prev_b >= 1 && prev_b <= 15) ? (int8_t)(prev_b % 10) : 1;
                        }
                        if (nt != b_cur_t) { b_old_t = b_cur_t; b_cur_t = nt; b_step_t = 1; }
                        if (no != b_cur_o) { b_old_o = b_cur_o; b_cur_o = no; b_step_o = 1; }
                        next_b_slide_ms = now_ms + SLIDE_STEP_MS[1];

                        ed_cfg = st.settings;
                        ed_cfg.brightness = b;
                        brt_dirty = true;
                        saved_hud_until_ms = 0;
                        brt_hud_until_ms = now_ms + APP_BRT_HUD_MS;
                        brt_save_at_ms   = now_ms + APP_BRT_SAVE_DELAY_MS;
                        max7219_set_intensity(b);
                    } else if (btn == BTN_POWER && st.usb_present) {
                        user_sleep = !user_sleep;
                        disp_sleep = user_sleep;
                        max7219_set_shutdown(disp_sleep);
                    }
                    break;

                case VIEW_INFO:
                    if (btn == BTN_DOWN) {
                        info_page = (uint8_t)((info_page + 1u) % 4u);
                        info_enter_ms = now_ms;
                    } else if (btn == BTN_UP) {
                        info_page = (uint8_t)((info_page + 3u) % 4u);
                        info_enter_ms = now_ms;
                    } else {
                        screen = VIEW_CLOCK;
                    }
                    break;

                case VIEW_TOP_MENU:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_CLOCK;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = TOP_MENU[top_idx];
                        top_idx = (uint8_t)((top_idx + 1u) % 7u);
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_UP) {
                        menu_old_str = TOP_MENU[top_idx];
                        top_idx = (uint8_t)((top_idx + 6u) % 7u);
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_INPUT) {
                        sub_idx = 0; menu_slide_step = 0;
                        if (top_idx == 0) screen = VIEW_SUB_ALRMS;
                        else if (top_idx == 1) screen = VIEW_TIMER;
                        else if (top_idx == 2) screen = VIEW_STOPWATCH;
                        else if (top_idx == 3) screen = VIEW_SUB_GAMES;
                        else if (top_idx == 4) screen = VIEW_SUB_SHOW;
                        else if (top_idx == 5) { screen = VIEW_INFO; info_enter_ms = now_ms; }
                        else screen = VIEW_SUB_SETUP;
                    }
                    break;

                case VIEW_SUB_ALRMS:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_ALRMS[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % 3u);
                        menu_new_str = SUB_ALRMS[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_ALRMS[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 2u) % 3u);
                        menu_new_str = SUB_ALRMS[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_INPUT) {
                        edit_field = 0; ed_cfg = st.settings; menu_slide_step = 0;
                        if (sub_idx == 0) screen = VIEW_EDIT_AL1;
                        else if (sub_idx == 1) screen = VIEW_EDIT_AL2;
                        else screen = VIEW_EDIT_CHIME;
                    }
                    break;

                case VIEW_SUB_GAMES:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_GAMES[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % 3u);
                        menu_new_str = SUB_GAMES[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_GAMES[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 2u) % 3u);
                        menu_new_str = SUB_GAMES[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_INPUT) {
                        active_game = (game_id_t)sub_idx; menu_slide_step = 0;
                        mini_games_start(active_game, now_ms);
                        screen = VIEW_PLAY_GAME;
                    }
                    break;

                case VIEW_SUB_SHOW:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_SHOW[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % SHOW_COUNT);
                        menu_new_str = SUB_SHOW[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_SHOW[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + SHOW_COUNT - 1u) % SHOW_COUNT);
                        menu_new_str = SUB_SHOW[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_INPUT) {
                        active_show = (show_id_t)sub_idx; menu_slide_step = 0;
                        ambient_shows_start(active_show, now_ms);
                        screen = VIEW_PLAY_SHOW;
                    }
                    break;

                case VIEW_SUB_SETUP:
                    if (btn == BTN_POWER || btn == BTN_MENU) screen = VIEW_TOP_MENU;
                    else if (btn == BTN_DOWN) {
                        menu_old_str = SUB_SETUP[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 1u) % 6u);
                        menu_new_str = SUB_SETUP[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_SETUP[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + 5u) % 6u);
                        menu_new_str = SUB_SETUP[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; next_menu_slide_ms = now_ms + 28u;
                    } else if (btn == BTN_INPUT) {
                        edit_field = 0; ed_cfg = st.settings; menu_slide_step = 0;
                        if (sub_idx == 0) { ed_h = st.hour; ed_m = st.min; screen = VIEW_EDIT_TIME; }
                        else if (sub_idx == 1) { ed_y = st.year; ed_mo = st.month; ed_d = st.date; screen = VIEW_EDIT_DATE; }
                        else if (sub_idx == 2) screen = VIEW_EDIT_FMT;
                        else if (sub_idx == 3) screen = VIEW_EDIT_BRT;
                        else if (sub_idx == 4) screen = VIEW_EDIT_SND;
                        else {
                            run_selftest_with_yield(shared, lock);
                            screen = VIEW_CLOCK;
                            first_frame = true;
                        }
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
                        max7219_set_intensity(compute_usb_brightness(&st));
                        screen = VIEW_SUB_SHOW;
                    } else if (btn == BTN_DOWN) {
                        active_show = (show_id_t)((active_show + 1) % SHOW_COUNT);
                        ambient_shows_start(active_show, now_ms);
                    } else if (btn == BTN_UP) {
                        active_show = (show_id_t)((active_show + SHOW_COUNT - 1) % SHOW_COUNT);
                        ambient_shows_start(active_show, now_ms);
                    }
                    break;

                case VIEW_PLAY_GAME:
                    break; // Handled in mini_games_step()

                case VIEW_EDIT_TIME:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_SUB_SETUP;
                    else if (btn == BTN_UP) {
                        if (edit_field == 0) ed_h = (uint8_t)((ed_h + 1u) % 24u);
                        else ed_m = (uint8_t)((ed_m + 1u) % 60u);
                    } else if (btn == BTN_DOWN) {
                        if (edit_field == 0) ed_h = (uint8_t)((ed_h + 23u) % 24u);
                        else ed_m = (uint8_t)((ed_m + 59u) % 60u);
                    } else if (btn == BTN_INPUT) {
                        if (edit_field == 0) edit_field = 1;
                        else { send_cmd(shared, lock, CORE_CMD_SET_TIME, ed_h, ed_m, 0, NULL); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    }
                    break;

                case VIEW_EDIT_DATE:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_SUB_SETUP;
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
                        else { send_cmd(shared, lock, CORE_CMD_SET_DATE, ed_y, ed_mo, ed_d, NULL); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    }
                    break;

                case VIEW_EDIT_AL1:
                case VIEW_EDIT_AL2: {
                    uint8_t *en = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_en : &ed_cfg.al2_en;
                    uint8_t *ah = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_hour : &ed_cfg.al2_hour;
                    uint8_t *am = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_min : &ed_cfg.al2_min;
                    uint8_t *md = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_mode : &ed_cfg.al2_mode;
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_SUB_ALRMS;
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int delta = (btn == BTN_UP) ? 1 : -1;
                        if (edit_field == 0) *en = (uint8_t)(!*en);
                        else if (edit_field == 1) *ah = (uint8_t)((*ah + delta + 24) % 24);
                        else if (edit_field == 2) *am = (uint8_t)((*am + delta + 60) % 60);
                        else *md = (uint8_t)((*md + delta + 4) % 4);
                    } else if (btn == BTN_INPUT) {
                        if (edit_field < 3) edit_field++;
                        else {
                            send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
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

                case VIEW_EDIT_CHIME:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_SUB_ALRMS;
                    else if (btn == BTN_UP || btn == BTN_DOWN) ed_cfg.chime_en = (uint8_t)!ed_cfg.chime_en;
                    else if (btn == BTN_INPUT) { send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    break;

                case VIEW_EDIT_FMT:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_SUB_SETUP;
                    else if (btn == BTN_UP || btn == BTN_DOWN) ed_cfg.fmt_24h = (uint8_t)!ed_cfg.fmt_24h;
                    else if (btn == BTN_INPUT) { send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    break;

                case VIEW_EDIT_BRT:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        if (st.usb_present) max7219_set_intensity(compute_usb_brightness(&st));
                        screen = VIEW_SUB_SETUP;
                    } else if (btn == BTN_UP) ed_cfg.brightness = (uint8_t)((ed_cfg.brightness + 1u) % 16u);
                    else if (btn == BTN_DOWN) ed_cfg.brightness = (uint8_t)((ed_cfg.brightness + 15u) % 16u);
                    else if (btn == BTN_INPUT) { send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    if (btn != BTN_MENU && btn != BTN_POWER && st.usb_present) {
                        max7219_set_intensity(ed_cfg.brightness ? ed_cfg.brightness : APP_AUTO_BRT_DAY);
                    }
                    break;

                case VIEW_EDIT_SND:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_SUB_SETUP;
                    else if (btn == BTN_UP || btn == BTN_DOWN) ed_cfg.sound_en = (uint8_t)!ed_cfg.sound_en;
                    else if (btn == BTN_INPUT) { send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg); saved_hud_until_ms = now_ms + SAVED_HUD_MS; screen = VIEW_CLOCK; }
                    break;
            }
        }

        // Deferred EEPROM save after AUTO brightness adjustment settles -> show SAVED
        if (brt_dirty && (int32_t)(now_ms - brt_save_at_ms) >= 0) {
            brt_dirty = false;
            brt_hud_until_ms = 0;
            saved_hud_until_ms = now_ms + SAVED_HUD_MS;
            send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
        }

        // Periodic MAX7219 register refresh (10s, skip during active show breathing or AUTO drag)
        if (screen != VIEW_PLAY_SHOW && !brt_dirty &&
            (int32_t)(now_ms - next_emi_ms) >= 0) {
            uint8_t brt = st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS;
            if (st.usb_present && !disp_sleep && fader.cur == fader.target) {
                fader_set_target(&fader, brt, 1500u, false, now_ms);
            }
            max7219_refresh_registers(disp_sleep ? 0 : fader.cur, disp_sleep);
            next_emi_ms = now_ms + EMI_REFRESH_MS;
        }

        // Tick hardware-intensity fader when not in ambient show mode
        if (screen != VIEW_PLAY_SHOW && !brt_dirty && fader_tick(&fader, now_ms)) {
            disp_sleep = true;
            max7219_set_shutdown(true);
        }

        // Render active screen
        if (!disp_sleep) {
            char line[36];
            if (screen == VIEW_CLOCK) {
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
                    memcpy(cur_d, target_d, sizeof(cur_d));
                    for (int i = 0; i < 4; i++) {
                        old_d[i] = -1;
                        if (st.usb_present) {
                            slide_start_ms[i] = now_ms + (uint32_t)i * 70u;
                            slide_step[i] = 1;
                        } else {
                            slide_step[i] = 0;
                        }
                    }
                    if (st.usb_present && !disp_sleep) {
                        fader_set_target(&fader, compute_usb_brightness(&st), 20u, false, now_ms);
                    }
                    first_frame = false;
                } else {
                    for (int i = 0; i < 4; i++) {
                        if (target_d[i] != cur_d[i]) {
                            if (st.usb_present) {
                                old_d[i] = cur_d[i];
                                cur_d[i] = target_d[i];
                                slide_start_ms[i] = now_ms;
                                slide_step[i] = 1;
                            } else {
                                old_d[i] = target_d[i];
                                cur_d[i] = target_d[i];
                                slide_step[i] = 0;
                            }
                        }
                    }
                }

                if (st.usb_present) {
                    for (int i = 0; i < 4; i++) {
                        if (slide_step[i] > 0) {
                            if ((int32_t)(now_ms - slide_start_ms[i]) < 0) {
                                slide_step[i] = 1;
                            } else {
                                uint32_t el = now_ms - slide_start_ms[i];
                                uint8_t px = ease_out_px(el, 280u, 8u);
                                if (px >= 8u) {
                                    slide_step[i] = 0;
                                    old_d[i] = cur_d[i];
                                } else {
                                    slide_step[i] = px;
                                }
                            }
                        }
                    }
                }

                if (st.usb_present && (int32_t)(now_ms - next_anim_ms) >= 0) {
                    next_anim_ms = now_ms + 180u;
                    wave_frame = (uint8_t)((wave_frame + 1u) & 3u);
                }

                if (pwr_stopping) {
                    render_power_stop_bar(now_ms - pwr_stop_start_ms);
                } else if (snz_off_until_ms != 0 && (int32_t)(snz_off_until_ms - now_ms) > 0) {
                    draw_or_scroll(STR_SNOOZE_OFF, now_ms);
                } else if (off_hud_until_ms != 0 && (int32_t)(off_hud_until_ms - now_ms) > 0) {
                    draw_or_scroll(STR_ALARM_OFF, now_ms);
                } else if (snooze_hud_until_ms != 0 && (int32_t)(snooze_hud_until_ms - now_ms) > 0) {
                    render_snooze_anim(now_ms);
                } else if (saved_hud_until_ms != 0 && (int32_t)(saved_hud_until_ms - now_ms) > 0) {
                    max7219_draw_text(STR_SAVED);
                } else if (al_eta_until_ms != 0 && (int32_t)(al_eta_until_ms - now_ms) > 0) {
                    draw_or_scroll(al_eta_buf, now_ms);
                } else if (brt_hud_until_ms != 0 && (int32_t)(brt_hud_until_ms - now_ms) > 0) {
                    if ((int32_t)(now_ms - next_b_slide_ms) >= 0) {
                        uint8_t dly = 45;
                        if (b_step_t > 0) {
                            if (++b_step_t >= 8) { b_step_t = 0; b_old_t = b_cur_t; }
                            else dly = SLIDE_STEP_MS[b_step_t];
                        }
                        if (b_step_o > 0) {
                            if (++b_step_o >= 8) { b_step_o = 0; b_old_o = b_cur_o; }
                            else dly = SLIDE_STEP_MS[b_step_o];
                        }
                        next_b_slide_ms = now_ms + dly;
                    }
                    uint8_t show_b = brt_dirty ? ed_cfg.brightness : st.settings.brightness;
                    render_brt_hud(b_old_t, b_cur_t, b_step_t,
                                   b_old_o, b_cur_o, b_step_o, show_b);
                } else {
                    render_clock_screen(&st, old_d, cur_d, slide_step,
                                        wave_frame, now_ms, ((now_ms / 250u) & 1u) == 0);
                }
            } else if (screen == VIEW_PLAY_GAME) {
                uint16_t sc = 0;
                bool eat = false;
                if (!mini_games_step(map_game_btn(btn), now_ms, &sc, &eat)) {
                    if (active_game == GAME_SNAKE && sc > st.settings.snake_hi) {
                        ed_cfg = st.settings;
                        ed_cfg.snake_hi = sc;
                        send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
                    }
                    screen = VIEW_SUB_GAMES;
                } else if (eat && st.settings.sound_en) {
                    send_audio_cue(shared, lock, AUDIO_CUE_TICK);
                }
            } else if (screen == VIEW_PLAY_SHOW) {
                ambient_shows_step(active_show, now_ms);
            } else if (screen == VIEW_TIMER) {
                uint32_t s = (tmr_rem_ms + 999u) / 1000u;
                snprintf(line, sizeof(line), "%02lu:%02lu",
                         (unsigned long)(s / 60u), (unsigned long)(s % 60u));
                max7219_draw_text(tmr_done ? STR_TIMER_DONE : line);
            } else if (screen == VIEW_STOPWATCH) {
                uint32_t s = sw_elap_ms / 1000u;
                uint32_t tenths = (sw_elap_ms / 100u) % 10u;
                snprintf(line, sizeof(line), "%02lu:%02lu.%lu",
                         (unsigned long)((s / 60u) % 100u), (unsigned long)(s % 60u),
                         (unsigned long)tenths);
                max7219_draw_text(line);
            } else if (screen == VIEW_INFO) {
                static const char *const DOW_NAMES[8] = {
                    "DAY", "SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY",
                    "THURSDAY", "FRIDAY", "SATURDAY"
                };
                static const char *const MON_NAMES[13] = {
                    "---", "JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE",
                    "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"
                };
                // 4 interactive pages (auto-cycle every 10s/4s/4s/4s or UP/DOWN)
                uint32_t el = now_ms - info_enter_ms;
                uint8_t pg = (uint8_t)((info_page + (el / 6000u)) % 4u);
                if (pg == 0) {
                    const char *dow_str = (st.day >= 1 && st.day <= 7) ? DOW_NAMES[st.day] : DOW_NAMES[0];
                    const char *mon_str = (st.month >= 1 && st.month <= 12) ? MON_NAMES[st.month] : MON_NAMES[0];
                    snprintf(line, sizeof(line), "%s %02u %s 20%02u",
                             dow_str, st.date, mon_str, st.year);
                    draw_or_scroll(line, now_ms);
                } else if (pg == 1) {
                    int16_t q2 = st.temp_c_q2;
                    bool neg = (q2 < 0);
                    int16_t abs_q2 = neg ? (int16_t)(-q2) : q2;
                    int whole = abs_q2 / 4;
                    int tenth = ((abs_q2 % 4) * 25 + 5) / 10;
                    snprintf(line, sizeof(line), "TEMP %s%d.%dC", neg ? "-" : "", whole, tenth);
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
                    } else {
                        snprintf(line, sizeof(line), "ALARMS OFF");
                    }
                    draw_or_scroll(line, now_ms);
                } else {
                    draw_or_scroll(st.usb_present ? STR_USB_POWER : STR_BATTERY, now_ms);
                }
            } else if (menu_slide_step > 0 &&
                       (screen == VIEW_TOP_MENU || screen == VIEW_SUB_ALRMS ||
                        screen == VIEW_SUB_GAMES || screen == VIEW_SUB_SHOW ||
                        screen == VIEW_SUB_SETUP)) {
                render_menu_transition(menu_old_str, menu_new_str, menu_slide_step, menu_slide_dir);
                if ((int32_t)(now_ms - next_menu_slide_ms) >= 0) {
                    if (++menu_slide_step >= 8) {
                        menu_slide_step = 0;
                    } else {
                        next_menu_slide_ms = now_ms + SLIDE_STEP_MS[menu_slide_step];
                    }
                }
            } else if (screen == VIEW_TOP_MENU) {
                if (font5x7_measure_text(TOP_MENU[top_idx]) <= 38) {
                    draw_text_with_scrollbar(TOP_MENU[top_idx], top_idx, 7);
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
            } else if (screen == VIEW_EDIT_TIME) {
                bool blk = ((now_ms / 250u) & 1u) != 0;
                char hbuf[4], mbuf[4];
                if (!st.settings.fmt_24h) {
                    uint8_t h12 = (ed_h % 12u) ? (ed_h % 12u) : 12u;
                    snprintf(hbuf, sizeof(hbuf), (edit_field == 0 && blk) ? "  " : "%02u", h12);
                    snprintf(mbuf, sizeof(mbuf), (edit_field == 1 && blk) ? "  " : "%02u", ed_m);
                    snprintf(line, sizeof(line), "%s:%s%c", hbuf, mbuf, (ed_h >= 12) ? 'P' : 'A');
                } else {
                    snprintf(hbuf, sizeof(hbuf), (edit_field == 0 && blk) ? "  " : "%02u", ed_h);
                    snprintf(mbuf, sizeof(mbuf), (edit_field == 1 && blk) ? "  " : "%02u", ed_m);
                    snprintf(line, sizeof(line), "%s:%s", hbuf, mbuf);
                }
                max7219_draw_text(line);
            } else if (screen == VIEW_EDIT_DATE) {
                if (edit_field == 0) snprintf(line, sizeof(line), "DAY %02u", ed_d);
                else if (edit_field == 1) snprintf(line, sizeof(line), "MONTH %02u", ed_mo);
                else snprintf(line, sizeof(line), "YEAR 20%02u", ed_y);
                draw_or_scroll(line, now_ms);
            } else if (screen == VIEW_EDIT_AL1 || screen == VIEW_EDIT_AL2) {
                uint8_t en = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_en : ed_cfg.al2_en;
                uint8_t ah = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_hour : ed_cfg.al2_hour;
                uint8_t am = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_min : ed_cfg.al2_min;
                uint8_t md = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_mode : ed_cfg.al2_mode;
                static const char *const AL_MODES[4] = {
                    STR_MODE_DAILY, STR_MODE_WEEKDAYS, STR_MODE_WEEKENDS, STR_MODE_ONCE
                };
                if (edit_field == 0) draw_or_scroll(en ? STR_ALARM_ON : STR_ALARM_OFF, now_ms);
                else if (edit_field <= 2) {
                    bool blk = ((now_ms / 250u) & 1u) != 0;
                    char hbuf[4], mbuf[4];
                    if (!st.settings.fmt_24h) {
                        uint8_t h12 = (ah % 12u) ? (ah % 12u) : 12u;
                        snprintf(hbuf, sizeof(hbuf), (edit_field == 1 && blk) ? "  " : "%02u", h12);
                        snprintf(mbuf, sizeof(mbuf), (edit_field == 2 && blk) ? "  " : "%02u", am);
                        snprintf(line, sizeof(line), "%s:%s%c", hbuf, mbuf, (ah >= 12) ? 'P' : 'A');
                    } else {
                        snprintf(hbuf, sizeof(hbuf), (edit_field == 1 && blk) ? "  " : "%02u", ah);
                        snprintf(mbuf, sizeof(mbuf), (edit_field == 2 && blk) ? "  " : "%02u", am);
                        snprintf(line, sizeof(line), "%s:%s", hbuf, mbuf);
                    }
                    max7219_draw_text(line);
                } else draw_or_scroll(AL_MODES[md & 3u], now_ms);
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

        // M3.1: Fixed-timestep 60.0 Hz pacer (20.0 Hz while display is in shutdown)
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

## `src/mini_games.h`

```c
#ifndef MINI_GAMES_H
#define MINI_GAMES_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    GAME_SNAKE = 0,
    GAME_JUMP,
    GAME_PONG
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
bool mini_games_step(game_btn_t btn, uint32_t now_ms, uint16_t *out_score, bool *eat_chirp);

#endif // MINI_GAMES_H
```

## `src/mini_games.c`

```c
#include "mini_games.h"
#include "config.h"
#include "max7219.h"
#include <stdio.h>
#include <string.h>

#define ARENA_W 40
#define ARENA_H 8
#define SNAKE_MAX 64

static uint32_t g_rng = 0x12345678u;
static uint32_t rng_next(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < ARENA_W && y >= 0 && y < ARENA_H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static game_id_t g_game = GAME_SNAKE;
static bool g_game_over = false;
static uint16_t g_score = 0;
static uint32_t g_next_tick_ms = 0;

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

void mini_games_start(game_id_t id, uint32_t seed) {
    g_game = id;
    g_rng = seed ? seed : 0xA5A55A5Au;
    g_game_over = false;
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
    } else {
        p1_y = 3; p2_y = 3;
        ball_x = 20; ball_y = 4;
        ball_dx = 1; ball_dy = 1;
    }
}

bool mini_games_step(game_btn_t btn, uint32_t now_ms, uint16_t *out_score, bool *eat_chirp) {
    *eat_chirp = false;
    if (btn == GB_BACK) return false;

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
```

## `src/ambient_shows.h`

```c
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
    SHOW_COUNT
} show_id_t;

void ambient_shows_start(show_id_t id, uint32_t seed);
void ambient_shows_step(show_id_t id, uint32_t now_ms);

#endif // AMBIENT_SHOWS_H
```

## `src/ambient_shows.c`

```c
#include "ambient_shows.h"
#include "config.h"
#include "max7219.h"
#include <string.h>

#define W 40
#define H 8

static uint32_t s_rng = 0xCAFEBABEu;
static uint32_t next_rng(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static void fb_set(uint8_t fb[MAX7219_NUM_MODULES][8], int x, int y) {
    if (x >= 0 && x < W && y >= 0 && y < H) {
        fb[x / 8][y] |= (uint8_t)(0x80u >> (x % 8));
    }
}

static uint32_t s_next_ms = 0;
static uint16_t s_tick = 0;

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

static void draw_8x8_at(uint8_t fb[MAX7219_NUM_MODULES][8], int x_off, const uint8_t rows[8]) {
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (rows[r] & (0x80u >> c)) fb_set(fb, x_off + c, r);
        }
    }
}

static void seed_life(void) {
    life_gen = 0;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            life_grid[y][x] = (next_rng() & 3u) == 0 ? 1u : 0u;
        }
    }
}

void ambient_shows_start(show_id_t id, uint32_t seed) {
    s_rng = seed ? seed : 0xCAFEBABEu;
    s_next_ms = 0;
    s_tick = 0;

    if (id == SHOW_RAIN) {
        for (int x = 0; x < W; x++) {
            rain_y_q8[x]   = (int32_t)(-(int)(next_rng() % 12) * 256);
            rain_spd_q8[x] = (uint8_t)(22 + (next_rng() % 24));
        }
    } else if (id == SHOW_LIFE) {
        seed_life();
    } else if (id == SHOW_SAKURA) {
        for (int i = 0; i < SAKURA_PETALS; i++) {
            sak_x_q8[i] = (int32_t)((next_rng() % W) * 256);
            sak_y_q8[i] = (int32_t)((next_rng() % H) * 256);
        }
    } else if (id == SHOW_NEKO) {
        neko_x_q8 = -8 * 256;
    }
}

void ambient_shows_step(show_id_t id, uint32_t now_ms) {
    if ((int32_t)(now_ms - s_next_ms) < 0) return;

    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
    s_tick++;

    if (id == SHOW_RAIN) {
        s_next_ms = now_ms + 16u; // 60 FPS Q8 fluid rain
        for (int x = 0; x < W; x++) {
            rain_y_q8[x] += rain_spd_q8[x];
            int y = (int)(rain_y_q8[x] >> 8);
            if (y > 11) {
                rain_y_q8[x]   = (int32_t)(-(int)(next_rng() % 8) * 256);
                rain_spd_q8[x] = (uint8_t)(22 + (next_rng() % 24));
                y = (int)(rain_y_q8[x] >> 8);
            }
            for (int t = 0; t < 3; t++) fb_set(fb, x, y - t);
        }
    } else if (id == SHOW_WAVE) {
        s_next_ms = now_ms + 16u; // 60 FPS silky dual-sine ribbon
        uint8_t ph = (uint8_t)(s_tick >> 1);
        for (int x = 0; x < W; x++) {
            uint8_t y1 = SINE_32[(x + ph) & 31u];
            uint8_t y2 = SINE_32[(x * 2 + ph + 8) & 31u];
            fb_set(fb, x, y1);
            fb_set(fb, x, y2);
        }
    } else if (id == SHOW_LIFE) {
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
    } else if (id == SHOW_SAKURA) {
        s_next_ms = now_ms + 16u; // 60 FPS Q8 wind drift
        for (int i = 0; i < SAKURA_PETALS; i++) {
            int sway = (SINE_32[(s_tick / 5 + i * 3) & 31u] > 3) ? 16 : 8;
            sak_x_q8[i] -= (18 + sway);
            sak_y_q8[i] += (10 + ((i & 1) * 8));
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
    } else if (id == SHOW_KAMEH) {
        s_next_ms = now_ms + 16u; // 60 FPS anime charge & blast
        uint16_t t = (uint16_t)((s_tick / 2u) % 90u);

        // Fighter silhouette
        fb_set(fb, 2, 1); fb_set(fb, 2, 2);
        fb_set(fb, 1, 3); fb_set(fb, 2, 3); fb_set(fb, 3, 3);
        fb_set(fb, 2, 4); fb_set(fb, 2, 5);
        fb_set(fb, 1, 6); fb_set(fb, 3, 6);

        if (t < 36) {
            max7219_set_intensity((uint8_t)(1 + (t / 6)));
            // Inward-rushing energy sparks
            int sp = 14 - (int)(t % 12);
            fb_set(fb, 6 + sp, 1); fb_set(fb, 6 + sp, 6);
            fb_set(fb, 6, 3); fb_set(fb, 6, 4);
            if (t > 16) { fb_set(fb, 5, 3); fb_set(fb, 7, 3); fb_set(fb, 5, 4); fb_set(fb, 7, 4); }
        } else if (t < 74) {
            max7219_set_intensity(0x09); // Impact flash
            int reach = 6 + (int)(t - 36) * 2;
            if (reach > W) reach = W;
            for (int x = 5; x < reach; x++) {
                fb_set(fb, x, 3); fb_set(fb, x, 4);
                if (((x + (int)t) & 3) == 0) { fb_set(fb, x, 2); fb_set(fb, x, 5); }
            }
            if (reach == W) {
                for (int y = 0; y < H; y++) if ((y + t) & 1u) fb_set(fb, 39, y);
            }
        } else {
            max7219_set_intensity(0x02);
        }
    } else if (id == SHOW_NEKO) {
        s_next_ms = now_ms + 16u; // 60 FPS Q8 chibi cat walk
        neko_x_q8 += 24;
        if ((neko_x_q8 >> 8) > W) neko_x_q8 = -8 * 256;
        int nx = (int)(neko_x_q8 >> 8);
        uint8_t frame = ((s_tick / 16u) & 3u) == 3u ? 1u : 0u;
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 8; c++) {
                if (NEKO_SPRITE[frame][r] & (0x80u >> c)) fb_set(fb, nx + c, 1 + r);
            }
        }
        int tail_y = SINE_32[(s_tick >> 1) & 31u] > 3 ? 4 : 5;
        fb_set(fb, nx - 1, 5);
        fb_set(fb, nx - 2, tail_y);
    } else if (id == SHOW_SWASTK) {
        s_next_ms = now_ms + 32u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
        draw_8x8_at(fb, 16, SPRITE_SWASTIK);
        int w = (int)((s_tick / 2u) % 14u);
        fb_set(fb, 13 - w, 2); fb_set(fb, 13 - w, 5);
        fb_set(fb, 26 + w, 2); fb_set(fb, 26 + w, 5);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } else if (id == SHOW_OM) {
        s_next_ms = now_ms + 32u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
        draw_8x8_at(fb, 16, SPRITE_OM);
        int w = (int)((s_tick / 2u) % 10u);
        fb_set(fb, 14 - w, 3); fb_set(fb, 14 - w, 4);
        fb_set(fb, 25 + w, 3); fb_set(fb, 25 + w, 4);
        draw_8x8_at(fb, 1,  SPRITE_DIYA[(s_tick / 4u) & 3u]);
        draw_8x8_at(fb, 31, SPRITE_DIYA[((s_tick / 4u) + 2u) & 3u]);
    } else if (id == SHOW_JAGNT) {
        s_next_ms = now_ms + 32u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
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
    } else if (id == SHOW_TRISHL) {
        s_next_ms = now_ms + 32u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
        draw_8x8_at(fb, 16, SPRITE_TRISHUL);
        int w = (int)((s_tick / 2u) % 14u);
        fb_set(fb, 14 - w, 2); fb_set(fb, 14 - w, 5);
        fb_set(fb, 25 + w, 2); fb_set(fb, 25 + w, 5);
    } else if (id == SHOW_DIYA) {
        s_next_ms = now_ms + 40u;
        max7219_set_intensity((uint8_t)(2 + (SINE_32[(s_tick / 2u) & 31u] >> 1)));
        for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
            draw_8x8_at(fb, m * 8, SPRITE_DIYA[((s_tick / 3u) + m) & 3u]);
        }
    } else {
        s_next_ms = now_ms + 40u;
        max7219_set_intensity(BREATH_32[(s_tick / 2u) & 31u]);
        for (int i = 0; i < 20; i++) fb_set(fb, (int)(next_rng() % W), (int)(next_rng() % H));
    }

    max7219_flush(fb);
}
```

## `src/hw_selftest.h`

```c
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

// Nominal measured centers from v2 hardware bring-up
#define NOM_K1_MENU   27
#define NOM_K1_AUTO   558
#define NOM_K1_DOWN   1300
#define NOM_K2_POWER  25
#define NOM_K2_UP     558
#define NOM_K2_INPUT  1285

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
    sleep_ms(10);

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
    sleep_ms(10);
    return match;
}

static void show_step(const char *label, uint32_t hold_ms) {
    max7219_draw_text(label);
    sleep_ms(hold_ms);
}

static void scroll_once(const char *msg, uint32_t step_ms) {
    int total = (int)strlen(msg) * 6;
    for (int x = 0; x < total; x++) {
        max7219_scroll_text_step(msg, x);
        sleep_ms(step_ms);
    }
}

hw_selftest_report_t hw_selftest_run(void) {
    hw_selftest_report_t rep = {0};
    char buf[16];

    printf("\n========================================\n");
    printf("  ENGINEERING / FACTORY SELF-TEST MODE\n");
    printf("========================================\n");

    // 0. Boot / Watchdog reset cause
    max7219_set_intensity(0x02);
    bool wd_reboot = watchdog_caused_reboot();
    show_step(wd_reboot ? "RST:WD" : "RST:PW", 1200);
    printf("[INFO] Reset cause: %s\n", wd_reboot ? "WATCHDOG" : "POWER-ON/RESET");

    // 1. Display segment sweep + Brightness levels (1.2s each with exact value)
    for (int m = 0; m < MAX7219_NUM_MODULES; m++) {
        uint8_t fb[MAX7219_NUM_MODULES][8] = {0};
        memset(fb[m], 0xFF, 8);
        max7219_flush(fb);
        sleep_ms(120);
    }

    static const uint8_t BRT_STEPS[] = {0, 1, 3, 6, 10, 15, 6, 2};
    for (unsigned i = 0; i < sizeof(BRT_STEPS); i++) {
        uint8_t b = BRT_STEPS[i];
        max7219_set_intensity(b);
        snprintf(buf, sizeof(buf), "BRT %02u", b);
        show_step(buf, 1200);
        printf("[DISP] Brightness level %02u/15\n", b);
    }
    max7219_set_intensity(0x02);

    // 2. DS3231 RTC live tick (3s) + Temp + OSF
    ds3231_state_t rtc = {0};
    rep.rtc_ok = ds3231_read_state(&rtc);
    rep.rtc_osf = rtc.osf;
    if (rep.rtc_ok) {
        for (int t = 0; t < 3; t++) {
            (void)ds3231_read_state(&rtc);
            snprintf(buf, sizeof(buf), "%02u:%02u", rtc.min, rtc.sec);
            show_step(buf, 1000);
        }
        int16_t q2 = rtc.temp_c_q2;
        bool neg = (q2 < 0);
        int16_t abs_q2 = neg ? (int16_t)(-q2) : q2;
        int t_whole = abs_q2 / 4;
        int t_frac  = ((abs_q2 % 4) * 25 + 5) / 10;
        snprintf(buf, sizeof(buf), "T:%s%02d.%d", neg ? "-" : "", t_whole, t_frac);
        show_step(buf, 1200);
        show_step(rtc.osf ? "OSF: 1" : "OSF: 0", 1200);
        printf("[PASS] DS3231: 20%02u-%02u-%02u %02u:%02u:%02u | %s%d.%02dC | OSF=%u\n",
               rtc.year, rtc.month, rtc.date, rtc.hour, rtc.min, rtc.sec,
               neg ? "-" : "", t_whole, (abs_q2 % 4) * 25, rtc.osf ? 1u : 0u);
    } else {
        printf("[FAIL] DS3231: No ACK\n");
        show_step("RTC ER", 1500);
    }

    // 3. AT24C32 EEPROM check
    rep.eeprom_ok = eeprom_selftest();
    printf("[%s] AT24C32 EEPROM (0x57)\n", rep.eeprom_ok ? "PASS" : "FAIL");
    show_step(rep.eeprom_ok ? "EEP OK" : "EEP ER", 1200);

    // 4. USB 5V sense (GP22) live 4s window + SQW (GP23) + ENG strap (GP20)
    rep.usb_present = power_mgr_usb_present();
    rep.strap_eng = power_mgr_diag_strap_active();
    bool prev_usb = rep.usb_present;
    for (int i = 0; i < 40; i++) {
        bool u = power_mgr_usb_present();
        if (u != prev_usb) {
            power_mgr_buzzer_chirp(40);
            prev_usb = u;
        }
        rep.usb_present = u;
        max7219_draw_text(u ? "USB:ON" : "USB:OF");
        sleep_ms(100);
    }
    show_step(power_mgr_rtc_sqw_level() ? "SQW: 1" : "SQW: 0", 1000);
    show_step(rep.strap_eng ? "STP:LO" : "STP:HI", 1000);

    // 5. Active buzzer 2-tone check
    power_mgr_buzzer_chirp(45);
    sleep_ms(60);
    power_mgr_buzzer_chirp(75);
    show_step("BUZ OK", 1000);

    // 6. Optional manual IP5306 KEY (GP7) trigger window (3s: press AUTO to fire)
    show_step("K7:AUT", 100);
    for (int i = 0; i < 300; i++) {
        uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
        if (keypad_decode_key1(r1, KEY1_IDLE) == KEY1_AUTO) {
            power_mgr_buzzer_chirp(25);
            power_mgr_ip5306_pulse(IP5306_KEY_PULSE_MS);
            show_step("GP7 OK", 1000);
            break;
        }
        sleep_ms(10);
    }

    // 7. Keypad ADC + Deviation test (12s window, press all 6 keys)
    uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
    uint16_t r2 = keypad_adc_read_raw(KEY2_ADC_CH);
    rep.keys_idle_ok = (r1 >= ADC_THRESH_IDLE_MIN) && (r2 >= ADC_THRESH_IDLE_MIN);
    snprintf(buf, sizeof(buf), "I:%04u", r1);
    show_step(buf, 1000);

    uint8_t mask = 0;
    key1_id_t st1 = KEY1_IDLE, c1 = KEY1_IDLE;
    key2_id_t st2 = KEY2_IDLE, c2 = KEY2_IDLE;
    uint8_t cnt1 = 0, cnt2 = 0;

    show_step("KEYS ?", 100);
    absolute_time_t deadline = make_timeout_time_ms(12000);

    while (mask != 0x3Fu && !time_reached(deadline)) {
        r1 = keypad_adc_read_raw(KEY1_ADC_CH);
        r2 = keypad_adc_read_raw(KEY2_ADC_CH);
        key1_id_t k1 = keypad_decode_key1(r1, st1);
        key2_id_t k2 = keypad_decode_key2(r2, st2);

        if (k1 != st1) {
            if (k1 == c1 && ++cnt1 >= 3) {
                st1 = k1; cnt1 = 0;
                if (st1 != KEY1_IDLE) {
                    int nom = (st1 == KEY1_MENU) ? NOM_K1_MENU :
                              (st1 == KEY1_AUTO) ? NOM_K1_AUTO : NOM_K1_DOWN;
                    int dev = (int)r1 - nom;
                    uint8_t bit = (uint8_t)(1u << (st1 - 1));
                    if (!(mask & bit)) {
                        mask |= bit;
                        power_mgr_buzzer_chirp(25);
                    }
                    printf("  KEY1 %s: raw=%u dev=%+d\n", keypad_key1_name(st1), r1, dev);
                    snprintf(buf, sizeof(buf), "%c:%04u", keypad_key1_name(st1)[0], r1);
                    show_step(buf, 650);
                    snprintf(buf, sizeof(buf), "DV:%+d", dev);
                    show_step(buf, 650);
                }
            } else if (k1 != c1) { c1 = k1; cnt1 = 1; }
        } else { cnt1 = 0; }

        if (k2 != st2) {
            if (k2 == c2 && ++cnt2 >= 3) {
                st2 = k2; cnt2 = 0;
                if (st2 != KEY2_IDLE) {
                    int nom = (st2 == KEY2_POWER) ? NOM_K2_POWER :
                              (st2 == KEY2_UP)    ? NOM_K2_UP : NOM_K2_INPUT;
                    int dev = (int)r2 - nom;
                    uint8_t bit = (uint8_t)(1u << (st2 + 2));
                    if (!(mask & bit)) {
                        mask |= bit;
                        power_mgr_buzzer_chirp(25);
                    }
                    printf("  KEY2 %s: raw=%u dev=%+d\n", keypad_key2_name(st2), r2, dev);
                    snprintf(buf, sizeof(buf), "%c:%04u", keypad_key2_name(st2)[0], r2);
                    show_step(buf, 650);
                    snprintf(buf, sizeof(buf), "DV:%+d", dev);
                    show_step(buf, 650);
                }
            } else if (k2 != c2) { c2 = k2; cnt2 = 1; }
        } else { cnt2 = 0; }

        sleep_ms(10);
    }

    rep.keys_all_pressed = (mask == 0x3Fu);
    show_step(rep.keys_all_pressed ? "KEY OK" : "KEYPRT", 1000);

    // 8. Final Summary
    bool all_ok = rep.rtc_ok && !rep.rtc_osf && rep.eeprom_ok && rep.keys_idle_ok;
    if (all_ok) {
        power_mgr_buzzer_chirp(40);
        sleep_ms(40);
        power_mgr_buzzer_chirp(80);
        scroll_once("  ALL OK - RTC EEP KEY USB PASS   ", 40);
        show_step("ALL OK", 2000);
    } else {
        power_mgr_buzzer_chirp(250);
        scroll_once("  CHECK FAIL - SEE ENG LOG   ", 40);
        show_step("CHECK!", 2000);
    }

    return rep;
}
```

## `src/font_bold7x8.h`

```c
#ifndef FONT_BOLD7X8_H
#define FONT_BOLD7X8_H

#include <stdint.h>

// Full-height 7x8 thick clock digits (2-pixel strokes, bit0=top .. bit7=bottom)
const uint8_t *font_bold7x8_digit(uint8_t digit);

// 4x5 'A' / 'P' glyph for Module [0] AM/PM indicator (bits 0..4)
const uint8_t *font_bold7x8_ampm(char ch);

#endif // FONT_BOLD7X8_H
```

## `src/font_bold7x8.c`

```c
#include "font_bold7x8.h"
#include <stddef.h>

static const uint8_t DIGITS_7X8[10][7] = {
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

static const uint8_t GLYPH_A[4] = {0x1E, 0x05, 0x05, 0x1E}; // 4x5 'A'
static const uint8_t GLYPH_P[4] = {0x1F, 0x05, 0x05, 0x02}; // 4x5 'P'
static const uint8_t GLYPH_SP[4] = {0x00, 0x00, 0x00, 0x00};

const uint8_t *font_bold7x8_digit(uint8_t digit) {
    if (digit > 9) return NULL;
    return DIGITS_7X8[digit];
}

const uint8_t *font_bold7x8_ampm(char ch) {
    if (ch == 'A') return GLYPH_A;
    if (ch == 'P') return GLYPH_P;
    return GLYPH_SP;
}
```

## `src/font_5x7.h`

```c
#ifndef FONT_5X7_H
#define FONT_5X7_H

#include <stdint.h>

// Returns 5 column bytes (bit0 = top row, bit6 = bottom row) for ASCII 0x20..0x5F
const uint8_t *font5x7_get_cols(char ch);

// Returns trimmed proportional width (3 for space, 1..5 otherwise) and pointer to first non-empty col
uint8_t font5x7_get_glyph(char ch, const uint8_t **out_cols);

// Measures total pixel width of text using proportional widths + 1 px inter-glyph gap
int font5x7_measure_text(const char *text);

#endif // FONT_5X7_H
```

## `src/font_5x7.c`

```c
#include "font_5x7.h"
#include <stddef.h>

typedef struct {
    char ch;
    uint8_t cols[5];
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
    {':',  {0x00, 0x36, 0x36, 0x00, 0x00}},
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

const uint8_t *font5x7_get_cols(char ch) {
    for (unsigned i = 0; i < sizeof(FONT_TABLE) / sizeof(FONT_TABLE[0]); i++) {
        if (FONT_TABLE[i].ch == ch) {
            return FONT_TABLE[i].cols;
        }
    }
    return FONT_TABLE[0].cols;
}

uint8_t font5x7_get_glyph(char ch, const uint8_t **out_cols) {
    const uint8_t *cols = font5x7_get_cols(ch);
    if (ch == ' ') {
        if (out_cols) *out_cols = cols;
        return 3u;
    }
    int first = 0;
    while (first < 5 && cols[first] == 0x00) first++;
    int last = 4;
    while (last >= first && cols[last] == 0x00) last--;
    if (first > last) {
        if (out_cols) *out_cols = cols;
        return 3u;
    }
    if (out_cols) *out_cols = &cols[first];
    return (uint8_t)(last - first + 1);
}

int font5x7_measure_text(const char *text) {
    if (!text || text[0] == '\0') return 0;
    int width = 0;
    for (int i = 0; text[i] != '\0'; i++) {
        if (i > 0) width += 1;
        width += (int)font5x7_get_glyph(text[i], NULL);
    }
    return width;
}
```

