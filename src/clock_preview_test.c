#include "config.h"
#include "ds3231.h"
#include "font_bold7x8.h"
#include "max7219.h"
#include "power_mgr.h"
#include "pico/stdlib.h"
#include <stdbool.h>
#include <stdint.h>

static void set_px(uint8_t mod_fb[8], int col, int row) {
    if (col >= 0 && col < 8 && row >= 0 && row < 8) {
        mod_fb[row] |= (uint8_t)(0x80u >> col);
    }
}

static void draw_digit_7x8(uint8_t mod_fb[8], int start_col, uint8_t digit) {
    const uint8_t *cols = font_bold7x8_digit(digit);
    if (!cols) return;
    for (int c = 0; c < 7; c++) {
        for (int r = 0; r < 8; r++) {
            if (cols[c] & (1u << r)) {
                set_px(mod_fb, start_col + c, r);
            }
        }
    }
}

static void render_clock_view(uint8_t hr24, uint8_t min, bool colon_on,
                              bool usb_ok, bool al1_on, bool al2_on) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    // 12H conversion
    bool is_pm = (hr24 >= 12);
    uint8_t hr12 = hr24 % 12;
    if (hr12 == 0) hr12 = 12;

    // Module [0]: A/P (top-left), AC/BAT (top-right), AL1/AL2 (bottom)
    const uint8_t *ap = font_bold7x8_ampm(is_pm ? 'P' : 'A');
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 5; r++) {
            if (ap[c] & (1u << r)) set_px(fb[0], c, r);
        }
    }
    // Power indicator at top-right (cols 6..7, rows 1..2 steady if USB, hollow if BAT)
    if (usb_ok) {
        set_px(fb[0], 6, 1); set_px(fb[0], 7, 1);
        set_px(fb[0], 6, 2); set_px(fb[0], 7, 2);
    } else {
        set_px(fb[0], 6, 0); set_px(fb[0], 7, 0);
        set_px(fb[0], 6, 3); set_px(fb[0], 7, 3);
    }
    // Alarm indicators on bottom rows 6..7
    if (al1_on) {
        set_px(fb[0], 0, 6); set_px(fb[0], 1, 6); set_px(fb[0], 2, 6);
        set_px(fb[0], 0, 7); set_px(fb[0], 1, 7); set_px(fb[0], 2, 7);
    }
    if (al2_on) {
        set_px(fb[0], 5, 6); set_px(fb[0], 6, 6); set_px(fb[0], 7, 6);
        set_px(fb[0], 5, 7); set_px(fb[0], 6, 7); set_px(fb[0], 7, 7);
    }

    // Module [1]: Hour tens (cols 0..6) + space (col 7)
    if (hr12 >= 10) {
        draw_digit_7x8(fb[1], 0, hr12 / 10);
    }

    // Module [2]: Hour ones (cols 0..6) + Colon left (col 7)
    draw_digit_7x8(fb[2], 0, hr12 % 10);
    if (colon_on) {
        set_px(fb[2], 7, 1); set_px(fb[2], 7, 2);
        set_px(fb[2], 7, 5); set_px(fb[2], 7, 6);
    }

    // Module [3]: Colon right (col 0) + Minute tens (cols 1..7)
    if (colon_on) {
        set_px(fb[3], 0, 1); set_px(fb[3], 0, 2);
        set_px(fb[3], 0, 5); set_px(fb[3], 0, 6);
    }
    draw_digit_7x8(fb[3], 1, min / 10);

    // Module [4]: Space (col 0) + Minute ones (cols 1..7)
    draw_digit_7x8(fb[4], 1, min % 10);

    max7219_flush(fb);
}

int main(void) {
    power_mgr_init(); // GP7/GP8 LOW (silent)
    stdio_init_all();

    max7219_init(0x00); // Lowest brightness for night preview
    rtc_i2c_init();

    bool colon = true;
    while (true) {
        ds3231_state_t rtc = {0};
        if (ds3231_read_state(&rtc)) {
            render_clock_view(rtc.hour, rtc.min, colon,
                              power_mgr_usb_present(), true, false);
        } else {
            render_clock_view(12, 0, colon,
                              power_mgr_usb_present(), false, false);
        }
        colon = !colon;
        sleep_ms(500);
    }
}
