#include "power_mgr.h"
#include "config.h"
#include "hardware/gpio.h"
#include "pico/time.h"

void power_mgr_init(void) {
    // Outputs: force LOW immediately to keep MOSFETs Q1/Q2 OFF at boot
    gpio_init(PIN_IP5306_KEY);
    gpio_put(PIN_IP5306_KEY, 0);
    gpio_set_dir(PIN_IP5306_KEY, GPIO_OUT);

    gpio_init(PIN_BUZZER);
    gpio_put(PIN_BUZZER, 0);
    gpio_set_dir(PIN_BUZZER, GPIO_OUT);

    // GP22: Inverted USB 5V sense (external R5 10k pull-up to 3.3V)
    gpio_init(PIN_USB_SENSE);
    gpio_set_dir(PIN_USB_SENSE, GPIO_IN);
    gpio_disable_pulls(PIN_USB_SENSE);

    // GP20: Engineering / Diag strap (internal pull-up; LOW = ENG mode)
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
}

bool power_mgr_usb_present(void) {
    // GP22 is inverted by Q4: LOW (0) = USB_PRESENT, HIGH (1) = USB_ABSENT
    return !gpio_get(PIN_USB_SENSE);
}

bool power_mgr_diag_strap_active(void) {
    return !gpio_get(PIN_DIAG_STRAP);
}

bool power_mgr_rtc_sqw_level(void) {
    return gpio_get(PIN_RTC_SQW_INT);
}

void power_mgr_buzzer_chirp(uint32_t ms) {
    if (ms > 500) ms = 500;
    gpio_put(PIN_BUZZER, 1);
    sleep_ms(ms);
    gpio_put(PIN_BUZZER, 0);
}

void power_mgr_ip5306_pulse(uint32_t ms) {
    if (ms > 500) ms = 500;
    gpio_put(PIN_IP5306_KEY, 1);
    sleep_ms(ms);
    gpio_put(PIN_IP5306_KEY, 0);
}
