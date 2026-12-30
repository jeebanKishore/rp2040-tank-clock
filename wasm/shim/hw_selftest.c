#include "hw_selftest.h"

hw_selftest_report_t hw_selftest_run(void) {
    hw_selftest_report_t r = {
        .rtc_ok = true,
        .rtc_osf = false,
        .eeprom_ok = true,
        .usb_present = true,
        .strap_eng = false,
        .keys_idle_ok = true,
        .keys_all_pressed = true
    };
    return r;
}
