// ============================================================================
// power_mgr.c — Power sense, IP5306 keep-alive, buzzer, and diag strap HAL
// ============================================================================

#include "power_mgr.h"
#include "config.h"
#include "hardware/gpio.h"
#include "pico/time.h"

// Configure all power-control outputs in a safe LOW state first, then set up
// USB sense, diagnostic strap, and DS3231 open-drain SQW/INT inputs.
void power_mgr_init(void) {
    // Outputs: force LOW immediately to keep MOSFETs Q1/Q2 OFF at boot
    gpio_init(PIN_IP5306_KEY);
    gpio_put(PIN_IP5306_KEY, 0);          // Ensure IP5306 button line is released
    gpio_set_dir(PIN_IP5306_KEY, GPIO_OUT);

    gpio_init(PIN_BUZZER);
    gpio_put(PIN_BUZZER, 0);              // Ensure active buzzer is silent at boot
    gpio_set_dir(PIN_BUZZER, GPIO_OUT);

    // GP22: Inverted USB 5V sense (external R5 10k pull-up to 3.3V)
    gpio_init(PIN_USB_SENSE);
    gpio_set_dir(PIN_USB_SENSE, GPIO_IN);
    gpio_disable_pulls(PIN_USB_SENSE);    // Use external pull-up only

    // GP20: Engineering / Diag strap (internal pull-up; LOW = ENG mode)
    gpio_init(PIN_DIAG_STRAP);
    gpio_set_dir(PIN_DIAG_STRAP, GPIO_IN);
    gpio_pull_up(PIN_DIAG_STRAP);         // Floating = normal clock boot

    // GP23: DS3231 SQW/INT (open-drain active-LOW)
    gpio_init(PIN_RTC_SQW_INT);
    gpio_set_dir(PIN_RTC_SQW_INT, GPIO_IN);
#if CFG_SQW_INTERNAL_PULLUP
    gpio_pull_up(PIN_RTC_SQW_INT);        // Optional RP2040 pull-up fallback
#else
    gpio_disable_pulls(PIN_RTC_SQW_INT);  // External pull-up on DS3231 board
#endif
}

// Return true when external USB 5V power is present.
// GP22 is inverted by Q4: LOW (0) = USB_PRESENT, HIGH (1) = USB_ABSENT.
bool power_mgr_usb_present(void) {
    return !gpio_get(PIN_USB_SENSE);
}

// Return true when the GP20 engineering/diagnostic strap is grounded.
bool power_mgr_diag_strap_active(void) {
    return !gpio_get(PIN_DIAG_STRAP);
}

// Read the raw logic level of the DS3231 SQW/INT pin (active-LOW).
bool power_mgr_rtc_sqw_level(void) {
    return gpio_get(PIN_RTC_SQW_INT);
}

// Emit a blocking buzzer chirp clamped to 500 ms (used by self-test/boot).
void power_mgr_buzzer_chirp(uint32_t ms) {
    if (ms > 500) ms = 500;     // Safety clamp against stuck-on blocking calls
    gpio_put(PIN_BUZZER, 1);    // Drive Q2 ON (buzzer active)
    sleep_ms(ms);               // Hold for requested duration
    gpio_put(PIN_BUZZER, 0);    // Drive Q2 OFF (buzzer silent)
}

// Emit a blocking IP5306 keep-alive/wake button pulse clamped to 500 ms.
void power_mgr_ip5306_pulse(uint32_t ms) {
    if (ms > 500) ms = 500;     // Safety clamp to avoid accidental power-off hold
    gpio_put(PIN_IP5306_KEY, 1);// Drive Q1 ON (simulate button press)
    sleep_ms(ms);               // Hold pulse width
    gpio_put(PIN_IP5306_KEY, 0);// Release IP5306 key line
}
