#include <stdio.h>
#include "pico/stdlib.h"

#define BLINK_LED_PIN 17

int main(void) {
    stdio_init_all();

    gpio_init(BLINK_LED_PIN);
    gpio_set_dir(BLINK_LED_PIN, GPIO_OUT);

    while (true) {
        gpio_put(BLINK_LED_PIN, 1);
        printf("GP17 LED: ON\n");
        sleep_ms(1000);

        gpio_put(BLINK_LED_PIN, 0);
        printf("GP17 LED: OFF\n");
        sleep_ms(2000);
    }
}
