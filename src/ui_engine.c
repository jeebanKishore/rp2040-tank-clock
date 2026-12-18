#include "ui_engine.h"
#include "config.h"
#include "font_5x7.h"
#include "font_bold7x8.h"
#include "hw_selftest.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <string.h>

#define BAT_SLEEP_DELAY_MS    4000u
#define BAT_KEY_WAKE_MS       5000u
#define EMI_REFRESH_MS        10000u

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
    VIEW_MENU_LIST,
    VIEW_EDIT_TIME,
    VIEW_EDIT_DATE,
    VIEW_EDIT_AL1,
    VIEW_EDIT_AL2,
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

static void set_px(uint8_t mod_fb[8], int col, int row) {
    if (col >= 0 && col < 8 && row >= 0 && row < 8) {
        mod_fb[row] |= (uint8_t)(0x80u >> col);
    }
}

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

static uint8_t compute_usb_brightness(const shared_state_t *st) {
    if (st->settings.brightness > 0) {
        return st->settings.brightness;
    }
    // AUTO: night dim 23:00..06:29 -> 0x01, daytime -> 0x06
    if (st->hour >= 23 || st->hour < 6 || (st->hour == 6 && st->min < 30)) {
        return 0x01;
    }
    return 0x06;
}

static ui_btn_t poll_keypad(uint32_t now_ms, bool *is_repeat) {
    static ui_btn_t stable = BTN_NONE, cand = BTN_NONE;
    static uint8_t cnt = 0;
    static uint32_t press_ms = 0, next_rep_ms = 0;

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

    if (raw_btn != stable) {
        if (raw_btn == cand) {
            if (++cnt >= 3) {
                stable = raw_btn;
                cnt = 0;
                press_ms = now_ms;
                next_rep_ms = now_ms + 450u;
                return stable;
            }
        } else {
            cand = raw_btn;
            cnt = 1;
        }
    } else {
        cnt = 0;
        if ((stable == BTN_UP || stable == BTN_DOWN) &&
            (int32_t)(now_ms - next_rep_ms) >= 0) {
            next_rep_ms = now_ms + 110u;
            *is_repeat = true;
            (void)press_ms;
            return stable;
        }
    }
    return BTN_NONE;
}

static void send_cmd(shared_state_t *shared, spin_lock_t *lock,
                     core_cmd_type_t cmd, uint8_t p1, uint8_t p2, uint8_t p3,
                     const clock_settings_t *cfg) {
    uint32_t irq = spin_lock_blocking(lock);
    shared->cmd = cmd;
    shared->cmd_p1 = p1;
    shared->cmd_p2 = p2;
    shared->cmd_p3 = p3;
    if (cfg) shared->cmd_settings = *cfg;
    spin_unlock(lock, irq);
}

