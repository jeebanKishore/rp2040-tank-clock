#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include "config.h"
#include "hardware/gpio.h"
#include "pico/stdlib.h"

static bool read_usb_present_debounced(void) {
    // GP22 is inverted by Q4: LOW (0) = external USB 5V present, HIGH (1) = absent
    return !gpio_get(PIN_USB_SENSE);
}

static void chirp_ms(uint32_t ms) {
    gpio_put(PIN_BUZZER, 1);
    sleep_ms(ms);
    gpio_put(PIN_BUZZER, 0);
}

int main(void) {
    // Safe output states first
    gpio_init(PIN_IP5306_KEY);
    gpio_put(PIN_IP5306_KEY, 0);
    gpio_set_dir(PIN_IP5306_KEY, GPIO_OUT);

    gpio_init(PIN_BUZZER);
    gpio_put(PIN_BUZZER, 0);
    gpio_set_dir(PIN_BUZZER, GPIO_OUT);

    // GP22: external R5 10k pull-up to 3.3V, no internal pull
    gpio_init(PIN_USB_SENSE);
    gpio_set_dir(PIN_USB_SENSE, GPIO_IN);
    gpio_disable_pulls(PIN_USB_SENSE);

    // GP20: ENG/Diag strap (internal pull-up; LOW = ENG)
    gpio_init(PIN_DIAG_STRAP);
    gpio_set_dir(PIN_DIAG_STRAP, GPIO_IN);
    gpio_pull_up(PIN_DIAG_STRAP);

    // GP23: DS3231 SQW/INT (open-drain active-LOW)
    gpio_init(PIN_RTC_SQW_INT);
    gpio_set_dir(PIN_RTC_SQW_INT, GPIO_IN);
#if CFG_SQW_INTERNAL_PULLUP
    gpio_pull_up(PIN_RTC_SQW_INT);
#else
    gpio_disable_pulls(PIN_RTC_SQW_INT);
#endif

    stdio_init_all();

    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }

    bool stable_usb = read_usb_present_debounced();
    bool cand_usb = stable_usb;
    uint8_t usb_cnt = 0;

    printf("\n=== Power & Digital Sense Test (GP22 / GP23 / GP20) ===\n");
    printf("[INIT] USB_5V(GP22)=%s (raw=%u) | SQW(GP23)=%u | STRAP(GP20)=%s\n",
           stable_usb ? "PRESENT" : "ABSENT ",
           gpio_get(PIN_USB_SENSE) ? 1u : 0u,
           gpio_get(PIN_RTC_SQW_INT) ? 1u : 0u,
           gpio_get(PIN_DIAG_STRAP) ? "NORM" : "ENG");
    printf("Plug/unplug the external 5V wall adapter to test GP22 (chirps on change).\n\n");

    absolute_time_t next_live = make_timeout_time_ms(1000);

    while (true) {
        bool cur_usb = read_usb_present_debounced();
        if (cur_usb != stable_usb) {
            if (cur_usb == cand_usb) {
                if (++usb_cnt >= 3) { // ~30 ms debounce
                    stable_usb = cur_usb;
                    usb_cnt = 0;
                    printf("[EVENT] External USB 5V -> %s (GP22 raw=%u)\n",
                           stable_usb ? "PRESENT" : "ABSENT",
                           gpio_get(PIN_USB_SENSE) ? 1u : 0u);
                    chirp_ms(stable_usb ? 40 : 100);
                }
            } else {
                cand_usb = cur_usb;
                usb_cnt = 1;
            }
        } else {
            usb_cnt = 0;
        }

        if (time_reached(next_live)) {
            printf("[LIVE]  USB_5V(GP22)=%s (raw=%u) | SQW(GP23)=%u | STRAP(GP20)=%s\n",
                   stable_usb ? "PRESENT" : "ABSENT ",
                   gpio_get(PIN_USB_SENSE) ? 1u : 0u,
                   gpio_get(PIN_RTC_SQW_INT) ? 1u : 0u,
                   gpio_get(PIN_DIAG_STRAP) ? "NORM" : "ENG");
            next_live = make_timeout_time_ms(1000);
        }

        sleep_ms(10);
    }
}
