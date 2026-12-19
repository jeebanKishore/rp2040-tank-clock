#pragma once
#include <stdint.h>
#include <stdbool.h>

#define ODO_MAX_CELLS 12

typedef void (*odo_glyph_fn)(char ch, int x, int y, int clip_y0, int clip_y1, void *ctx);

typedef struct {
    char from, to;
    int8_t dir;
    uint8_t ovs;
    uint32_t t0;
    uint16_t dur;
} odo_cell_t;

typedef struct {
    odo_cell_t c[ODO_MAX_CELLS];
    uint8_t n;
} odo_row_t;

void odo_row_init(odo_row_t *r, const char *s);                 /* settled, no anim */
void odo_row_set(odo_row_t *r, const char *s, int8_t dir, uint32_t now,
                 uint16_t dur, uint16_t stagger, bool ovs);      /* dir +1 up, -1 down */
bool odo_row_busy(const odo_row_t *r, uint32_t now);
int  odo_cell_off(const odo_cell_t *c, int pitch, uint32_t now); /* px, 0..pitch(+1) */
void odo_cell_draw(const odo_cell_t *c, int x, int y, int h, int pitch,
                   uint32_t now, odo_glyph_fn g, void *ctx);
