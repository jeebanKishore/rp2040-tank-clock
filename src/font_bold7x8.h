#ifndef FONT_BOLD7X8_H
#define FONT_BOLD7X8_H

#include <stdint.h>

// Full-height 7x8 thick clock digits (2-pixel strokes, bit0=top .. bit7=bottom)
const uint8_t *font_bold7x8_digit(uint8_t digit);

// 4x5 'A' / 'P' glyph for Module [0] AM/PM indicator (bits 0..4)
const uint8_t *font_bold7x8_ampm(char ch);

#endif // FONT_BOLD7X8_H
