#ifndef TANK_CLOCK_CONFIG_H
#define TANK_CLOCK_CONFIG_H

#include <stdint.h>
#include <stdbool.h>

// ============================================================================
// Firmware Mode & Section 5 Configurable Defaults
// ============================================================================
#define FW_BUILD_BRINGUP        0   // 1 = Phase 1 bring-up/diag mode, 0 = Phase 2 clock mode
#define CFG_DEFAULT_24H_FORMAT  0   // 0 = 12-hour AM/PM, 1 = 24-hour
#define CFG_USB_STDIO_ENABLED   1   // 1 = stdio_usb enabled
#define CFG_SQW_INTERNAL_PULLUP 1   // 1 = enable RP2040 pull-up on GP23 as fallback

// ============================================================================
// Pinout Map (Perfboard v2 — 12 Active GPIOs)
// ============================================================================
// SPI0 -> MAX7219 5x 8x8 chain (40x8)
#define PIN_MAX7219_SCK         2
#define PIN_MAX7219_MOSI        3
#define PIN_MAX7219_CS          5
#define MAX7219_SPI_PORT        spi0
#define MAX7219_SPI_BAUD_HZ     (10000 * 1000)  // 10 MHz requested -> 8.0 MHz actual with 48 MHz clk_peri
#define MAX7219_NUM_MODULES     5
#define MAX7219_BRINGUP_INTENS  0x01            // Low brightness (0x00..0x0F) safe for USB-C
#define MAX7219_ROTATION        0               // 0=0, 1=90, 2=180, 3=270 deg CW
#define MAX7219_MIRROR_X        1               // 1 = horizontal mirror (confirmed on v2 HW)
#define MAX7219_FLIP_Y          1               // 1 = vertical flip (confirmed on v2 HW)
#define MAX7219_REVERSE_CHAIN   0               // 0 = module 0 leftmost .. module 4 rightmost

// I2C0 -> DS3231 (0x68) & AT24C32 (0x57)
#define PIN_I2C0_SDA            16
#define PIN_I2C0_SCL            13
#define RTC_I2C_PORT            i2c0
#define RTC_I2C_BAUD_HZ         (100 * 1000)    // 100 kHz standard mode
#define RTC_I2C_TIMEOUT_US      10000           // 10 ms bounded per-transfer timeout
#define DS3231_I2C_ADDR         0x68
#define AT24C32_I2C_ADDR        0x57

// Digital Control & Sense
#define PIN_IP5306_KEY          7               // Active-HIGH -> Q1 pulls IP5306 KEY LOW
#define PIN_BUZZER              8               // Active-HIGH -> Q2 low-side active buzzer
#define PIN_DIAG_STRAP          20              // Internal pull-up; LOW = ENG/Diag mode
#define PIN_USB_SENSE           22              // Inverted: 0 = USB_PRESENT, 1 = USB_ABSENT
#define PIN_RTC_SQW_INT         23              // Active-LOW open-drain DS3231 SQW/INT

// Keypad ADC (Samsung 6-key resistor ladder — verified v2 mapping)
#define PIN_KEY1_ADC            26              // ADC0: MENU / AUTO / DOWN
#define PIN_KEY2_ADC            28              // ADC2: POWER / UP / INPUT
#define KEY1_ADC_CH             0
#define KEY2_ADC_CH             2

// ============================================================================
// Keypad ADC Thresholds (12-bit 0..4095, 3.3 V reference)
// ============================================================================
#define ADC_THRESH_BTN1_MAX     265     // < 266     -> MENU (KEY1) / POWER (KEY2)
#define ADC_THRESH_BTN2_MAX     869     // 266-869   -> DOWN (KEY1) / AUTO  (KEY2)
#define ADC_THRESH_BTN3_MAX     2000    // 870-2000  -> UP   (KEY1) / ENTER (KEY2)
#define ADC_THRESH_IDLE_MIN     3000    // >= 3000   -> IDLE (2001-2999 = deadband)
#define ADC_AVG_SAMPLES         8       // Multi-sample average per channel

// ============================================================================
// Power / Buzzer Safety Timings
// ============================================================================
#define BUZZER_CHIRP_MS         50
#define IP5306_KEY_PULSE_MS     100     // Manual single-shot wake pulse for bring-up test

#endif // TANK_CLOCK_CONFIG_H
