#include "shared_state.h"
#include "ui_engine.h"
#include "max7219.h"
#include "keypad_adc.h"
#include <string.h>
#include <emscripten/emscripten.h>

extern uint8_t g_wasm_fb[MAX7219_NUM_MODULES][8];
extern uint8_t g_wasm_intens[MAX7219_NUM_MODULES];
extern uint8_t g_wasm_sleep;

static shared_state_t g_shared;
static spin_lock_t    g_lock = 0;
static uint8_t        g_btn_mask = 0; // bit0=MENU, 1=DOWN, 2=UP, 3=INPUT, 4=AUTO, 5=POWER
static uint8_t        g_reboot_flag = 0;
static int8_t         g_time_off_min = 0; // manual offset when user edits time in sim

static uint16_t k1_adc_from_mask(uint8_t mask) {
    if (mask & (1u << 0)) return 28u;    // MENU
    if (mask & (1u << 4)) return 595u;   // AUTO
    if (mask & (1u << 1)) return 1340u;  // DOWN
    return 4095u;
}

static uint16_t k2_adc_from_mask(uint8_t mask) {
    if (mask & (1u << 5)) return 26u;    // POWER
    if (mask & (1u << 2)) return 590u;   // UP
    if (mask & (1u << 3)) return 1330u;  // INPUT
    return 4095u;
}

static void init_defaults(void) {
    memset(&g_shared, 0, sizeof(g_shared));
    g_shared.snap.year = 26;
    g_shared.snap.month = 12;
    g_shared.snap.date = 30;
    g_shared.snap.day = 4; // Wednesday (1=Sun..7=Sat)
    g_shared.snap.hour = 16;
    g_shared.snap.min = 30;
    g_shared.snap.sec = 0;
    g_shared.snap.rtc_ok = true;
    g_shared.snap.sqw_locked = true;
    g_shared.snap.usb_present = true;
    g_shared.snap.temp_c_q2 = 25 * 4;     // 25.0 C
    g_shared.snap.temp_hi_q2 = 27 * 4;
    g_shared.snap.temp_lo_q2 = 22 * 4;
    g_shared.snap.mcu_temp_q2 = 31 * 4;   // 31.0 C
    g_shared.snap.adc_key1_raw = 4095u;
    g_shared.snap.adc_key2_raw = 4095u;
    g_shared.snap.settings.brightness = 0; // AUTO
    g_shared.snap.settings.sound_en = 1;
    g_shared.snap.settings.chime_en = 1;
    g_shared.snap.settings.al1_hour = 7;
    g_shared.snap.settings.al2_hour = 8;
    g_shared.snap.ext.smart_mode = 0x11u; // Smart ON + AM/PM icon
    EXT_SET_ANIM_SPEED(g_shared.snap.ext, 1u);
    EXT_SET_DIGIT_FX(g_shared.snap.ext, 1u);
    g_shared.snap.pet.stage = 1;
    g_shared.snap.pet.hunger = 80;
    g_shared.snap.pet.happiness = 85;
    g_shared.snap.sys.last_ms = 0;
    g_reboot_flag = 0;
    g_time_off_min = 0;
}

static void process_cmd_queue(void) {
    while (g_shared.cmd_tail != g_shared.cmd_head) {
        core_cmd_msg_t c = g_shared.cmd_q[g_shared.cmd_tail];
        g_shared.cmd_tail = (uint8_t)((g_shared.cmd_tail + 1u) & (CORE_CMD_QUEUE_SIZE - 1u));
        switch (c.cmd) {
        case CORE_CMD_SAVE_SETTINGS:
            g_shared.snap.settings = c.settings;
            break;
        case CORE_CMD_SAVE_EXT:
            g_shared.snap.ext = c.ext;
            break;
        case CORE_CMD_SAVE_PET:
            g_shared.snap.pet = c.pet;
            break;
        case CORE_CMD_SET_TIME:
            g_shared.snap.hour = c.p1;
            g_shared.snap.min  = c.p2;
            g_shared.snap.sec  = c.p3;
            break;
        case CORE_CMD_SET_DATE:
            g_shared.snap.year  = c.p1;
            g_shared.snap.month = c.p2;
            g_shared.snap.date  = c.p3;
            break;
        case CORE_CMD_RESET:
            if (c.p1 & RESET_MASK_FACTORY) {
                init_defaults();
            }
            break;
        case CORE_CMD_REBOOT:
            g_reboot_flag = 1;
            break;
        default:
            break;
        }
    }
}

EMSCRIPTEN_KEEPALIVE
void sim_init(uint32_t now_ms) {
    (void)now_ms;
    init_defaults();
    ui_engine_init_ctx(&g_shared, &g_lock);
}

