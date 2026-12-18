#include "config.h"
#include "max7219.h"
#include "power_mgr.h"
#include "pico/stdlib.h"
#include <string.h>

int main(void) {
    power_mgr_init(); // Keep GP7/GP8 LOW (silent)
    stdio_init_all();

    max7219_init(0x00); // Quiet night brightness

    const char *msg =
        "  ABCDEFGHIJKLMNOPQRSTUVWXYZ "
        "abcdefghijklmnopqrstuvwxyz "
        "0123456789 "
        "!\"#$%&'()*+,-./:;<=>?@[\\]^_   ";
    const int total_cols = (int)strlen(msg) * 6;

    int x = 0;
    while (true) {
        max7219_scroll_text_step(msg, x);
        x = (x + 1) % total_cols;
        sleep_ms(55);
    }
}
