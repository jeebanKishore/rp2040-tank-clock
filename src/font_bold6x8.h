#ifndef FONT_BOLD6X8_H
#define FONT_BOLD6X8_H

#include <stdint.h>

// Thick 6x8 clock digits (2-pixel strokes, bit0=top .. bit7=bottom)
// Returns 6 column bytes for '0'..'9', or NULL if not a digit.
const uint8_t *font_bold6x8_digit(uint8_t digit);

// 2-pixel-wide colon (bit0=top .. bit7=bottom)
const uint8_t *font_bold6x8_colon(void);

// Compact 4x5 'A' / 'P' / 'M' badges for 12H AM/PM indicator
const uint8_t *font_badge4x5(char ch);

#endif // FONT_BOLD6X8_H
