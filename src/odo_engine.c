#include "odo_engine.h"
#include <string.h>

void odo_row_init(odo_row_t *r, const char *s) {
    memset(r, 0, sizeof(*r));
    if (!s) return;
    size_t len = strlen(s);
    if (len > ODO_MAX_CELLS) len = ODO_MAX_CELLS;
    r->n = (uint8_t)len;
    for (uint8_t i = 0; i < r->n; i++) {
        r->c[i].from = s[i];
        r->c[i].to = s[i];
        r->c[i].dir = 1;
        r->c[i].ovs = 0;
        r->c[i].t0 = 0;
        r->c[i].dur = 0;
    }
}

void odo_row_set(odo_row_t *r, const char *s, int8_t dir, uint32_t now,
                 uint16_t dur, uint16_t stagger, bool ovs) {
    if (!s) return;
    size_t len = strlen(s);
    if (len > ODO_MAX_CELLS) len = ODO_MAX_CELLS;
    if (len != r->n) {
        odo_row_init(r, s);
        return;
    }
    uint32_t k = 0;
    for (int i = (int)r->n - 1; i >= 0; i--) {
        odo_cell_t *c = &r->c[i];
        if (c->to != s[i]) {
            if (dur == 0) {
                c->from = s[i];
                c->to = s[i];
                c->dur = 0;
                c->t0 = now;
            } else {
                c->from = c->to;
                c->to = s[i];
                c->dir = (dir >= 0) ? 1 : -1;
                c->ovs = ovs ? 1u : 0u;
                c->dur = dur;
                c->t0 = now + k * (uint32_t)stagger;
                k++;
            }
        }
    }
}

bool odo_row_busy(const odo_row_t *r, uint32_t now) {
    for (uint8_t i = 0; i < r->n; i++) {
        const odo_cell_t *c = &r->c[i];
        if (c->from != c->to && c->dur > 0 && (int32_t)(now - c->t0) < (int32_t)c->dur) {
            return true;
        }
    }
    return false;
}

int odo_cell_off(const odo_cell_t *c, int pitch, uint32_t now) {
    if (c->from == c->to || c->dur == 0) return pitch;
    int32_t e = (int32_t)(now - c->t0);
    if (e <= 0) return 0;
    if (e >= (int32_t)c->dur) return pitch;

    if (!c->ovs) {
        uint32_t p = ((uint32_t)e * 256u) / c->dur;
        uint32_t q = 256u - p;
        uint32_t eo = 256u - ((q * q * q) >> 16);
        return (int)((eo * (uint32_t)pitch + 128u) >> 8);
    }

    uint32_t split = ((uint32_t)c->dur * 8u) / 10u;
    if (split == 0) split = 1;
    if ((uint32_t)e < split) {
        uint32_t p = ((uint32_t)e * 256u) / split;
        uint32_t q = 256u - p;
        uint32_t eo = 256u - ((q * q * q) >> 16);
        return (int)((eo * (uint32_t)(pitch + 1) + 128u) >> 8);
    } else {
        uint32_t rem = (uint32_t)c->dur - split;
        if (rem == 0) return pitch;
        uint32_t t = (uint32_t)e - split;
        int peak = pitch + 1;
        return peak - (int)((t * (uint32_t)(peak - pitch)) / rem);
    }
}

void odo_cell_draw(const odo_cell_t *c, int x, int y, int h, int pitch,
                   uint32_t now, odo_glyph_fn g, void *ctx) {
    if (!g) return;
    int clip_y0 = y;
    int clip_y1 = y + h;
    if (c->from == c->to || c->dur == 0 || (int32_t)(now - c->t0) >= (int32_t)c->dur) {
        g(c->to, x, y, clip_y0, clip_y1, ctx);
        return;
    }
    int32_t e = (int32_t)(now - c->t0);
    if (e <= 0) {
        g(c->from, x, y, clip_y0, clip_y1, ctx);
        return;
    }
    int o = odo_cell_off(c, pitch, now);
    if (c->dir > 0) {
        g(c->from, x, y - o, clip_y0, clip_y1, ctx);
        g(c->to,   x, y + pitch - o, clip_y0, clip_y1, ctx);
    } else {
        g(c->from, x, y + o, clip_y0, clip_y1, ctx);
        g(c->to,   x, y - pitch + o, clip_y0, clip_y1, ctx);
    }
}
