// ============================================================================
// fx_engine.c — 15+ procedural 7x8 digit transition effects (integer-only)
// ============================================================================
// Renders each transition between old_cols and new_cols at progress p_q8
// (0 = fully old, 256 = fully new) via a caller-supplied pixel callback.
// Zero heap allocation; all randomness is deterministic from seed.
// ============================================================================

#include "fx_engine.h"

#define FX_W 7 // Glyph width in pixels
#define FX_H 8 // Glyph height in pixels

// Safely test whether pixel (c, r) is lit in a 7-column glyph buffer.
static inline bool px_lit(const uint8_t *cols, int c, int r) {
    if (!cols || c < 0 || c >= FX_W || r < 0 || r >= FX_H) return false;
    return (cols[c] & (1u << r)) != 0;
}

#define O(c, r) px_lit(old_cols, (c), (r))
#define N(c, r) px_lit(new_cols, (c), (r))
#define PUT(x, y) do { int _x = (x), _y = (y); if (_x >= 0 && _x < FX_W && _y >= 0 && _y < FX_H) put(_x, _y, ctx); } while (0)

// Fast 32-bit deterministic hash used for dissolve, sparkle, glitch, and melt.
static uint32_t hash32(uint32_t a, uint32_t b) {
    uint32_t h = a * 2654435761u ^ b * 2246822519u;
    h ^= h >> 15; h *= 2246822519u;
    h ^= h >> 13; h *= 3266489917u;
    h ^= h >> 16;
    return h;
}

// Q8 cubic ease-out: 1 - (1 - p)^3 for p in [0..256].
static uint32_t ease_q8(uint32_t p) {
    if (p >= 256u) return 256u;
    uint32_t q = 256u - p;
    return 256u - ((q * q * q) >> 16);
}

// Blit an entire 7x8 glyph via the caller's pixel callback.
static void draw_glyph(const uint8_t *cols, fx_put_fn put, void *ctx) {
    if (!cols) return;
    for (int c = 0; c < FX_W; c++) {
        for (int r = 0; r < FX_H; r++) {
            if (px_lit(cols, c, r)) put(c, r, ctx);
        }
    }
}

// Return the nominal base duration in ms for transition effect ID fx.
uint16_t fx_base_dur_ms(uint8_t fx) {
    static const uint16_t DUR[16] = {
        0, 420, 450, 380, 400, 360, 380, 460,
        420, 520, 300, 520, 560, 600, 600, 640
    };
    return (fx < 16u) ? DUR[fx] : 420u;
}

// Return the uppercase display name for transition effect ID fx (menu label).
const char *fx_name(uint8_t fx) {
    static const char *const NAMES[18] = {
        "NONE", "DISSOLVE", "SPARKLE", "SPLIT", "IRIS", "BLINDS",
        "CHECKER", "FLIP", "ZOOM", "MORPH", "GLITCH", "TYPEWRITER",
        "MATRIX", "MELT", "PACMAN", "TANK", "SHUFFLE", "HOUR SPECIAL"
    };
    return (fx < 18u) ? NAMES[fx] : "NONE";
}

