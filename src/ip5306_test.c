#include <stdio.h>
#include <stdint.h>
#include "config.h"
#include "hardware/gpio.h"
#include "pico/stdlib.h"

static void pulse_key(uint32_t ms) {
    if (ms > 2000) ms = 2000;
    gpio_put(PIN_IP5306_KEY, 1);
    sleep_ms(ms);
    gpio_put(PIN_IP5306_KEY, 0);
}

static void chirp(void) {
    gpio_put(PIN_BUZZER, 1);
    sleep_ms(25);
    gpio_put(PIN_BUZZER, 0);
}

static void print_help(void) {
    printf("\n=== IP5306 KEY Trigger Test (GP%d -> Q1) ===\n", PIN_IP5306_KEY);
    printf("  1 : Single 100 ms pulse (wake / LED check)\n");
    printf("  2 : Double 100 ms pulse (150 ms gap)\n");
    printf("  l : Hold GP7 HIGH for 1000 ms (multimeter check on Q1 drain)\n");
    printf("  h : Show this help\n\n");
}

int main(void) {
    gpio_init(PIN_IP5306_KEY);
    gpio_put(PIN_IP5306_KEY, 0);
    gpio_set_dir(PIN_IP5306_KEY, GPIO_OUT);

    gpio_init(PIN_BUZZER);
    gpio_put(PIN_BUZZER, 0);
    gpio_set_dir(PIN_BUZZER, GPIO_OUT);

    stdio_init_all();

    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }
    print_help();
    printf("[AUTO] Firing 100 ms GP7 pulse every 3 seconds...\n");

    absolute_time_t next_auto = make_timeout_time_ms(500);

    while (true) {
        if (time_reached(next_auto)) {
            printf("[AUTO GP%d] 100 ms pulse\n", PIN_IP5306_KEY);
            chirp();
            pulse_key(100);
            next_auto = make_timeout_time_ms(3000);
        }

        int ch = getchar_timeout_us(0);
        if (ch != PICO_ERROR_TIMEOUT) {
            switch (ch) {
                case '1':
                    printf("[GP%d] Single 100 ms pulse...\n", PIN_IP5306_KEY);
                    chirp();
                    pulse_key(100);
                    printf("[GP%d] Done (LOW)\n", PIN_IP5306_KEY);
                    break;
                case '2':
                    printf("[GP%d] Double 100 ms pulse...\n", PIN_IP5306_KEY);
                    chirp();
                    pulse_key(100);
                    sleep_ms(150);
                    pulse_key(100);
                    printf("[GP%d] Done (LOW)\n", PIN_IP5306_KEY);
                    break;
                case 'l':
                    printf("[GP%d] Holding HIGH for 1000 ms...\n", PIN_IP5306_KEY);
                    chirp();
                    pulse_key(1000);
                    printf("[GP%d] Released (LOW)\n", PIN_IP5306_KEY);
                    break;
                case 'h':
                case '?':
                    print_help();
                    break;
                default:
                    break;
            }
        }
        sleep_ms(10);
    }
}
