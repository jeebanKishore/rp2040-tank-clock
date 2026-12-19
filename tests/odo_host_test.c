#include <assert.h>
#include <stdio.h>
#include "../src/odo_engine.h"

int main(void) {
    odo_row_t r;
    const int pitch = 9;

    /* 1. Offset 0 at t0, pitch at t0+dur, monotonic without overshoot */
    odo_row_init(&r, "0");
    odo_row_set(&r, "1", 1, 1000u, 300u, 0u, false);
    assert(odo_cell_off(&r.c[0], pitch, 1000u) == 0);
    assert(odo_cell_off(&r.c[0], pitch, 1300u) == pitch);
    int prev = 0;
    for (uint32_t t = 1000u; t <= 1300u; t++) {
        int o = odo_cell_off(&r.c[0], pitch, t);
        assert(o >= prev && o <= pitch);
        prev = o;
    }

    /* 2. Overshoot peak is pitch+1 and settles to pitch */
    odo_row_init(&r, "0");
    odo_row_set(&r, "1", 1, 2000u, 300u, 0u, true);
    int max_o = 0;
    for (uint32_t t = 2000u; t <= 2300u; t++) {
        int o = odo_cell_off(&r.c[0], pitch, t);
        if (o > max_o) max_o = o;
    }
    assert(max_o == pitch + 1);
    assert(odo_cell_off(&r.c[0], pitch, 2300u) == pitch);

    /* 3. 3-cell change stagger delays left cells */
    odo_row_init(&r, "099");
    odo_row_set(&r, "100", 1, 500u, 300u, 70u, false);
    assert(r.c[2].t0 == 500u);
    assert(r.c[1].t0 == 570u);
    assert(r.c[0].t0 == 640u);
    assert(odo_cell_off(&r.c[2], pitch, 550u) > 0);
    assert(odo_cell_off(&r.c[1], pitch, 550u) == 0);
    assert(odo_cell_off(&r.c[0], pitch, 550u) == 0);

    /* 4. uint32 wrap near 0xFFFFFFF0 */
    odo_row_init(&r, "5");
    odo_row_set(&r, "6", 1, 0xFFFFFFF0u, 100u, 0u, false);
    assert(odo_cell_off(&r.c[0], pitch, 0xFFFFFFF0u) == 0);
    assert(odo_cell_off(&r.c[0], pitch, 0xFFFFFFF0u + 50u) > 0);
    assert(odo_cell_off(&r.c[0], pitch, 0xFFFFFFF0u + 100u) == pitch);

    /* 5. Length change produces instant settle */
    odo_row_init(&r, "12");
    odo_row_set(&r, "123", 1, 100u, 300u, 70u, true);
    assert(r.n == 3);
    assert(!odo_row_busy(&r, 100u));

    printf("odo_host_test PASS\n");
    return 0;
}