static void render_clock_screen(const shared_state_t *st,
                                const int8_t old_d[4], const int8_t new_d[4],
                                const uint8_t slide_step[4],
                                uint8_t wave_frame, uint32_t now_ms, bool blink_on) {
    uint8_t fb[MAX7219_NUM_MODULES][8] = {0};

    // --- Module [0]: Top-left = USB AC wave / Battery, Top-right = A/P, Bottom = AL1/AL2 ---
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

    bool al1_vis = st->settings.al1_en && (st->alarm_ringing != 1 || blink_on);
    bool al2_vis = st->settings.al2_en && (st->alarm_ringing != 2 || blink_on);
    if (al1_vis) {
        set_px(fb[0], 0, 6); set_px(fb[0], 1, 6); set_px(fb[0], 2, 6);
        set_px(fb[0], 0, 7); set_px(fb[0], 1, 7); set_px(fb[0], 2, 7);
    }
    if (al2_vis) {
        set_px(fb[0], 5, 6); set_px(fb[0], 6, 6); set_px(fb[0], 7, 6);
        set_px(fb[0], 5, 7); set_px(fb[0], 6, 7); set_px(fb[0], 7, 7);
    }

    // --- Modules [1..4]: 7x8 thick digits with lub-dub heartbeat colon across [2|3] ---
    draw_digit_slide(fb[1], 0, old_d[0], new_d[0], slide_step[0]);
    draw_digit_slide(fb[2], 0, old_d[1], new_d[1], slide_step[1]);

    bool top_outer = true, top_inner = true, bot_inner = true, bot_outer = true;
    if (st->usb_present) {
        uint32_t hb = now_ms % 1000u; // 1 Hz human lub-dub heartbeat
        if (hb < 120u) {
            // "lub": full 8 dots
        } else if (hb < 210u) {
            top_outer = false; bot_outer = false; // settle inner 4
        } else if (hb < 330u) {
            // "dub": full 8 dots
        } else if (hb < 460u) {
            top_inner = false; bot_inner = false; // fade outer 4
        } else {
            top_outer = top_inner = bot_inner = bot_outer = false; // rest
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

void ui_engine_run(shared_state_t *shared, spin_lock_t *lock) {
    max7219_init(0x01);
    keypad_adc_init();

    shared_state_t st = {0};
    ui_screen_t screen = VIEW_CLOCK;
    uint8_t menu_idx = 0;
    uint8_t edit_field = 0;
    uint8_t ed_h = 12, ed_m = 0, ed_y = 26, ed_mo = 12, ed_d = 18;
    clock_settings_t ed_cfg = {0};

    int8_t cur_d[4] = {-1, -1, -1, -1};
    int8_t old_d[4] = {-1, -1, -1, -1};
    uint8_t slide_step[4] = {0, 0, 0, 0};

    bool prev_usb = true;
    bool disp_sleep = false;
    bool user_sleep = false;
    uint32_t bat_start_ms = 0;
    uint32_t bat_wake_until_ms = 0;
    uint32_t info_until_ms = 0;

    uint32_t next_anim_ms = 0;
    uint32_t next_slide_ms = 0;
    uint32_t next_emi_ms = 0;
    uint8_t wave_frame = 0;
    bool first_frame = true;

    static const char *const MENU_NAMES[8] = {
        "TIME", "DATE", "ALRM 1", "ALRM 2", "FMT", "BRT", "SOUND", "HW TST"
    };

    while (true) {
        uint32_t now_ms = to_ms_since_boot(get_absolute_time());

        // Snapshot shared state from Core 0
        uint32_t irq = spin_lock_blocking(lock);
        st = *shared;
        shared->core1_heartbeat++;
        spin_unlock(lock, irq);

        if (st.boot_eng_mode) {
            uint32_t irq2 = spin_lock_blocking(lock);
            shared->core1_pause_wd = true;
            shared->boot_eng_mode = false;
            spin_unlock(lock, irq2);
            (void)hw_selftest_run();
            irq2 = spin_lock_blocking(lock);
            shared->core1_pause_wd = false;
            spin_unlock(lock, irq2);
            first_frame = true;
            continue;
        }

        // Detect USB <-> Battery power transitions
        if (first_frame || st.usb_present != prev_usb) {
            prev_usb = st.usb_present;
            if (!st.usb_present) {
                bat_start_ms = now_ms;
                bat_wake_until_ms = 0;
                memset(slide_step, 0, sizeof(slide_step));
                max7219_set_intensity(0x00);
            } else {
                disp_sleep = user_sleep;
                max7219_set_shutdown(disp_sleep);
                max7219_set_intensity(compute_usb_brightness(&st));
            }
        }

        // Poll keypad
        bool is_rep = false;
        ui_btn_t btn = poll_keypad(now_ms, &is_rep);
        if (btn != BTN_NONE) {
            if (!is_rep && st.settings.sound_en) {
                send_cmd(shared, lock, CORE_CMD_KEY_CHIRP, 0, 0, 0, NULL);
            }
            if (!st.usb_present) {
                bat_wake_until_ms = now_ms + BAT_KEY_WAKE_MS;
                if (disp_sleep) {
                    disp_sleep = false;
                    max7219_set_shutdown(false);
                    max7219_set_intensity(0x00);
                    btn = BTN_NONE; // First press just wakes display cleanly
                }
            }
        }

        // Handle ringing alarm stop/snooze
        if (st.alarm_ringing != 0 && btn != BTN_NONE) {
            if (btn == BTN_INPUT) {
                send_cmd(shared, lock, CORE_CMD_SNOOZE_ALARM, 0, 0, 0, NULL);
            } else {
                send_cmd(shared, lock, CORE_CMD_STOP_ALARM, 0, 0, 0, NULL);
            }
            btn = BTN_NONE;
        }

        // Battery sleep policy: 4s after USB removal (unless alarm ringing or key wake)
        if (!st.usb_present && st.alarm_ringing == 0 && screen == VIEW_CLOCK) {
            bool awake_for_key = (bat_wake_until_ms != 0) &&
                                 ((int32_t)(bat_wake_until_ms - now_ms) > 0);
            bool should_sleep = !awake_for_key &&
                                ((uint32_t)(now_ms - bat_start_ms) >= BAT_SLEEP_DELAY_MS);
            if (should_sleep != disp_sleep) {
                disp_sleep = should_sleep;
                max7219_set_shutdown(disp_sleep);
            }
        }

        // Handle UI navigation & button actions
        if (btn != BTN_NONE) {
            switch (screen) {
                case VIEW_CLOCK:
                    if (btn == BTN_MENU) {
                        screen = VIEW_MENU_LIST;
                        menu_idx = 0;
                    } else if (btn == BTN_UP || btn == BTN_DOWN || btn == BTN_INPUT) {
                        screen = VIEW_INFO;
                        info_until_ms = now_ms + 3000u;
                    } else if (btn == BTN_AUTO) {
                        ed_cfg = st.settings;
                        if (ed_cfg.brightness == 0) ed_cfg.brightness = 2;
                        else if (ed_cfg.brightness < 6) ed_cfg.brightness = 6;
                        else if (ed_cfg.brightness < 12) ed_cfg.brightness = 12;
                        else ed_cfg.brightness = 0;
                        send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
                    } else if (btn == BTN_POWER && st.usb_present) {
                        user_sleep = !user_sleep;
                        disp_sleep = user_sleep;
                        max7219_set_shutdown(disp_sleep);
                    }
                    break;

                case VIEW_INFO:
                    screen = VIEW_CLOCK;
                    break;

                case VIEW_MENU_LIST:
                    if (btn == BTN_MENU || btn == BTN_POWER) {
                        screen = VIEW_CLOCK;
                    } else if (btn == BTN_DOWN) {
                        menu_idx = (uint8_t)((menu_idx + 1u) % 8u);
                    } else if (btn == BTN_UP) {
                        menu_idx = (uint8_t)((menu_idx + 7u) % 8u);
                    } else if (btn == BTN_INPUT) {
                        edit_field = 0;
                        ed_cfg = st.settings;
                        if (menu_idx == 0) {
                            ed_h = st.hour; ed_m = st.min; screen = VIEW_EDIT_TIME;
                        } else if (menu_idx == 1) {
                            ed_y = st.year; ed_mo = st.month; ed_d = st.date; screen = VIEW_EDIT_DATE;
                        } else if (menu_idx == 2) {
                            screen = VIEW_EDIT_AL1;
                        } else if (menu_idx == 3) {
                            screen = VIEW_EDIT_AL2;
                        } else if (menu_idx == 4) {
                            screen = VIEW_EDIT_FMT;
                        } else if (menu_idx == 5) {
                            screen = VIEW_EDIT_BRT;
                        } else if (menu_idx == 6) {
                            screen = VIEW_EDIT_SND;
                        } else if (menu_idx == 7) {
                            uint32_t irq2 = spin_lock_blocking(lock);
                            shared->core1_pause_wd = true;
                            spin_unlock(lock, irq2);
                            (void)hw_selftest_run();
                            irq2 = spin_lock_blocking(lock);
                            shared->core1_pause_wd = false;
                            spin_unlock(lock, irq2);
                            screen = VIEW_CLOCK;
                            first_frame = true;
                        }
                    }
                    break;

                case VIEW_EDIT_TIME:
                    if (btn == BTN_MENU || btn == BTN_POWER) { screen = VIEW_MENU_LIST; }
                    else if (btn == BTN_UP) {
                        if (edit_field == 0) ed_h = (uint8_t)((ed_h + 1u) % 24u);
                        else ed_m = (uint8_t)((ed_m + 1u) % 60u);
                    } else if (btn == BTN_DOWN) {
                        if (edit_field == 0) ed_h = (uint8_t)((ed_h + 23u) % 24u);
                        else ed_m = (uint8_t)((ed_m + 59u) % 60u);
                    } else if (btn == BTN_INPUT) {
                        if (edit_field == 0) edit_field = 1;
                        else {
                            send_cmd(shared, lock, CORE_CMD_SET_TIME, ed_h, ed_m, 0, NULL);
                            screen = VIEW_CLOCK;
                        }
                    }
                    break;

                case VIEW_EDIT_DATE:
                    if (btn == BTN_MENU || btn == BTN_POWER) { screen = VIEW_MENU_LIST; }
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int delta = (btn == BTN_UP) ? 1 : -1;
                        if (edit_field == 0) ed_d = (uint8_t)(((ed_d - 1 + delta + 31) % 31) + 1);
                        else if (edit_field == 1) ed_mo = (uint8_t)(((ed_mo - 1 + delta + 12) % 12) + 1);
                        else ed_y = (uint8_t)((ed_y + delta + 100) % 100);
                    } else if (btn == BTN_INPUT) {
                        if (edit_field < 2) edit_field++;
                        else {
                            send_cmd(shared, lock, CORE_CMD_SET_DATE, ed_y, ed_mo, ed_d, NULL);
                            screen = VIEW_CLOCK;
                        }
                    }
                    break;

                case VIEW_EDIT_AL1:
                case VIEW_EDIT_AL2: {
                    uint8_t *en = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_en : &ed_cfg.al2_en;
                    uint8_t *ah = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_hour : &ed_cfg.al2_hour;
                    uint8_t *am = (screen == VIEW_EDIT_AL1) ? &ed_cfg.al1_min : &ed_cfg.al2_min;
                    if (btn == BTN_MENU || btn == BTN_POWER) { screen = VIEW_MENU_LIST; }
                    else if (btn == BTN_UP || btn == BTN_DOWN) {
                        int delta = (btn == BTN_UP) ? 1 : -1;
                        if (edit_field == 0) *en = (uint8_t)(!*en);
                        else if (edit_field == 1) *ah = (uint8_t)((*ah + delta + 24) % 24);
                        else *am = (uint8_t)((*am + delta + 60) % 60);
                    } else if (btn == BTN_INPUT) {
                        if (edit_field < 2) edit_field++;
                        else {
                            send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
                            screen = VIEW_CLOCK;
                        }
                    }
                    break;
                }

                case VIEW_EDIT_FMT:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_MENU_LIST;
                    else if (btn == BTN_UP || btn == BTN_DOWN) ed_cfg.fmt_24h = (uint8_t)!ed_cfg.fmt_24h;
                    else if (btn == BTN_INPUT) {
                        send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
                        screen = VIEW_CLOCK;
                    }
                    break;

                case VIEW_EDIT_BRT:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_MENU_LIST;
                    else if (btn == BTN_UP) ed_cfg.brightness = (uint8_t)((ed_cfg.brightness + 1u) % 16u);
                    else if (btn == BTN_DOWN) ed_cfg.brightness = (uint8_t)((ed_cfg.brightness + 15u) % 16u);
                    else if (btn == BTN_INPUT) {
                        send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
                        screen = VIEW_CLOCK;
                    }
                    if (st.usb_present) {
                        max7219_set_intensity(ed_cfg.brightness ? ed_cfg.brightness : 6);
                    }
                    break;

                case VIEW_EDIT_SND:
                    if (btn == BTN_MENU || btn == BTN_POWER) screen = VIEW_MENU_LIST;
                    else if (btn == BTN_UP || btn == BTN_DOWN) ed_cfg.sound_en = (uint8_t)!ed_cfg.sound_en;
                    else if (btn == BTN_INPUT) {
                        send_cmd(shared, lock, CORE_CMD_SAVE_SETTINGS, 0, 0, 0, &ed_cfg);
                        screen = VIEW_CLOCK;
                    }
                    break;
            }
        }

        // Periodic MAX7219 register refresh (every 10s) against EMI glitches
        if ((int32_t)(now_ms - next_emi_ms) >= 0) {
            uint8_t brt = st.usb_present ? compute_usb_brightness(&st) : 0x00;
            max7219_refresh_registers(brt, disp_sleep);
            next_emi_ms = now_ms + EMI_REFRESH_MS;
        }

        // Render active screen (skip SPI work when display is in shutdown)
        if (!disp_sleep) {
            char line[16];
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

                static const uint8_t SLIDE_STEP_MS[8] = {0, 95, 70, 45, 35, 45, 70, 105};

                if (first_frame) {
                    memcpy(cur_d, target_d, sizeof(cur_d));
                    memcpy(old_d, target_d, sizeof(old_d));
                    memset(slide_step, 0, sizeof(slide_step));
                    first_frame = false;
                } else {
                    bool started = false;
                    for (int i = 0; i < 4; i++) {
                        if (target_d[i] != cur_d[i]) {
                            if (st.usb_present) {
                                old_d[i] = cur_d[i];
                                cur_d[i] = target_d[i];
                                slide_step[i] = 1;
                                started = true;
                            } else {
                                old_d[i] = target_d[i];
                                cur_d[i] = target_d[i];
                                slide_step[i] = 0;
                            }
                        }
                    }
                    if (started) {
                        next_slide_ms = now_ms + SLIDE_STEP_MS[1];
                    }
                }

                if (st.usb_present && (int32_t)(now_ms - next_slide_ms) >= 0) {
                    uint8_t next_delay = 45;
                    for (int i = 0; i < 4; i++) {
                        if (slide_step[i] > 0) {
                            if (++slide_step[i] >= 8) {
                                slide_step[i] = 0;
                                old_d[i] = cur_d[i];
                            } else {
                                next_delay = SLIDE_STEP_MS[slide_step[i]];
                            }
                        }
                    }
                    next_slide_ms = now_ms + next_delay;
                }

                if (st.usb_present && (int32_t)(now_ms - next_anim_ms) >= 0) {
                    next_anim_ms = now_ms + 180u;
                    wave_frame = (uint8_t)((wave_frame + 1u) & 3u);
                }

                bool blink_on = ((now_ms / 250u) & 1u) == 0;
                render_clock_screen(&st, old_d, cur_d, slide_step,
                                    wave_frame, now_ms, blink_on);
            } else if (screen == VIEW_INFO) {
                if ((int32_t)(now_ms - info_until_ms) >= 0) {
                    screen = VIEW_CLOCK;
                } else {
                    int tw = (int)st.temp_c;
                    snprintf(line, sizeof(line), "%02u/%02u", st.date, st.month);
                    if (((info_until_ms - now_ms) / 1500u) == 0) {
                        snprintf(line, sizeof(line), "T:%02dC", tw);
                    }
                    max7219_draw_text(line);
                }
            } else if (screen == VIEW_MENU_LIST) {
                max7219_draw_text(MENU_NAMES[menu_idx]);
            } else if (screen == VIEW_EDIT_TIME) {
                snprintf(line, sizeof(line), "T%02u:%02u", ed_h, ed_m);
                max7219_draw_text(line);
            } else if (screen == VIEW_EDIT_DATE) {
                if (edit_field == 0) snprintf(line, sizeof(line), "D: %02u", ed_d);
                else if (edit_field == 1) snprintf(line, sizeof(line), "M: %02u", ed_mo);
                else snprintf(line, sizeof(line), "Y:20%02u", ed_y);
                max7219_draw_text(line);
            } else if (screen == VIEW_EDIT_AL1 || screen == VIEW_EDIT_AL2) {
                uint8_t en = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_en : ed_cfg.al2_en;
                uint8_t ah = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_hour : ed_cfg.al2_hour;
                uint8_t am = (screen == VIEW_EDIT_AL1) ? ed_cfg.al1_min : ed_cfg.al2_min;
                if (edit_field == 0) snprintf(line, sizeof(line), "AL:%s", en ? "ON" : "OF");
                else snprintf(line, sizeof(line), "A%02u:%02u", ah, am);
                max7219_draw_text(line);
            } else if (screen == VIEW_EDIT_FMT) {
                max7219_draw_text(ed_cfg.fmt_24h ? "24H" : "12H");
            } else if (screen == VIEW_EDIT_BRT) {
                if (ed_cfg.brightness == 0) max7219_draw_text("B:AUTO");
                else {
                    snprintf(line, sizeof(line), "B: %02u", ed_cfg.brightness);
                    max7219_draw_text(line);
                }
            } else if (screen == VIEW_EDIT_SND) {
                max7219_draw_text(ed_cfg.sound_en ? "SND:ON" : "SND:OF");
            }
        }

        // Low refresh rate in battery sleep, responsive 20 ms loop when awake
        sleep_ms(disp_sleep ? 60 : 20);
    }
}
