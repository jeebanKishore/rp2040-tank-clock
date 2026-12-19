#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/fx_engine.h"
#include "../src/font_bold7x8.h"

static uint8_t g_fb[8];
static int g_oob = 0;

static void put_cb(int x, int y, void *ctx) {
    (void)ctx;
    if (x < 0 || x >= 7 || y < 0 || y >= 8) { g_oob++; return; }
    g_fb[y] |= (uint8_t)(1u << x);
}

static void glyph_to_fb(const uint8_t *cols, uint8_t out[8]) {
    memset(out, 0, 8);
    if (!cols) return;
    for (int c = 0; c < 7; c++) {
        for (int r = 0; r < 8; r++) {
            if (cols[c] & (1u << r)) out[r] |= (uint8_t)(1u << c);
        }
    }
}

static void print_preview(uint8_t fx, uint8_t d0, uint8_t d1) {
    uint8_t frames[9][8];
    const uint8_t *oc = font_bold7x8_digit(d0);
    const uint8_t *nc = font_bold7x8_digit(d1);
    for (int f = 0; f < 9; f++) {
        memset(g_fb, 0, 8);
        fx_render(fx, oc, nc, (uint16_t)(f * 32), 0x12345678u, put_cb, NULL);
        memcpy(frames[f], g_fb, 8);
    }
    printf("=== %u: %s (%u -> %u) ===\n", (unsigned)fx, fx_name(fx), (unsigned)d0, (unsigned)d1);
    for (int r = 0; r < 8; r++) {
        for (int f = 0; f < 9; f++) {
            for (int c = 0; c < 7; c++) {
                putchar((frames[f][r] & (1u << c)) ? '#' : '.');
            }
            putchar(' ');
        }
        putchar('\n');
    }
    putchar('\n');
}

int main(void) {
    uint8_t exp_old[8], exp_new[8], det_a[8];
    for (uint8_t fx = 1; fx <= 15; fx++) {
        print_preview(fx, 3, 8);
        if (fx == FXX_MORPH) print_preview(fx, 1, 0);
        for (uint8_t a = 0; a < 10; a++) {
            const uint8_t *oc = font_bold7x8_digit(a);
            glyph_to_fb(oc, exp_old);
            for (uint8_t b = 0; b < 10; b++) {
                const uint8_t *nc = font_bold7x8_digit(b);
                glyph_to_fb(nc, exp_new);

                memset(g_fb, 0, 8);
                fx_render(fx, oc, nc, 0, 42u, put_cb, NULL);
                assert(memcmp(g_fb, exp_old, 8) == 0);

                memset(g_fb, 0, 8);
                fx_render(fx, oc, nc, 256, 42u, put_cb, NULL);
                assert(memcmp(g_fb, exp_new, 8) == 0);

                memset(g_fb, 0, 8);
                fx_render(fx, oc, nc, 128, 42u, put_cb, NULL);
                memcpy(det_a, g_fb, 8);
                memset(g_fb, 0, 8);
                fx_render(fx, oc, nc, 128, 42u, put_cb, NULL);
                assert(memcmp(g_fb, det_a, 8) == 0);
            }
        }
    }
    assert(g_oob == 0);
    printf("ALL PASS\n");
    return 0;
}
