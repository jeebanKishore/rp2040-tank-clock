#ifndef FONT_BOLD7X8_H
#define FONT_BOLD7X8_H

#include <stdint.h>

// Select active 7x8 clock digit font style (0=CLASSIC, 1=IBM BIOS, 2=ARCADE, 3=SPECTRUM)
void font_bold7x8_set_style(uint8_t style_id);

// Full-height 7x8 clock digits (bit0=top .. bit7=bottom)
const uint8_t *font_bold7x8_digit(uint8_t digit);

// 4x5 'A' / 'P' glyph for Module [0] AM/PM indicator (bits 0..4)
const uint8_t *font_bold7x8_ampm(char ch);

#endif // FONT_BOLD7X8_H
