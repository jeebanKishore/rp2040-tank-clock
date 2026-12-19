#include <assert.h>
#include <stdio.h>
#include "../src/odo_engine.h"

int main(void) {
    odo_row_t r;
    const int pitch = 9;

    /* 1. Off is 0 at t0 and equals pitch at t0+dur (both ovs modes) */
    for (int ovs = 0; ovs <= 1; ovs++) {
        odo_row_init(&r, "0");
        odo_row_set(&r, "1", 1, 1000u, 300u, 0u, ovs != 0);
        assert(odo_cell_off(&r.c[0], pitch, 1000u) == 0);
        assert(odo_cell_off(&r.c[0], pitch, 1300u) == pitch);
        if (!ovs) {
            int prev = 0;
            for (uint32_t t = 1000u; t <= 1300u; t++) {
                int o = odo_cell_off(&r.c[0], pitch, t);
                assert(o >= prev && o <= pitch);
                prev = o;
            }
        } else {
            int max_o = 0;
            for (uint32_t t = 1000u; t <= 1300u; t++) {
                int o = odo_cell_off(&r.c[0], pitch, t);
                if (o > max_o) max_o = o;
            }
            assert(max_o == pitch + 1);
        }
    }

    /* 2. Stagger: "0959" -> "1000", t0 increases right->left */
    odo_row_init(&r, "0959");
    odo_row_set(&r, "1000", 1, 500u, 300u, 70u, false);
    assert(r.c[3].t0 == 500u);
    assert(r.c[2].t0 == 570u);
    assert(r.c[1].t0 == 640u);
    assert(r.c[0].t0 == 710u);

    /* 3. uint32 wrap near 0xFFFFFF00 */
    odo_row_init(&r, "5");
    odo_row_set(&r, "6", 1, 0xFFFFFF00u, 300u, 0u, false);
    assert(odo_cell_off(&r.c[0], pitch, 0xFFFFFF00u) == 0);
    assert(odo_cell_off(&r.c[0], pitch, 0xFFFFFF00u + 150u) > 0);
    assert(odo_cell_off(&r.c[0], pitch, 0xFFFFFF00u + 300u) == pitch);

    /* 4. Length change produces instant settle */
    odo_row_init(&r, "12");
    odo_row_set(&r, "123", 1, 100u, 300u, 70u, true);
    assert(r.n == 3);
    assert(!odo_row_busy(&r, 100u));

    printf("ALL PASS\n");
    return 0;
}
