#include "config.h"
#include "bringup_diag.h"
#include "ds3231.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "power_mgr.h"
#include "pico/stdlib.h"

int main(void) {
    // Initialize safe output states first (GP7/GP8 LOW)
    power_mgr_init();

    stdio_init_all();
    max7219_init(MAX7219_BRINGUP_INTENS);
    rtc_i2c_init();
    keypad_adc_init();

#if FW_BUILD_BRINGUP
    bringup_diag_run();
#else
    // Phase 2 dual-core clock entry will be wired here
    bringup_diag_run();
#endif

    return 0;
}
