#include <stdio.h>
#include <stdint.h>
#include "config.h"
#include "hardware/gpio.h"
#include "pico/stdlib.h"

static void buzzer_pulse(uint32_t ms) {
    if (ms > 1000) ms = 1000;
    gpio_put(PIN_BUZZER, 1);
    sleep_ms(ms);
    gpio_put(PIN_BUZZER, 0);
}

static void buzzer_double_beep(void) {
    buzzer_pulse(60);
    sleep_ms(80);
    buzzer_pulse(60);
}

static void print_help(void) {
    printf("\n=== Active Buzzer MOSFET Test (GP%d -> Q2) ===\n", PIN_BUZZER);
    printf("  1 : Short chirp (50 ms)\n");
    printf("  2 : Double beep (60 ms x2)\n");
    printf("  3 : Long beep (300 ms)\n");
    printf("  h : Show this help\n\n");
}

int main(void) {
    // Force GP7 and GP8 LOW immediately at boot
    gpio_init(PIN_IP5306_KEY);
    gpio_put(PIN_IP5306_KEY, 0);
    gpio_set_dir(PIN_IP5306_KEY, GPIO_OUT);

    gpio_init(PIN_BUZZER);
    gpio_put(PIN_BUZZER, 0);
    gpio_set_dir(PIN_BUZZER, GPIO_OUT);

    stdio_init_all();

    // Boot confirmation double-chirp
    sleep_ms(200);
    buzzer_double_beep();

    for (int i = 0; i < 30 && !stdio_usb_connected(); i++) {
        sleep_ms(100);
    }
    print_help();
    printf("[GP%d] Boot double-chirp played.\n", PIN_BUZZER);

    while (true) {
        int ch = getchar_timeout_us(0);
        if (ch != PICO_ERROR_TIMEOUT) {
            switch (ch) {
                case '1':
                    printf("[GP%d] Short chirp (50 ms)\n", PIN_BUZZER);
                    buzzer_pulse(50);
                    break;
                case '2':
                    printf("[GP%d] Double beep (60 ms x2)\n", PIN_BUZZER);
                    buzzer_double_beep();
                    break;
                case '3':
                    printf("[GP%d] Long beep (300 ms)\n", PIN_BUZZER);
                    buzzer_pulse(300);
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
