#include "config.h"
#include "ds3231.h"
#include "hw_selftest.h"
#include "keypad_adc.h"
#include "max7219.h"
#include "power_mgr.h"
#include "pico/stdlib.h"

int main(void) {
    power_mgr_init();
    stdio_init_all();

    max7219_init(MAX7219_BRINGUP_INTENS);
    rtc_i2c_init();
    keypad_adc_init();

    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }

    while (true) {
        (void)hw_selftest_run();
        // Hold summary briefly, then press MENU or wait for repeat
        max7219_draw_text("RETEST");
        for (int i = 0; i < 300; i++) {
            uint16_t r1 = keypad_adc_read_raw(KEY1_ADC_CH);
            if (keypad_decode_key1(r1, KEY1_IDLE) == KEY1_MENU) {
                break;
            }
            sleep_ms(10);
        }
    }
}
