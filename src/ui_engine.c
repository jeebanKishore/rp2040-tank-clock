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
#include "pet_engine.h"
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
    VIEW_PET,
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

// 4x4 crisp A / P glyphs for Module [0] when rows 4..7 are used by alarm badge
static const uint8_t AMPM_4X4[2][4] = {
    {0x06, 0x09, 0x0F, 0x09}, // A: .##. / #..# / #### / #..#
    {0x0E, 0x0A, 0x0E, 0x08}, // P: ###. / #.#. / ###. / #...
};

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

static void send_pet_cmd(shared_state_t *shared, spin_lock_t *lock, const pet_state_t *pet) {
    uint32_t irq = spin_lock_blocking(lock);
    uint8_t next = (uint8_t)((shared->cmd_head + 1u) % CORE_CMD_QUEUE_SIZE);
    if (next != shared->cmd_tail) {
        shared->cmd_q[shared->cmd_head].cmd = CORE_CMD_SAVE_PET;
        if (pet) shared->cmd_q[shared->cmd_head].pet = *pet;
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
        if (EXT_GET_AMPM_ICON(st->ext)) {
            bool is_pm = (st->hour >= 12);
            bool anim_ok = st->usb_present && !(EXT_GET_SMART(st->ext) && is_night_window(st->hour, st->min));
            int ry = any_alarm ? 0 : 1;
            if (!is_pm) {
                /* Sun (AM): solid center dot + 4 rays alternating '+' and 'X' */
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
                /* Moon (PM): simple 3x3 hollow rectangle */
                for (int c = 5; c <= 7; c++) {
                    set_px(fb[0], c, ry);
                    set_px(fb[0], c, ry + 2);
                }
                set_px(fb[0], 5, ry + 1);
                set_px(fb[0], 7, ry + 1);
            }
            if (!any_alarm) {
                if (show_tmr_bar) {
                    uint32_t total_ms = tmr_set_sec * 1000u;
                    int lit = (int)((tmr_rem_ms * 8u + total_ms - 1u) / total_ms);
                    if (lit > 8) lit = 8;
                    for (int c = 0; c < lit; c++) set_px(fb[0], c, 6);
                }
            } else {
                if (show_tmr_bar && (((now_ms / 2000u) & 1u) != 0) && st->alarm_ringing == 0) {
                    uint32_t total_ms = tmr_set_sec * 1000u;
                    int lit = (int)((tmr_rem_ms * 8u + total_ms - 1u) / total_ms);
                    if (lit > 8) lit = 8;
                    for (int c = 0; c < lit; c++) set_px(fb[0], c, 6);
                } else {
                    draw_bell_alarm_badge_4h(fb, 0, 4, st, now_ms, blink_on);
                }
            }
        } else if (!any_alarm) {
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

// Core 1 UI state (split into init + single-frame step for both RP2040 & WASM 1:1 simulator)
static ui_snapshot_t st;
static ui_screen_t screen = VIEW_CLOCK;
static uint8_t top_idx = 0, sub_idx = 0, edit_field = 0, rst_idx = 0;
static uint32_t rst_hold_start_ms = 0;
static bool     rst_holding = false;
static uint32_t rst_done_until_ms = 0;
static uint8_t ed_h = 12, ed_m = 0, ed_y = 26, ed_mo = 12, ed_d = 18;
static clock_settings_t ed_cfg;
static ext_settings_t ed_ext;
static uint32_t input_hold_start_ms = 0;
static bool input_hold_fired = false;
static uint32_t lock_hud_until_ms = 0;
static const char *lock_hud_str = STR_LOCKED;
static uint32_t cancel_hud_until_ms = 0;
static bool sunrise_active = false;
static uint32_t peek_until_ms = 0;
static uint32_t shimmer_start_ms = 0;
static uint8_t  last_shimmer_hr = 0xFF;
static uint32_t lp_pulse_until_ms = 0;
static const uint16_t QT_PRESETS_SEC[5] = {300u, 600u, 900u, 1500u, 2700u};
static bool     qt_active = false;
static uint8_t  qt_idx = 0;
static uint32_t qt_commit_ms = 0;
static char     qt_buf[12];
static bool     show_shuffle = false;
static uint32_t next_shuffle_ms = 0;
static uint32_t shuffle_hud_until_ms = 0;
static bool     show_sfx = false;
static uint32_t sfx_hud_until_ms = 0;

static uint32_t tmr_set_sec = 300u, tmr_rem_ms = 300000u, tmr_last_ms = 0;
static uint32_t tmr_done_ms = 0;
static bool tmr_run = false, tmr_done = false;
static uint32_t sw_elap_ms = 0, sw_last_ms = 0;
static bool sw_run = false;

static game_id_t active_game = GAME_SNAKE;
static uint16_t  game_session_best = 0;
static show_id_t active_show = SHOW_RAIN;

static int8_t cur_d[4] = {-1, -1, -1, -1};
static int8_t old_d[4] = {-1, -1, -1, -1};
static uint8_t slide_step[4] = {0, 0, 0, 0};
static anim_tween_t digit_tw[4];

static brt_fader_t fader = { .cur = 0, .target = 0, .step_ms = 20, .next_ms = 0, .pending_shutdown = false };
static uint32_t next_tmr_beep_ms = 0;

static bool prev_usb = true, disp_sleep = false, user_sleep = false, first_frame = true;
static uint32_t bat_start_ms = 0, bat_wake_until_ms = 0, last_input_ms = 0;
static uint32_t usb_anim_start_ms = 0;
static uint8_t  usb_anim_kind = 0;
static uint32_t brt_hud_until_ms = 0, brt_save_at_ms = 0, saved_hud_until_ms = 0;
static uint32_t snooze_hud_until_ms = 0, off_hud_until_ms = 0;
static uint32_t al_eta_until_ms = 0, snz_off_until_ms = 0;
static char     al_eta_buf[20];
static uint32_t pwr_stop_start_ms = 0;
static bool pwr_stopping = false;
static bool brt_dirty = false;
static int8_t b_cur_t = -1, b_old_t = -1, b_cur_o = 1, b_old_o = 1;
static uint8_t b_step_t = 0, b_step_o = 0;
static uint32_t b_slide_start_t_ms = 0, b_slide_start_o_ms = 0;
static const char *menu_old_str = NULL, *menu_new_str = NULL;
static char slide_old_buf[64], slide_new_buf[64];
static uint8_t menu_slide_step = 0;
static int8_t menu_slide_dir = 1;
static uint32_t menu_slide_start_ms = 0;
static uint32_t next_anim_ms = 0, next_emi_ms = 0;
static uint8_t  info_page = 0;
static uint32_t info_enter_ms = 0;
static uint32_t info_banner_until_ms = 0;
static const char *info_banner_str = NULL;
static uint8_t  sys_page = 0;
static ui_screen_t info_ret_screen = VIEW_CLOCK;
static uint32_t sky_enter_ms = 0;
static int8_t   sky_hr_off = 0;
static ui_screen_t sky_ret_screen = VIEW_CLOCK;
static ui_screen_t reboot_ret_screen = VIEW_CLOCK;
static bool     power_reboot_armed = false;
static uint32_t power_reboot_start_ms = 0;
static bool     reboot_holding = false;
static uint32_t reboot_hold_start_ms = 0;
static uint32_t reboot_hud_until_ms = 0;
static uint8_t  wave_frame = 0;
static uint8_t  active_mod_brt[MAX7219_NUM_MODULES] = {0x01, 0x01, 0x01, 0x01, 0x01};
static pet_state_t pet_ed;
static pet_action_t pet_act = PET_ACT_NONE;
static uint32_t pet_hold_start_ms = 0;
static bool pet_hold_armed = false;
static bool pet_hold_swallow = false;
static bool swallow = false;
static ui_screen_t press_origin = VIEW_CLOCK;
static ui_screen_t prev_screen = VIEW_CLOCK;
static uint32_t clock_left_ms = 0;
static bool clock_resnap = false;
static odo_row_t edit_odo, tmr_odo;
static bool edit_odo_init = false, tmr_odo_init = false;
static int8_t edit_dir = 1;
static uint32_t last_rep_ms = 0;
static uint8_t prev_edit_field = 0xFF;
static uint16_t menu_slide_dur = ODO_MENU_DUR_MS;
static uint32_t fx_t0[4];
static uint16_t fx_dur[4];
static uint8_t fx_cur[4];
static uint32_t fx_seed = 1u;

void ui_engine_init_ctx(shared_state_t *shared, spin_lock_t *lock) {
    memset(&st, 0, sizeof(st));
    {
        uint32_t irq0 = spin_lock_blocking(lock);
        st = shared->snap;
        spin_unlock(lock, irq0);
    }
    uint8_t init_b = st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS;
    font_bold7x8_set_style((uint8_t)EXT_GET_FONT(st.ext));
    font5x7_set_style((uint8_t)EXT_GET_FONT(st.ext));
    max7219_init(init_b);

    screen = VIEW_CLOCK;
    top_idx = 0; sub_idx = 0; edit_field = 0; rst_idx = 0;
    rst_hold_start_ms = 0; rst_holding = false; rst_done_until_ms = 0;
    ed_h = 12; ed_m = 0; ed_y = 26; ed_mo = 12; ed_d = 18;
    memset(&ed_cfg, 0, sizeof(ed_cfg));
    memset(&ed_ext, 0, sizeof(ed_ext));
    input_hold_start_ms = 0; input_hold_fired = false;
    lock_hud_until_ms = 0; lock_hud_str = STR_LOCKED; cancel_hud_until_ms = 0;
    sunrise_active = false; peek_until_ms = 0; shimmer_start_ms = 0;
    last_shimmer_hr = 0xFF; lp_pulse_until_ms = 0;
    qt_active = false; qt_idx = 0; qt_commit_ms = 0; memset(qt_buf, 0, sizeof(qt_buf));
    show_shuffle = false; next_shuffle_ms = 0; shuffle_hud_until_ms = 0;
    show_sfx = false; sfx_hud_until_ms = 0;
    tmr_set_sec = 300u; tmr_rem_ms = 300000u; tmr_last_ms = 0; tmr_done_ms = 0;
    tmr_run = false; tmr_done = false;
    sw_elap_ms = 0; sw_last_ms = 0; sw_run = false;
    active_game = GAME_SNAKE; game_session_best = 0; active_show = SHOW_RAIN;
    for (int i = 0; i < 4; i++) { cur_d[i] = -1; old_d[i] = -1; slide_step[i] = 0; }
    memset(digit_tw, 0, sizeof(digit_tw));
    fader = (brt_fader_t){ .cur = 0, .target = 0, .step_ms = 20, .next_ms = 0, .pending_shutdown = false };
    next_tmr_beep_ms = 0;
    prev_usb = true; disp_sleep = false; user_sleep = false; first_frame = true;
    bat_start_ms = 0; bat_wake_until_ms = 0; last_input_ms = 0;
    usb_anim_start_ms = 0; usb_anim_kind = 0;
    brt_hud_until_ms = 0; brt_save_at_ms = 0; saved_hud_until_ms = 0;
    snooze_hud_until_ms = 0; off_hud_until_ms = 0;
    al_eta_until_ms = 0; snz_off_until_ms = 0; memset(al_eta_buf, 0, sizeof(al_eta_buf));
    pwr_stop_start_ms = 0; pwr_stopping = false; brt_dirty = false;
    b_cur_t = -1; b_old_t = -1; b_cur_o = 1; b_old_o = 1;
    b_step_t = 0; b_step_o = 0; b_slide_start_t_ms = 0; b_slide_start_o_ms = 0;
    menu_old_str = NULL; menu_new_str = NULL;
    memset(slide_old_buf, 0, sizeof(slide_old_buf));
    memset(slide_new_buf, 0, sizeof(slide_new_buf));
    menu_slide_step = 0; menu_slide_dir = 1; menu_slide_start_ms = 0;
    next_anim_ms = 0; next_emi_ms = 0;
    info_page = 0; info_enter_ms = 0; info_banner_until_ms = 0; info_banner_str = NULL;
    sys_page = 0; info_ret_screen = VIEW_CLOCK;
    sky_enter_ms = 0; sky_hr_off = 0; sky_ret_screen = VIEW_CLOCK;
    reboot_ret_screen = VIEW_CLOCK; power_reboot_armed = false; power_reboot_start_ms = 0;
    reboot_holding = false; reboot_hold_start_ms = 0; reboot_hud_until_ms = 0;
    wave_frame = 0;
    for (int m = 0; m < MAX7219_NUM_MODULES; m++) active_mod_brt[m] = 0x01;
    pet_ed = st.pet; pet_act = PET_ACT_NONE;
    pet_hold_start_ms = 0; pet_hold_armed = false; pet_hold_swallow = false;
    swallow = false; press_origin = VIEW_CLOCK; prev_screen = VIEW_CLOCK;
    clock_left_ms = 0; clock_resnap = false;
    memset(&edit_odo, 0, sizeof(edit_odo)); memset(&tmr_odo, 0, sizeof(tmr_odo));
    edit_odo_init = false; tmr_odo_init = false;
    edit_dir = 1; last_rep_ms = 0; prev_edit_field = 0xFF;
    menu_slide_dur = ODO_MENU_DUR_MS;
    memset(fx_t0, 0, sizeof(fx_t0)); memset(fx_dur, 0, sizeof(fx_dur));
    memset(fx_cur, 0, sizeof(fx_cur)); fx_seed = 1u;
}

bool ui_engine_step_once(shared_state_t *shared, spin_lock_t *lock, uint32_t now_ms) {
    static const char *const TOP_MENU[10]  = {
        STR_MENU_ALARMS, STR_MENU_TIMER, STR_MENU_STOPWATCH,
        STR_MENU_GAMES, STR_MENU_SHOWS, STR_MENU_PC_STATS,
        STR_MENU_INFO, STR_MENU_SKY, STR_MENU_PET, STR_MENU_SETTINGS
    };
    static const char *const SUB_ALRMS[4]  = {
        STR_SUB_ALARM1, STR_SUB_ALARM2, STR_SUB_ALARM3, STR_SUB_CHIME
    };
    static const char *const SUB_GAMES[GAME_COUNT]  = {
        STR_GAME_SNAKE, STR_GAME_JUMP, STR_GAME_PONG,
        STR_GAME_BREAKOUT, STR_GAME_SPACE, STR_GAME_DINO,
        STR_GAME_RACE, STR_GAME_TETRIS, STR_GAME_TANK,
        STR_GAME_GAP, STR_GAME_FROGGER
    };
    static const char *const SUB_SHOW[SHOW_COUNT + 1u] = {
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
        STR_SHOW_MOON,
        STR_SHOW_TRAIN, STR_SHOW_HEARTH, STR_SHOW_SNOW,
        STR_SHOW_LIGHTHOUSE, STR_SHOW_METEORS, STR_SHOW_AURORA,
        STR_SHOW_PLASMA, STR_SHOW_BOIDS, STR_SHOW_SONAR,
        STR_SHOW_LANTERNS, STR_SHOW_CANDLE, STR_SHOW_INCENSE,
        STR_SHOW_CITY, STR_SHOW_STORM, STR_SHOW_TIDE,
        STR_SHOW_MOON_SEA, STR_SHOW_DANDELION, STR_SHOW_PULSAR,
        STR_SHOW_EMBERS, STR_SHOW_POND, STR_SHOW_FOUNTAIN,
        STR_SHOW_HIGHWAY,
        STR_SHOW_AI_RACE, STR_SHOW_AI_TETRIS, STR_SHOW_AI_TANK,
        STR_SHOW_AI_GAP, STR_SHOW_AI_FROGGER,
        STR_SHOW_SOUND_WAVE,
        STR_SHOW_GRAPH_SIN, STR_SHOW_GRAPH_COS, STR_SHOW_GRAPH_TAN,
        STR_SHOW_GRAPH_LOG, STR_SHOW_GRAPH_EXP, STR_SHOW_GRAPH_PARA,
        STR_SHOW_GRAPH_SINC,
        STR_SHOW_RANDOM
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
            return disp_sleep;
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
                screen = VIEW_INFO; info_page = 0; info_enter_ms = now_ms + 1500u; info_ret_screen = VIEW_CLOCK;
                info_banner_str = "DATE"; info_banner_until_ms = now_ms + 1500u;
                snprintf(slide_old_buf, sizeof(slide_old_buf), "%02u:%02u", st.hour, st.min);
                snprintf(slide_new_buf, sizeof(slide_new_buf), "DATE");
                menu_old_str = slide_old_buf; menu_new_str = slide_new_buf;
                menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
            }
            else if (tap == BTN_UP) {
                screen = VIEW_INFO; info_page = 1; info_enter_ms = now_ms + 1500u; info_ret_screen = VIEW_CLOCK;
                info_banner_str = "TEMP"; info_banner_until_ms = now_ms + 1500u;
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
                        info_banner_until_ms = 0;
                        menu_old_str = INFO_LABELS[info_page];
                        info_page = (uint8_t)((info_page + 1u) % 5u);
                        info_enter_ms = now_ms;
                        menu_new_str = INFO_LABELS[info_page];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        info_banner_until_ms = 0;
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
                        top_idx = (uint8_t)((top_idx + 1u) % 10u);
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = TOP_MENU[top_idx];
                        top_idx = (uint8_t)((top_idx + 9u) % 10u);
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
                        else if (top_idx == 8) { pet_ed = st.pet; pet_ui_enter(&pet_ed, now_ms); pet_hold_armed = false; pet_hold_swallow = false; screen = VIEW_PET; }
                        else { screen = VIEW_SUB_SETUP; menu_old_str = TOP_MENU[9]; menu_new_str = SUB_SETUP[0]; menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS; }
                    }
                    break;

                case VIEW_PET:
                    if (btn == BTN_POWER) {
                        send_pet_cmd(shared, lock, &pet_ed);
                        send_audio_cue(shared, lock, AUDIO_CUE_BACK);
                        screen = VIEW_TOP_MENU;
                        menu_old_str = STR_MENU_PET;
                        menu_new_str = TOP_MENU[top_idx];
                        menu_slide_step = 1; menu_slide_dir = -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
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
                        sub_idx = (uint8_t)((sub_idx + 1u) % (SHOW_COUNT + 1u));
                        menu_new_str = SUB_SHOW[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = 1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_UP) {
                        menu_old_str = SUB_SHOW[sub_idx];
                        sub_idx = (uint8_t)((sub_idx + SHOW_COUNT) % (SHOW_COUNT + 1u));
                        menu_new_str = SUB_SHOW[sub_idx];
                        menu_slide_step = 1; menu_slide_dir = -1; menu_slide_start_ms = now_ms; menu_slide_dur = is_rep ? ODO_REPEAT_DUR_MS : ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        if (sub_idx == SHOW_COUNT) {
                            uint32_t rs = now_ms ^ ((uint32_t)st.sec << 8) ^ (uint32_t)st.min;
                            rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
                            show_id_t nxt = (show_id_t)(rs % SHOW_COUNT);
                            if (SHOW_COUNT > 1 && nxt == active_show) nxt = (show_id_t)((nxt + 1u) % SHOW_COUNT);
                            active_show = nxt;
                            show_shuffle = true;
                            shuffle_hud_until_ms = now_ms + 900u;
                            next_shuffle_ms = now_ms + 45000u;
                        } else {
                            active_show = (show_id_t)sub_idx;
                            show_shuffle = false;
                        }
                        menu_slide_step = 0;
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
                        show_sfx = false;
                        fader_set_target(&fader, (st.usb_present ? compute_usb_brightness(&st) : BAT_FIXED_BRIGHTNESS), 0, false, now_ms);
                        screen = VIEW_SUB_SHOW;
                    } else if (btn == BTN_INPUT) {
                        show_sfx = !show_sfx;
                        sfx_hud_until_ms = now_ms + 900u;
                        send_audio_cue(shared, lock, AUDIO_CUE_TICK);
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
                        uint8_t tune_f = (uint8_t)(mode_f + 1u);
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
                        else if (edit_field == mode_f) {
                            uint8_t next_m = (uint8_t)((AL_GET_MODE(*md) + delta + 4) % 4);
                            AL_SET_MODE(*md, next_m);
                        } else if (edit_field == tune_f) {
                            uint8_t next_t = (uint8_t)((AL_GET_TUNE(*md) + delta + (int)AL_TUNE_COUNT) % (int)AL_TUNE_COUNT);
                            AL_SET_TUNE(*md, next_t);
                            send_audio_cue(shared, lock, (audio_cue_t)(AUDIO_CUE_TUNE_0 + next_t));
                        }
                    } else if (btn == BTN_INPUT) {
                        uint8_t last_f = st.settings.fmt_24h ? 4u : 5u;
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
                        uint8_t tune_f = (uint8_t)(mode_f + 1u);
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
                        else if (edit_field == mode_f) {
                            uint8_t next_m = (uint8_t)((AL_GET_MODE(ed_ext.al3_mode) + delta + 4) % 4);
                            AL_SET_MODE(ed_ext.al3_mode, next_m);
                        } else if (edit_field == tune_f) {
                            uint8_t next_t = (uint8_t)((AL_GET_TUNE(ed_ext.al3_mode) + delta + (int)AL_TUNE_COUNT) % (int)AL_TUNE_COUNT);
                            AL_SET_TUNE(ed_ext.al3_mode, next_t);
                            send_audio_cue(shared, lock, (audio_cue_t)(AUDIO_CUE_TUNE_0 + next_t));
                        } else ed_ext.al3_gentle = (uint8_t)!ed_ext.al3_gentle;
                    } else if (btn == BTN_INPUT) {
                        uint8_t last_f = st.settings.fmt_24h ? 5u : 6u;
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
                        if (edit_field == 0) {
                            menu_old_str = ed_cfg.fmt_24h ? STR_FMT_24H : STR_FMT_12H;
                            ed_cfg.fmt_24h = (uint8_t)!ed_cfg.fmt_24h;
                            menu_new_str = ed_cfg.fmt_24h ? STR_FMT_24H : STR_FMT_12H;
                        } else {
                            uint8_t prev_ap = (uint8_t)EXT_GET_AMPM_ICON(ed_ext);
                            uint8_t next_ap = (uint8_t)(prev_ap ^ 1u);
                            EXT_SET_AMPM_ICON(ed_ext, next_ap);
                            menu_old_str = prev_ap ? STR_AP_ICON : STR_AP_TEXT;
                            menu_new_str = next_ap ? STR_AP_ICON : STR_AP_TEXT;
                        }
                        menu_slide_step = 1; menu_slide_dir = (btn == BTN_DOWN) ? 1 : -1;
                        menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                    } else if (btn == BTN_INPUT) {
                        if (edit_field == 0 && !ed_cfg.fmt_24h) {
                            edit_field = 1;
                            menu_old_str = STR_FMT_12H;
                            menu_new_str = EXT_GET_AMPM_ICON(ed_ext) ? STR_AP_ICON : STR_AP_TEXT;
                            menu_slide_step = 1; menu_slide_dir = 1;
                            menu_slide_start_ms = now_ms; menu_slide_dur = ODO_MENU_DUR_MS;
                        } else {
                            clock_settings_t out = st.settings;
                            out.fmt_24h = ed_cfg.fmt_24h;
                            st.settings.fmt_24h = out.fmt_24h;
                            send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &out);
                            if (!ed_cfg.fmt_24h) {
                                ext_settings_t out_ext = st.ext;
                                EXT_SET_AMPM_ICON(out_ext, EXT_GET_AMPM_ICON(ed_ext));
                                st.ext.smart_mode = out_ext.smart_mode;
                                send_ext_cmd(shared, lock, &out_ext);
                            }
                            send_audio_cue(shared, lock, AUDIO_CUE_CONFIRM);
                            saved_hud_until_ms = now_ms + SAVED_HUD_MS;
                            screen = VIEW_CLOCK;
                        }
                    }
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
            max7219_set_intensity(fader.cur);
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
                } else if (hud_active_until(&sfx_hud_until_ms, now_ms)) {
                    draw_or_scroll(show_sfx ? STR_SFX_ON : STR_SFX_OFF, now_ms);
                } else {
                    if (show_shuffle && (int32_t)(now_ms - next_shuffle_ms) >= 0) {
                        uint32_t rs = now_ms ^ ((uint32_t)st.sec << 8) ^ ((uint32_t)active_show << 16);
                        rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
                        show_id_t nxt = (show_id_t)(rs % SHOW_COUNT);
                        if (SHOW_COUNT > 1 && nxt == active_show) nxt = (show_id_t)((nxt + 1u) % SHOW_COUNT);
                        active_show = nxt;
                        ambient_shows_start(active_show, now_ms);
                        next_shuffle_ms = now_ms + 45000u;
                    }
                    ambient_shows_step(active_show, now_ms);
                    audio_cue_t sfx = ambient_shows_take_cue();
                    if (sfx != AUDIO_CUE_NONE && show_sfx && st.settings.sound_en &&
                        !(EXT_GET_SMART(st.ext) && is_night_window(st.hour, st.min))) {
                        send_audio_cue(shared, lock, sfx);
                    }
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
                if (info_banner_str && hud_active_until(&info_banner_until_ms, now_ms)) {
                    max7219_draw_text(info_banner_str);
                } else {
                    if (info_banner_str) {
                        info_banner_str = NULL;
                        info_enter_ms = now_ms;
                    }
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
                    uint32_t px_ms   = (s_scroll_speed == 1u) ? 52u   : (s_scroll_speed == 2u ? 20u  : APP_SCROLL_PX_MS);
                    uint32_t lead_ms = (s_scroll_speed == 1u) ? 1500u : (s_scroll_speed == 2u ? 500u : APP_SCROLL_LEAD_MS);
                    uint32_t tail_ms = (s_scroll_speed == 1u) ? 1500u : (s_scroll_speed == 2u ? 500u : APP_SCROLL_TAIL_MS);
                    int w = font5x7_measure_text(line);
                    uint32_t info_dur = (w <= 40) ? 4000u :
                                        (lead_ms + tail_ms + 2u * (uint32_t)(w - 40) * px_ms);
                    if (info_page == 0u) info_dur += 1500u;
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
                        if (sx >= 17 && sx <= 22 && sy >= 4) continue;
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

                /* Static human bust silhouette: 2-dot head (row 5), 6-dot shoulders (row 6), 4-dot base (row 7) */
                set_px(sfb[19 / 8], 19 % 8, 5);
                set_px(sfb[20 / 8], 20 % 8, 5);
                for (int bx = 17; bx <= 22; bx++) set_px(sfb[bx / 8], bx % 8, 6);
                for (int bx = 18; bx <= 21; bx++) set_px(sfb[bx / 8], bx % 8, 7);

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
            } else if (screen == VIEW_PET) {
                bool any_non_pwr_held = menu_held || input_held || down_held ||
                                        (keypad_decode_key1(st.adc_key1_raw, KEY1_IDLE) == KEY1_AUTO) ||
                                        (keypad_decode_key2(st.adc_key2_raw, KEY2_IDLE) == KEY2_UP);
                if (any_non_pwr_held) {
                    if (!pet_hold_armed) {
                        pet_hold_armed = true;
                        pet_hold_start_ms = now_ms;
                    } else if (!pet_hold_swallow && (uint32_t)(now_ms - pet_hold_start_ms) >= 2000u) {
                        pet_hold_swallow = true;
                        pet_ui_show_status(now_ms);
                        send_audio_cue(shared, lock, AUDIO_CUE_LONG_PRESS);
                    }
                } else {
                    pet_hold_armed = false;
                    pet_hold_swallow = false;
                }
                pet_act = PET_ACT_NONE;
                if (!pet_hold_swallow) {
                    if (tap == BTN_UP)         pet_act = PET_ACT_FEED;
                    else if (tap == BTN_DOWN)  pet_act = PET_ACT_PLAY;
                    else if (tap == BTN_AUTO)  pet_act = PET_ACT_CLEAN;
                    else if (tap == BTN_INPUT) pet_act = PET_ACT_MED_PET;
                    else if (tap == BTN_MENU)  pet_act = PET_ACT_LIGHTS;
                }
                uint32_t pet_ep = (uint32_t)days_since_2000(st.year, st.month, st.date) * 86400u +
                                  (uint32_t)st.hour * 3600u + (uint32_t)st.min * 60u + st.sec;
                bool pet_dirty = false;
                audio_cue_t pet_cue = AUDIO_CUE_NONE;
                pet_ui_step(&pet_ed, pet_act, now_ms, pet_ep, &pet_dirty, &pet_cue);
                if (pet_cue != AUDIO_CUE_NONE) send_audio_cue(shared, lock, pet_cue);
                if (pet_dirty) {
                    st.pet = pet_ed;
                    send_pet_cmd(shared, lock, &pet_ed);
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
                    draw_text_with_scrollbar(TOP_MENU[top_idx], top_idx, 10);
                } else {
                    draw_or_scroll(TOP_MENU[top_idx], now_ms);
                }
            } else if (screen == VIEW_SUB_ALRMS) {
                draw_or_scroll(SUB_ALRMS[sub_idx], now_ms);
            } else if (screen == VIEW_SUB_GAMES) {
                draw_or_scroll(SUB_GAMES[sub_idx], now_ms);
            } else if (screen == VIEW_SUB_SHOW) {
                if (font5x7_measure_text(SUB_SHOW[sub_idx]) <= 38) {
                    draw_text_with_scrollbar(SUB_SHOW[sub_idx], sub_idx, SHOW_COUNT + 1u);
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
                static const char *const AL_TUNES[AL_TUNE_COUNT] = {
                    STR_TUNE_RAMP, STR_TUNE_CASIO, STR_TUNE_SOS,
                    STR_TUNE_PULSE, STR_TUNE_GALLOP, STR_TUNE_URGENT
                };
                uint8_t time_max_f = st.settings.fmt_24h ? 2u : 3u;
                uint8_t mode_f     = st.settings.fmt_24h ? 3u : 4u;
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
                } else if (edit_field == mode_f) {
                    draw_or_scroll(AL_MODES[AL_GET_MODE(md)], now_ms);
                } else {
                    uint8_t ti = AL_GET_TUNE(md);
                    draw_or_scroll(AL_TUNES[(ti < AL_TUNE_COUNT) ? ti : 0u], now_ms);
                }
            } else if (screen == VIEW_EDIT_AL3) {
                static const char *const AL3_MODES[4] = {
                    STR_AL3_ALT_DAY, STR_AL3_WEEKLY, STR_AL3_ALT_WEEK, STR_AL3_MONTHLY
                };
                static const char *const AL_TUNES[AL_TUNE_COUNT] = {
                    STR_TUNE_RAMP, STR_TUNE_CASIO, STR_TUNE_SOS,
                    STR_TUNE_PULSE, STR_TUNE_GALLOP, STR_TUNE_URGENT
                };
                uint8_t time_max_f = st.settings.fmt_24h ? 2u : 3u;
                uint8_t mode_f     = st.settings.fmt_24h ? 3u : 4u;
                uint8_t tune_f     = (uint8_t)(mode_f + 1u);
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
                    draw_or_scroll(AL3_MODES[AL_GET_MODE(ed_ext.al3_mode)], now_ms);
                } else if (edit_field == tune_f) {
                    uint8_t ti = AL_GET_TUNE(ed_ext.al3_mode);
                    draw_or_scroll(AL_TUNES[(ti < AL_TUNE_COUNT) ? ti : 0u], now_ms);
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
                if (edit_field == 0) draw_or_scroll(ed_cfg.fmt_24h ? STR_FMT_24H : STR_FMT_12H, now_ms);
                else draw_or_scroll(EXT_GET_AMPM_ICON(ed_ext) ? STR_AP_ICON : STR_AP_TEXT, now_ms);
            } else if (screen == VIEW_EDIT_BRT) {
                if (ed_cfg.brightness == 0) draw_or_scroll(STR_AUTO_BRIGHT, now_ms);
                else { snprintf(line, sizeof(line), "BRIGHT %02u", ed_cfg.brightness); draw_or_scroll(line, now_ms); }
            } else if (screen == VIEW_EDIT_SND) {
                draw_or_scroll(ed_cfg.sound_en ? STR_SOUND_ON : STR_SOUND_OFF, now_ms);
            }
        }

        return disp_sleep;
}

// Core 1 main loop: 120 Hz active UI/rendering, 10 Hz when display is asleep.
void ui_engine_run(shared_state_t *shared, spin_lock_t *lock) {
    ui_engine_init_ctx(shared, lock);
    absolute_time_t next_frame = get_absolute_time();
    while (true) {
        uint32_t now_ms = to_ms_since_boot(get_absolute_time());
        bool asleep = ui_engine_step_once(shared, lock, now_ms);
        uint32_t frame_us = asleep ? APP_SLEEP_FRAME_US : APP_UI_FRAME_US;
        next_frame = delayed_by_us(next_frame, frame_us);
        absolute_time_t now_abs = get_absolute_time();
        if (absolute_time_diff_us(now_abs, next_frame) < 0) {
            next_frame = delayed_by_us(now_abs, frame_us);
        }
        sleep_until(next_frame);
    }
}
