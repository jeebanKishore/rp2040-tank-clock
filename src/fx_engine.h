#pragma once
#include <stdint.h>
#include <stdbool.h>

enum {
    FXX_NONE = 0, FXX_DISSOLVE, FXX_SPARKLE, FXX_SPLIT, FXX_IRIS, FXX_BLINDS,
    FXX_CHECKER, FXX_FLIP, FXX_ZOOM, FXX_MORPH, FXX_GLITCH, FXX_TYPEWRITER,
    FXX_MATRIX, FXX_MELT, FXX_PACMAN, FXX_TANK,          /* 1..15 */
    FXX_SHUFFLE = 16, FXX_HOUR_SPECIAL = 17, FXX_COUNT_REAL = 16
};

/* Cell = 7 cols x 8 rows. Glyph columns: bit r of cols[c] = row r (row 0 top).
   old/new may be NULL (blank digit). p_q8 = progress 0..256. seed varies per transition.
   put(x,y,ctx) is called for every lit pixel; x 0..6, y 0..7 (the engine must clip). */
typedef void (*fx_put_fn)(int x, int y, void *ctx);

void     fx_render(uint8_t fx, const uint8_t *old_cols, const uint8_t *new_cols,
                   uint16_t p_q8, uint32_t seed, fx_put_fn put, void *ctx);
uint16_t fx_base_dur_ms(uint8_t fx);   /* nominal duration before anim_scale_dur */
const char *fx_name(uint8_t fx);       /* "DISSOLVE", ... */