// Render one frame of transition fx between old_cols and new_cols at p_q8.
void fx_render(uint8_t fx, const uint8_t *old_cols, const uint8_t *new_cols,
               uint16_t p_q8, uint32_t seed, fx_put_fn put, void *ctx) {
    if (!put) return;
    if (p_q8 == 0u) { draw_glyph(old_cols, put, ctx); return; }   // Start frame
    if (p_q8 >= 256u) { draw_glyph(new_cols, put, ctx); return; } // End frame
    uint32_t p = p_q8;

    switch (fx) {
        case FXX_DISSOLVE:
            // Deterministic per-pixel rank threshold cross-fade
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    uint32_t rank = hash32((uint32_t)(c * 8 + r), seed) % 56u;
                    bool lit = (rank * 256u < p * 56u) ? N(c, r) : O(c, r);
                    if (lit) PUT(c, r);
                }
            }
            break;

        case FXX_SPARKLE:
            // Random white noise flash peaking at midpoint p = 128
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    uint32_t i = (uint32_t)(c * 8 + r);
                    uint32_t h = hash32(i, seed + (p / 16u)) & 255u;
                    bool lit = (p < 128u) ? (O(c, r) || (h < p)) : (N(c, r) || (h < (256u - p)));
                    if (lit) PUT(c, r);
                }
            }
            break;

        case FXX_SPLIT: {
            // Left and right halves part outward, swap, and slide back together
            int k = (int)((ease_q8((p < 128u) ? p * 2u : (256u - p) * 2u) * 4u) / 256u);
            const uint8_t *src = (p < 128u) ? old_cols : new_cols;
            for (int c = 0; c < FX_W; c++) {
                int dx = (c <= 3) ? (c - k) : (c + k);
                for (int r = 0; r < FX_H; r++) {
                    if (px_lit(src, c, r)) PUT(dx, r);
                }
            }
            break;
        }

        case FXX_IRIS: {
            // Circular ring expands from center revealing the new glyph inside
            int R = (int)((ease_q8(p) * 10u) / 256u);
            int R2 = R * R;
            int Ro2 = (R + 2) * (R + 2);
            for (int c = 0; c < FX_W; c++) {
                int dx = 2 * c - 6;
                for (int r = 0; r < FX_H; r++) {
                    int dy = 2 * r - 7;
                    int d2 = dx * dx + dy * dy;
                    if (d2 >= R2 && d2 < Ro2) PUT(c, r);
                    else if (d2 < R2) { if (N(c, r)) PUT(c, r); }
                    else { if (O(c, r)) PUT(c, r); }
                }
            }
            break;
        }

        case FXX_BLINDS:
            // Alternating 4-row Venetian blinds flip progressively
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    uint32_t th = (uint32_t)((r & 3) * 56 + 16);
                    if ((p >= th) ? N(c, r) : O(c, r)) PUT(c, r);
                }
            }
            break;

        case FXX_CHECKER:
            // 2x2 checkerboard blocks swap in two staggered waves
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    int t = ((c >> 1) + (r >> 1)) & 1;
                    int th = t ? 180 : 90;
                    if ((int)p >= th - 12 && (int)p <= th + 12) continue;
                    if (((int)p >= th) ? N(c, r) : O(c, r)) PUT(c, r);
                }
            }
            break;

        case FXX_FLIP:
            // Mechanical split-flap card flip across the horizontal midline (row 4)
            if (p < 128u) {
                int h = 4 - (int)((ease_q8(p * 2u) * 4u) / 256u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < 4 - h; r++) { if (N(c, r)) PUT(c, r); }
                    if (h > 0) {
                        for (int d = 4 - h; d < 4; d++) {
                            int sr = ((d - (4 - h)) * 4) / h;
                            if (O(c, sr)) PUT(c, d);
                        }
                    }
                    for (int r = 4; r < 8; r++) { if (O(c, r)) PUT(c, r); }
                }
            } else {
                int h = (int)((ease_q8((p - 128u) * 2u) * 4u) / 256u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < 4; r++) { if (N(c, r)) PUT(c, r); }
                    for (int r = 4 + h; r < 8; r++) { if (O(c, r)) PUT(c, r); }
                    if (h > 0) {
                        for (int d = 4; d < 4 + h; d++) {
                            int sr = 4 + ((d - 4) * 4) / h;
                            if (N(c, sr)) PUT(c, d);
                        }
                    }
                }
            }
            break;

        case FXX_ZOOM: {
            // Shrink old glyph into center dot, then zoom new glyph out
            int s = (p < 128u) ? (256 - (int)ease_q8(p * 2u)) : (int)ease_q8((p - 128u) * 2u);
            if (s < 16) s = 16;
            if (s < 40) { PUT(3, 4); break; }
            const uint8_t *src = (p < 128u) ? old_cols : new_cols;
            for (int c = 0; c < FX_W; c++) {
                int sc = 3 + ((c - 3) * 256) / s;
                for (int r = 0; r < FX_H; r++) {
                    int sr = 4 + ((r - 4) * 256) / s;
                    if (px_lit(src, sc, sr)) PUT(c, r);
                }
            }
            break;
        }

        case FXX_MORPH: {
            // Pair lit pixels of old and new glyphs and linearly interpolate paths
            int8_t ax[56], ay[56], bx[56], by[56];
            int na = 0, nb = 0;
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    if (O(c, r)) { ax[na] = (int8_t)c; ay[na] = (int8_t)r; na++; }
                    if (N(c, r)) { bx[nb] = (int8_t)c; by[nb] = (int8_t)r; nb++; }
                }
            }
            int n = (na > nb) ? na : nb;
            int ep = (int)ease_q8(p);
            for (int i = 0; i < n; i++) {
                int x0 = (na > 0) ? ax[(i * na) / n] : 3;
                int y0 = (na > 0) ? ay[(i * na) / n] : 4;
                int x1 = (nb > 0) ? bx[(i * nb) / n] : 3;
                int y1 = (nb > 0) ? by[(i * nb) / n] : 4;
                int x = x0 + ((x1 - x0) * ep + ((x1 >= x0) ? 128 : -128)) / 256;
                int y = y0 + ((y1 - y0) * ep + ((y1 >= y0) ? 128 : -128)) / 256;
                PUT(x, y);
            }
            break;
        }

        case FXX_GLITCH: {
            // Horizontal row jitter and random dropped column before snapping clean
            uint32_t frame = p / 24u;
            bool blank_col = (hash32(99u, seed + frame) & 1u) != 0;
            int bcol = (int)(hash32(77u, seed + frame) % FX_W);
            const uint8_t *src = (p < 150u) ? old_cols : new_cols;
            bool do_shift = (p < 190u);
            for (int r = 0; r < FX_H; r++) {
                uint32_t h = hash32((uint32_t)r, seed + frame);
                int sh = (do_shift && (h & 4u)) ? ((int)(h % 3u) - 1) : 0;
                for (int c = 0; c < FX_W; c++) {
                    if (do_shift && blank_col && c == bcol) continue;
                    if (px_lit(src, c, r)) PUT(c + sh, r);
                }
            }
            break;
        }

        case FXX_TYPEWRITER:
            // Cursor sweeps left erasing old glyph, then sweeps right typing new
            if (p < 128u) {
                int k = 6 - (int)((p * 8u) / 128u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (c == k) PUT(c, r);
                        else if (c < k && O(c, r)) PUT(c, r);
                    }
                }
            } else {
                int k = (int)(((p - 128u) * 8u) / 128u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (c == k) PUT(c, r);
                        else if (c < k && N(c, r)) PUT(c, r);
                    }
                }
            }
            break;

        case FXX_MATRIX:
            // Old glyph drops off the bottom; new glyph rains down column-by-column
            if (p < 96u) {
                int drop = (int)((p * 8u) / 96u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (O(c, r)) PUT(c, r + drop);
                    }
                }
            }
            for (int c = 0; c < FX_W; c++) {
                uint32_t pc = 96u + (uint32_t)c * 14u;
                if (p > pc) {
                    uint32_t d = ((p - pc) * 8u) / 48u;
                    if (d > 8u) d = 8u;
                    int off = 8 - (int)d;
                    for (int r = 0; r < FX_H; r++) {
                        if (N(c, r)) PUT(c, r - off);
                    }
                }
            }
            break;

        case FXX_MELT:
            // Columns melt downward at pseudo-random speeds while new dissolves in
            if (p < 160u) {
                for (int c = 0; c < FX_W; c++) {
                    uint32_t vc = 1u + (hash32((uint32_t)c, seed) % 3u);
                    int drop = (int)((p * vc * 8u) / (3u * 160u));
                    for (int r = 0; r < FX_H; r++) {
                        if (O(c, r)) PUT(c, r + drop);
                    }
                }
            }
            if (p >= 128u) {
                uint32_t p2 = (p - 128u) * 2u;
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        uint32_t rank = hash32((uint32_t)(c * 8 + r), seed) % 56u;
                        if (rank * 256u < p2 * 56u && N(c, r)) PUT(c, r);
                    }
                }
            }
            break;

        case FXX_PACMAN: {
            // Animated chomping Pac-Man sweeps left-to-right eating old, leaving new
            static const uint8_t PAC_OPEN[5]   = {0x0E, 0x1C, 0x18, 0x1C, 0x0E};
            static const uint8_t PAC_CLOSED[5] = {0x0E, 0x1F, 0x1F, 0x1F, 0x0E};
            int px = -4 + (int)((p * 12u) / 256u);
            for (int c = 0; c < FX_W; c++) {
                for (int r = 0; r < FX_H; r++) {
                    if (c < px + 2) { if (N(c, r)) PUT(c, r); }
                    else if (c > px + 4) { if (O(c, r)) PUT(c, r); }
                }
            }
            const uint8_t *spr = ((p / 32u) & 1u) ? PAC_OPEN : PAC_CLOSED;
            for (int sr = 0; sr < 5; sr++) {
                for (int sc = 0; sc < 5; sc++) {
                    if (spr[sr] & (1u << (4 - sc))) PUT(px + sc, 2 + sr);
                }
            }
            break;
        }

        case FXX_TANK:
            // Projectile hits old glyph, blasts pixels outward, reforms into new
            if (p < 70u) {
                draw_glyph(old_cols, put, ctx);
                int bx = -2 + (int)((p * 6u) / 70u);
                PUT(bx, 4);
                PUT(bx + 1, 4);
            } else if (p < 170u) {
                int e = (int)((p - 70u) * 2u);
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        if (O(c, r)) {
                            int nx = c + ((c - 3) * e) / 128;
                            int ny = r + ((r - 4) * e) / 128;
                            PUT(nx, ny);
                        }
                    }
                }
            } else {
                uint32_t p2 = (p - 170u) * 3u;
                for (int c = 0; c < FX_W; c++) {
                    for (int r = 0; r < FX_H; r++) {
                        uint32_t rank = hash32((uint32_t)(c * 8 + r), seed) % 56u;
                        if (rank * 256u < p2 * 56u && N(c, r)) PUT(c, r);
                    }
                }
            }
            break;

        default:
            draw_glyph(new_cols, put, ctx);
            break;
    }
}
