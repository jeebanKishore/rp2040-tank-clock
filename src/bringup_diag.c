#include "bringup_diag.h"
#include "config.h"
#include "ds3231.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "power_mgr.h"
#include <stdio.h>
#include "hardware/watchdog.h"
#include "pico/stdlib.h"

static void print_help(void) {
    printf("\n=== Desktop Tank Clock — Phase 1 Bring-Up Commands ===\n");
    printf("  h / ? : Show this help menu\n");
    printf("  s     : Run I2C0 scan + DS3231 time/temp/OSF read\n");
    printf("  m     : Toggle MAX7219 pattern (Module Index 0..4 <-> Walking Pixel)\n");
    printf("  b     : Safe 50 ms active buzzer chirp (GP8)\n");
    printf("  k     : Manual 100 ms IP5306 KEY pulse (GP7)\n");
    printf("  p     : Toggle 1 Hz live status stream\n");
    printf("=======================================================\n\n");
}

static void print_rtc_report(void) {
    (void)rtc_i2c_scan(true);
    ds3231_state_t rtc = {0};
    if (ds3231_read_state(&rtc)) {
        printf("[DS3231] 20%02u-%02u-%02u %02u:%02u:%02u | Temp=%.2f C | OSF=%u\n",
               rtc.year, rtc.month, rtc.date,
               rtc.hour, rtc.min, rtc.sec,
               rtc.temp_c, rtc.osf ? 1u : 0u);
    } else {
        printf("[DS3231] Read failed (NACK or timeout)\n");
    }
}

void bringup_diag_run(void) {
    // Allow USB CDC host a moment to enumerate before initial banner
    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }

    printf("\n*** RP2040 Desktop Tank Clock — Phase 1 Bring-Up ***\n");
    printf("Watchdog caused reboot: %s\n",
           watchdog_caused_reboot() ? "YES" : "NO");
    printf("MAX7219 intensity=0x%02X (safe USB-C mode)\n", MAX7219_BRINGUP_INTENS);

    max7219_show_module_indices();
    print_rtc_report();
    print_help();

    bool walking_mode = false;
    bool stream_enabled = true;
    uint8_t walk_step = 0;
    absolute_time_t next_tick = make_timeout_time_ms(1000);
    absolute_time_t next_walk = make_timeout_time_ms(150);

    while (true) {
        int ch = getchar_timeout_us(0);
        if (ch != PICO_ERROR_TIMEOUT) {
            switch (ch) {
                case 'h':
                case '?':
                    print_help();
                    break;
                case 's':
                    print_rtc_report();
                    break;
                case 'm':
                    walking_mode = !walking_mode;
                    if (!walking_mode) {
                        max7219_show_module_indices();
                        printf("[MAX7219] Pattern: Module Index 0..4\n");
                    } else {
                        walk_step = 0;
                        printf("[MAX7219] Pattern: Walking Pixel\n");
                    }
                    break;
                case 'b':
                    printf("[GP8] Buzzer chirp (%d ms)...\n", BUZZER_CHIRP_MS);
                    power_mgr_buzzer_chirp(BUZZER_CHIRP_MS);
                    break;
                case 'k':
                    printf("[GP7] IP5306 KEY pulse (%d ms)...\n", IP5306_KEY_PULSE_MS);
                    power_mgr_ip5306_pulse(IP5306_KEY_PULSE_MS);
                    break;
                case 'p':
                    stream_enabled = !stream_enabled;
                    printf("[STREAM] Live 1 Hz telemetry %s\n",
                           stream_enabled ? "RESUMED" : "PAUSED");
                    break;
                default:
                    break;
            }
        }

        if (walking_mode && time_reached(next_walk)) {
            max7219_show_walking_pixel(walk_step++);
            next_walk = make_timeout_time_ms(150);
        }

        if (stream_enabled && time_reached(next_tick)) {
            uint16_t raw1 = keypad_adc_read_raw(KEY1_ADC_CH);
            uint16_t raw2 = keypad_adc_read_raw(KEY2_ADC_CH);
            key1_id_t k1 = keypad_decode_key1(raw1, KEY1_IDLE);
            key2_id_t k2 = keypad_decode_key2(raw2, KEY2_IDLE);

            printf("[LIVE] USB(GP22)=%s | SQW(GP23)=%u | STRAP(GP20)=%s | "
                   "ADC0(GP26)=%4u (%s) | ADC2(GP28)=%4u (%s)\n",
                   power_mgr_usb_present() ? "PRESENT" : "ABSENT ",
                   power_mgr_rtc_sqw_level() ? 1u : 0u,
                   power_mgr_diag_strap_active() ? "ENG" : "NORM",
                   raw1, keypad_key1_name(k1),
                   raw2, keypad_key2_name(k2));

            next_tick = make_timeout_time_ms(1000);
        }

        sleep_ms(10);
    }
}
