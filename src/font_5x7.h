#ifndef FONT_5X7_H
#define FONT_5X7_H

#include <stdint.h>

// Returns 5 column bytes (bit0 = top row, bit6 = bottom row) for ASCII 0x20..0x5F
const uint8_t *font5x7_get_cols(char ch);

#endif // FONT_5X7_H