EMSCRIPTEN_KEEPALIVE
void sim_tick(uint32_t now_ms) {
    g_shared.snap.adc_key1_raw = k1_adc_from_mask(g_btn_mask);
    g_shared.snap.adc_key2_raw = k2_adc_from_mask(g_btn_mask);
    ui_engine_step_once(&g_shared, &g_lock, now_ms);
    process_cmd_queue();
}

EMSCRIPTEN_KEEPALIVE
void sim_set_time(int yr, int mo, int dy, int dow, int hr, int mn, int sc) {
    (void)g_time_off_min;
    g_shared.snap.year  = (uint8_t)yr;
    g_shared.snap.month = (uint8_t)mo;
    g_shared.snap.date  = (uint8_t)dy;
    g_shared.snap.day   = (uint8_t)dow;
    g_shared.snap.hour  = (uint8_t)hr;
    g_shared.snap.min   = (uint8_t)mn;
    g_shared.snap.sec   = (uint8_t)sc;
}

EMSCRIPTEN_KEEPALIVE
void sim_set_env(int usb_present, int temp_q2, int mcu_temp_q2) {
    g_shared.snap.usb_present = (usb_present != 0);
    g_shared.snap.temp_c_q2   = (int16_t)temp_q2;
    g_shared.snap.mcu_temp_q2 = (int16_t)mcu_temp_q2;
}

EMSCRIPTEN_KEEPALIVE
void sim_set_btn(int btn_id, int is_down) {
    if (btn_id < 0 || btn_id > 5) return;
    if (is_down) g_btn_mask |= (uint8_t)(1u << btn_id);
    else         g_btn_mask &= (uint8_t)~(1u << btn_id);
}

EMSCRIPTEN_KEEPALIVE
uint8_t *sim_get_fb_ptr(void) {
    return &g_wasm_fb[0][0];
}

EMSCRIPTEN_KEEPALIVE
uint8_t *sim_get_intens_ptr(void) {
    return &g_wasm_intens[0];
}

EMSCRIPTEN_KEEPALIVE
int sim_get_sleep(void) {
    return (int)g_wasm_sleep;
}

EMSCRIPTEN_KEEPALIVE
int sim_pop_audio_cue(void) {
    audio_cue_t c = g_shared.pending_cue;
    g_shared.pending_cue = AUDIO_CUE_NONE;
    return (int)c;
}

uint16_t days_since_2000(uint8_t y00_99, uint8_t m, uint8_t d) {
    static const uint8_t DIM[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1) m = 1;
    if (m > 12) m = 12;
    uint16_t y_full = (uint16_t)(2000u + y00_99);
    uint16_t days = 0;
    for (uint16_t y = 2000u; y < y_full; y++) {
        bool lp = ((y % 4u == 0u) && (y % 100u != 0u)) || (y % 400u == 0u);
        days = (uint16_t)(days + (lp ? 366u : 365u));
    }
    bool cur_lp = ((y_full % 4u == 0u) && (y_full % 100u != 0u)) || (y_full % 400u == 0u);
    for (uint8_t mo = 1; mo < m; mo++) {
        uint8_t dm = DIM[mo - 1];
        if (mo == 2 && cur_lp) dm = 29;
        days = (uint16_t)(days + dm);
    }
    uint8_t max_d = DIM[m - 1];
    if (m == 2 && cur_lp) max_d = 29;
    if (d < 1) d = 1;
    if (d > max_d) d = max_d;
    return (uint16_t)(days + (uint16_t)(d - 1u));
}

EMSCRIPTEN_KEEPALIVE
int sim_get_reboot_flag(void) {
    int f = (int)g_reboot_flag;
    g_reboot_flag = 0;
    return f;
}

EMSCRIPTEN_KEEPALIVE
void sim_trigger_alarm(int alarm_id) {
    g_shared.snap.alarm_ringing = (uint8_t)alarm_id;
}

EMSCRIPTEN_KEEPALIVE
void sim_set_pc_stats(int on, int cpu, int gpu, int ram, int dsk, int now_ms) {
    if (!on) {
        g_shared.snap.sys.last_ms = 0;
        return;
    }
    g_shared.snap.sys.cpu_pct = (uint8_t)cpu;
    g_shared.snap.sys.gpu_pct = (uint8_t)gpu;
    g_shared.snap.sys.ram_pct = (uint8_t)ram;
    g_shared.snap.sys.disk_pct = (uint8_t)dsk;
    g_shared.snap.sys.ram_used_mb = (uint32_t)(ram * 160);
    g_shared.snap.sys.ram_total_mb = 16384u;
    g_shared.snap.sys.disk_used_gb = (uint32_t)(dsk * 5);
    g_shared.snap.sys.disk_total_gb = 512u;
    g_shared.snap.sys.down_kbps = 1240u;
    g_shared.snap.sys.up_kbps = 320u;
    g_shared.snap.sys.last_ms = (uint32_t)now_ms;
}
