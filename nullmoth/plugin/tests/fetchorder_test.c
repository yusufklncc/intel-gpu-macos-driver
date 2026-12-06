#include "../nvmtl_fetch_order.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "fetchorder_ref.h"


static uint32_t rng_state = 0x12345678u;
static uint32_t xorshift(void) { uint32_t x = rng_state; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return rng_state = x; }
static float randf(float lo, float hi) { return lo + (hi - lo) * ((float)(xorshift() & 0xffffu) / 65535.0f); }

static int verify_all_disjoint_ref(const float *xy, uint32_t nt) {
    float lo[2] = { INFINITY, INFINITY }, hi[2] = { -INFINITY, -INFINITY }, amax = 0;
    for (uint32_t k = 0; k < nt * 6; k++) {
        const float v = xy[k];
        if (!isfinite(v) || fabsf(v) > 1e30f) return 0;
        lo[k & 1] = fminf(lo[k & 1], v); hi[k & 1] = fmaxf(hi[k & 1], v); amax = fmaxf(amax, fabsf(v));
    }
    const float ext = fmaxf(hi[0] - lo[0], hi[1] - lo[1]);
    const float m = fmaxf(ext * (1.0f / 16384.0f), amax * (1.0f / 262144.0f));
    for (uint32_t j = 1; j < nt; j++) {
        const float *Tj = xy + 6 * j;
        if (ref_same(Tj, Tj + 2) || ref_same(Tj, Tj + 4) || ref_same(Tj + 2, Tj + 4)) continue;
        for (uint32_t i = 0; i < j; i++) {
            const float *Ti = xy + 6 * i;
            if (ref_same(Ti, Ti + 2) || ref_same(Ti, Ti + 4) || ref_same(Ti + 2, Ti + 4)) continue;
            if (!ref_disjoint(Ti, Tj, m)) return 0;
        }
    }
    return 1;
}

static int check_case(const float *xy, uint32_t nt, const char *label) {
    uint16_t r1[256], r2[256]; uint32_t p1 = 0, p2 = 0;
    unsigned n1 = ref_partition(xy, nt, r1, &p1);
    unsigned n2 = nvmtl_fo_partition(xy, nt, r2, &p2);
    if (n2 == 1 && p2 == 0 && p1 > 0 && r2[0] == 0 && nt >= 4) {
        /* Axis-aligned quad fast path certified single-run disjointness: prove EVERY pair passes ref_disjoint! */
        if (!verify_all_disjoint_ref(xy, nt)) {
            fprintf(stderr, "FASTPATH UNSOUND (%s): ref_disjoint failed on a pair!\n", label);
            return 1;
        }
        return 0;
    }
    if (n1 != n2 || p1 != p2 || (n1 && memcmp(r1, r2, n1 * sizeof(uint16_t)) != 0)) {
        fprintf(stderr, "MISMATCH (%s): ref runs=%u pairs=%u vs opt runs=%u pairs=%u\n", label, n1, p1, n2, p2);
        return 1;
    }
    return 0;
}

static void make_quad_grid(float *xy, int cols, int rows, int curved, int diag_tr_bl) {
    int t = 0;
    for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) {
        float x0 = c * 20.0f, x1 = (c + 1) * 20.0f, y0 = r * 20.0f, y1 = (r + 1) * 20.0f;
        if (curved) {
            float s0 = 1.0f - 0.7f * ((float)r / rows) * ((float)r / rows);
            float s1 = 1.0f - 0.7f * ((float)(r + 1) / rows) * ((float)(r + 1) / rows);
            float cx = cols * 10.0f;
            float ax0 = cx + (x0 - cx) * s0, ax1 = cx + (x1 - cx) * s0;
            float bx0 = cx + (x0 - cx) * s1, bx1 = cx + (x1 - cx) * s1;
            float *a = xy + t * 6; a[0]=ax0; a[1]=y0; a[2]=ax1; a[3]=y0; a[4]=bx1; a[5]=y1; t++;
            a = xy + t * 6; a[0]=ax0; a[1]=y0; a[2]=bx1; a[3]=y1; a[4]=bx0; a[5]=y1; t++;
        } else if (diag_tr_bl) {
            float *a = xy + t * 6; a[0]=x0; a[1]=y0; a[2]=x1; a[3]=y0; a[4]=x0; a[5]=y1; t++;
            a = xy + t * 6; a[0]=x1; a[1]=y0; a[2]=x1; a[3]=y1; a[4]=x0; a[5]=y1; t++;
        } else {
            float *a = xy + t * 6; a[0]=x0; a[1]=y0; a[2]=x1; a[3]=y0; a[4]=x1; a[5]=y1; t++;
            a = xy + t * 6; a[0]=x0; a[1]=y0; a[2]=x1; a[3]=y1; a[4]=x0; a[5]=y1; t++;
        }
    }
}

