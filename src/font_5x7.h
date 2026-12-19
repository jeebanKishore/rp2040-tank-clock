#ifndef FONT_5X7_H
#define FONT_5X7_H

#include <stdint.h>

// Select active UI/alphabet font style (0=CLASSIC, 1=IBM BIOS, 2=ARCADE, 3=SPECTRUM)
void font5x7_set_style(uint8_t style_id);

// Returns 5 column bytes (bit0 = top row, bit6 = bottom row) for ASCII 0x20..0x7A
const uint8_t *font5x7_get_cols(char ch);

// Returns trimmed proportional width (3 for space, 1..5 otherwise) and pointer to first non-empty col
uint8_t font5x7_get_glyph(char ch, const uint8_t **out_cols);

// Measures total pixel width of text using proportional widths + 1 px inter-glyph gap
int font5x7_measure_text(const char *text);

#endif // FONT_5X7_H
