// ============================================================================
// odo_engine.c — Smooth mechanical odometer rolling-digit animation engine
// ============================================================================
// Integer-only cubic ease-out with optional 1-pixel overshoot settle and
// right-to-left carry stagger. Zero heap allocation.
// ============================================================================

#include "odo_engine.h"
#include <string.h>

// Initialize all cells of an odometer row directly to string s (no animation).
void odo_row_init(odo_row_t *r, const char *s) {
    memset(r, 0, sizeof(*r));               // Clear all cell state
    if (!s) return;                         // Guard against NULL pointer
    size_t len = strlen(s);                 // Measure source length
    if (len > ODO_MAX_CELLS) len = ODO_MAX_CELLS; // Clamp to fixed cell buffer
    r->n = (uint8_t)len;                    // Store active cell count
    for (uint8_t i = 0; i < r->n; i++) {
        r->c[i].from = s[i];                // Start == target (stationary)
        r->c[i].to = s[i];
        r->c[i].dir = 1;                    // Default upward roll direction
        r->c[i].ovs = 0;                    // No overshoot
        r->c[i].t0 = 0;
        r->c[i].dur = 0;
    }
}

// Transition an odometer row to string s, staggering changed cells right-to-left
// so carries ripple naturally from ones digit outward.
void odo_row_set(odo_row_t *r, const char *s, int8_t dir, uint32_t now,
                 uint16_t dur, uint16_t stagger, bool ovs) {
    if (!s) return;
    size_t len = strlen(s);
    if (len > ODO_MAX_CELLS) len = ODO_MAX_CELLS;
    if (len != r->n) {
        odo_row_init(r, s);                 // Length change -> snap cleanly
        return;
    }
    uint32_t k = 0;                         // Counter of changed cells for stagger
    for (int i = (int)r->n - 1; i >= 0; i--) {
        odo_cell_t *c = &r->c[i];
        if (c->from != c->to && (c->dur == 0 || (int32_t)(now - c->t0) >= (int32_t)c->dur)) {
            c->from = c->to;                // Finalize completed roll to prevent 24.85d wraparound
            c->dur = 0;
        }
        if (c->to != s[i]) {
            if (dur == 0) {
                c->from = s[i];             // Zero duration -> immediate snap
                c->to = s[i];
                c->dur = 0;
                c->t0 = now;
            } else {
                c->from = c->to;            // Roll from previous target
                c->to = s[i];
                c->dir = (dir >= 0) ? 1 : -1;
                c->ovs = ovs ? 1u : 0u;
                c->dur = dur;
                c->t0 = now + k * (uint32_t)stagger; // Delay by carry index
                k++;
            }
        }
    }
}

// Return true if any cell in the row is still mid-roll at timestamp now.
bool odo_row_busy(const odo_row_t *r, uint32_t now) {
    for (uint8_t i = 0; i < r->n; i++) {
        const odo_cell_t *c = &r->c[i];
        if (c->from != c->to && c->dur > 0 && (int32_t)(now - c->t0) < (int32_t)c->dur) {
            return true;                    // Active animation still running
        }
    }
    return false;
}

// Compute the vertical pixel offset (0..pitch, or pitch+1 with overshoot)
// for a single rolling cell using integer cubic ease-out: 1 - (1 - p)^3.
int odo_cell_off(const odo_cell_t *c, int pitch, uint32_t now) {
    if (c->from == c->to || c->dur == 0) return pitch; // Finished / static
    int32_t e = (int32_t)(now - c->t0);                // Elapsed ms (may be < 0)
    if (e <= 0) return 0;                              // Waiting for stagger delay
    if (e >= (int32_t)c->dur) return pitch;            // Animation complete

    if (!c->ovs) {
        uint32_t p = ((uint32_t)e * 256u) / c->dur;    // Q8 normalized progress 0..256
        uint32_t q = 256u - p;                         // Remaining fraction (1 - p)
        uint32_t eo = 256u - ((q * q * q) >> 16);      // Cubic ease-out in Q8
        return (int)((eo * (uint32_t)pitch + 128u) >> 8); // Rounded pixel offset
    }

    // Overshoot curve: first 70% eases to pitch + 1, final 30% settles back to pitch
    uint32_t split = ((uint32_t)c->dur * 7u) / 10u;
    if (split == 0) split = 1;                         // Guard against div-by-zero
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
        return peak - (int)((t * 1u + rem / 2u) / rem); // Linear settle back to pitch
    }
}

// Render one odometer cell clipped vertically to [y, y + h) using callback g.
void odo_cell_draw(const odo_cell_t *c, int x, int y, int h, int pitch,
                   uint32_t now, odo_glyph_fn g, void *ctx) {
    if (!g) return;
    int clip_y0 = y;                        // Top clip edge
    int clip_y1 = y + h;                    // Bottom clip edge (exclusive)
    if (c->from == c->to || c->dur == 0 || (int32_t)(now - c->t0) >= (int32_t)c->dur) {
        g(c->to, x, y, clip_y0, clip_y1, ctx); // Draw settled target glyph
        return;
    }
    int32_t e = (int32_t)(now - c->t0);
    if (e <= 0) {
        g(c->from, x, y, clip_y0, clip_y1, ctx); // Still waiting for stagger
        return;
    }
    int o = odo_cell_off(c, pitch, now);    // Current roll displacement in pixels
    if (c->dir > 0) {
        g(c->from, x, y - o, clip_y0, clip_y1, ctx);         // Outgoing scrolls up
        g(c->to,   x, y + pitch - o, clip_y0, clip_y1, ctx); // Incoming enters below
    } else {
        g(c->from, x, y + o, clip_y0, clip_y1, ctx);         // Outgoing scrolls down
        g(c->to,   x, y - pitch + o, clip_y0, clip_y1, ctx); // Incoming enters above
    }
}