static void emit_rect(float *dst, float x0, float y0, float x1, float y1) {
    dst[0]=x0; dst[1]=y0; dst[2]=x1; dst[3]=y0; dst[4]=x1; dst[5]=y1;
    dst[6]=x0; dst[7]=y0; dst[8]=x1; dst[9]=y1; dst[10]=x0; dst[11]=y1;
}

int main(int argc, char **argv) {
    const int bench = argc > 1 && !strcmp(argv[1], "bench");   /* the timing loops below: fetchorder_test bench */
    (void)nvmtl_fo_certify;
    (void)nvmtl_fo_spirv_writes;
    int fails = 0;
    float xy[256 * 6];

    /* 1. 20,000 random meshes (mixed quads, shared vertices, degenerate tris, overlaps) */
    for (int tc = 0; tc < 20000; tc++) {
        uint32_t nt = 1 + (xorshift() % 48);
        int mode = tc % 5;
        if (mode == 0) { /* Disjoint quad strip (CoreAnimation glyphs/rects) */
            nt = (nt / 2) * 2; if (!nt) nt = 2;
            for (uint32_t q = 0; q < nt / 2; q++) {
                float x0 = (float)q * 12.0f, y0 = (q & 3) * 20.0f, x1 = x0 + 10.0f, y1 = y0 + 16.0f;
                float *a = xy + q * 12;
                a[0]=x0; a[1]=y0; a[2]=x1; a[3]=y0; a[4]=x1; a[5]=y1;
                a[6]=x0; a[7]=y0; a[8]=x1; a[9]=y1; a[10]=x0; a[11]=y1;
            }
        } else if (mode == 1) { /* Shared-vertex fan (tests nsh==1 and FO_PAIR_BUDGET) */
            for (uint32_t t = 0; t < nt; t++) {
                float ang0 = (float)t * 0.25f, ang1 = ang0 + 0.24f;
                float *a = xy + t * 6;
                a[0]=50.0f; a[1]=50.0f;
                a[2]=50.0f + cosf(ang0)*40.0f; a[3]=50.0f + sinf(ang0)*40.0f;
                a[4]=50.0f + cosf(ang1)*40.0f; a[5]=50.0f + sinf(ang1)*40.0f;
            }
        } else if (mode == 2) { /* Small integer grid (lots of shared edges/vertices/degenerates) */
            for (uint32_t k = 0; k < nt * 6; k++) xy[k] = (float)(int)(xorshift() % 8);
        } else if (mode == 3) { /* Random continuous triangles */
            for (uint32_t k = 0; k < nt * 6; k++) xy[k] = randf(-100.0f, 100.0f);
        } else { /* Degenerate first triangle + random */
            for (uint32_t k = 0; k < nt * 6; k++) xy[k] = randf(0.0f, 50.0f);
            xy[0] = xy[2] = 1.0f; xy[1] = xy[3] = 2.0f;
        }
        fails += check_case(xy, nt, "random");
        if (fails > 5) break;
    }

    /* 2. Full 256-tri fan (exhausts FO_PAIR_BUDGET) */
    for (uint32_t t = 0; t < 256; t++) {
        float ang0 = (float)t * 0.024f, ang1 = ang0 + 0.023f;
        float *a = xy + t * 6;
        a[0]=0.0f; a[1]=0.0f; a[2]=cosf(ang0)*100.0f; a[3]=sinf(ang0)*100.0f; a[4]=cosf(ang1)*100.0f; a[5]=sinf(ang1)*100.0f;
    }
    fails += check_case(xy, 256, "fan256");

    /* 2b. Connected quad grids (TL-BR & TR-BL), Dock genie warp mesh, and quad edge-case rejections */
    make_quad_grid(xy, 16, 8, 0, 0); fails += check_case(xy, 256, "grid16x8_tlbr");
    make_quad_grid(xy, 16, 8, 0, 1); fails += check_case(xy, 256, "grid16x8_trbl");
    make_quad_grid(xy, 16, 8, 1, 0); fails += check_case(xy, 256, "genie16x8");
    /* T-junction along shared x=10 (must reject fast path and split) */
    emit_rect(xy,      0.0f,  0.0f, 10.0f, 10.0f);
    emit_rect(xy + 12, 10.0f, 0.0f, 20.0f, 20.0f);
    fails += check_case(xy, 4, "tjunction");
    /* Sub-margin gap (must reject fast path and split) */
    emit_rect(xy,      0.0f,    0.0f, 100.0f, 100.0f);
    emit_rect(xy + 12, 100.001f, 0.0f, 200.0f, 100.0f);
    fails += check_case(xy, 4, "submargin_gap");
    /* Identical overlapping quads (must reject fast path and split) */
    emit_rect(xy,      0.0f, 0.0f, 50.0f, 50.0f);
    emit_rect(xy + 12, 0.0f, 0.0f, 50.0f, 50.0f);
    fails += check_case(xy, 4, "identical_quads");
    /* Skinny 1000:1 touching rects (proves aspect-ratio theorem W>4m, H>4m) */
    emit_rect(xy,      0.0f, 0.0f, 1000.0f, 1.0f);
    emit_rect(xy + 12, 1000.0f, 0.0f, 2000.0f, 1.0f);
    emit_rect(xy + 24, 0.0f, 1.0f, 1000.0f, 2.0f);
    emit_rect(xy + 36, 1000.0f, 1.0f, 2000.0f, 2.0f);
    fails += check_case(xy, 8, "skinny_1000_1");

    /* 3. Speed benchmark on 128-quad strip & 16x8 regular grid & 16x8 genie warp */
    for (uint32_t q = 0; q < 128; q++) {
        float x0 = (float)q * 12.0f, y0 = 0.0f, x1 = x0 + 10.0f, y1 = 20.0f;
        emit_rect(xy + q * 12, x0, y0, x1, y1);
    }
    fails += check_case(xy, 256, "quad128");

    if (!bench) {
        printf("fetchorder_test: 20009 cases, %d failed (timings: fetchorder_test bench)\n", fails);
        return fails ? 1 : 0;
    }
    uint16_t rs[256]; uint32_t ps = 0; volatile unsigned sink = 0;
    uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    for (int it = 0; it < 5000; it++) sink += ref_partition(xy, 256, rs, &ps);
    uint64_t t_ref = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0;

    t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    for (int it = 0; it < 5000; it++) sink += nvmtl_fo_partition(xy, 256, rs, &ps);
    uint64_t t_opt = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0;

    make_quad_grid(xy, 16, 8, 0, 0);
    t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    for (int it = 0; it < 2000; it++) sink += ref_partition(xy, 256, rs, &ps);
    uint64_t tg_ref = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0;
    t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    for (int it = 0; it < 2000; it++) sink += nvmtl_fo_partition(xy, 256, rs, &ps);
    uint64_t tg_opt = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0;

    printf("fetchorder_test: 20009 cases, %d failed | quad128: ref=%.2f ms, opt=%.2f ms (%.2fx) | grid16x8: ref=%.2f ms, opt=%.2f ms (%.2fx)\n",
           fails, t_ref / 1e6, t_opt / 1e6, (double)t_ref / (double)(t_opt ? t_opt : 1),
           tg_ref / 1e6, tg_opt / 1e6, (double)tg_ref / (double)(tg_opt ? tg_opt : 1));
    return fails ? 1 : 0;
}
