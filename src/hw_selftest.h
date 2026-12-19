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
