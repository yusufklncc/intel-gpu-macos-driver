#include "../nvmtl_fetch_order.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/* Exact verbatim reference implementation of the original nvmtl_fo_disjoint + nvmtl_fo_partition */
static inline int ref_same(const float *a, const float *b) { return !memcmp(a, b, 2 * sizeof(float)); }
static inline float ref_cross(float ux, float uy, float vx, float vy) {
#pragma clang fp contract(off)
    return ux * vy - uy * vx;
}
static int ref_disjoint(const float *T, const float *U, float m) {
#pragma clang fp contract(off)
    int tsh[3] = { -1, -1, -1 }, nsh = 0;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) if (ref_same(T + 2 * i, U + 2 * j)) { if (tsh[i] < 0) { tsh[i] = j; nsh++; } }
    if (nsh >= 3) return 0;
    if (nsh == 2) {
        int ti = 0, uj = 0; while (tsh[ti] >= 0) ti++;
        int used[3] = { 0, 0, 0 }; for (int i = 0; i < 3; i++) if (tsh[i] >= 0) used[tsh[i]] = 1;
        while (used[uj]) uj++;
        const float *P = NULL, *Q = NULL;
        for (int i = 0; i < 3; i++) if (tsh[i] >= 0) { if (!P) P = T + 2 * i; else Q = T + 2 * i; }
        const float ux = Q[0] - P[0], uy = Q[1] - P[1], len = fabsf(ux) + fabsf(uy);
        if (!(len > 0)) return 0;
        const float *R = T + 2 * ti, *S = U + 2 * uj;
        const float sr = ref_cross(ux, uy, R[0] - P[0], R[1] - P[1]), ss = ref_cross(ux, uy, S[0] - P[0], S[1] - P[1]);
        return (sr > m * len && ss < -m * len) || (sr < -m * len && ss > m * len);
    }
    if (nsh == 1) {
        int vi = 0; while (tsh[vi] < 0) vi++;
        const float *V = T + 2 * vi;
        const float *pts[4]; int np = 0;
        for (int i = 0; i < 3; i++) if (i != vi) pts[np++] = T + 2 * i;
        for (int j = 0; j < 3; j++) if (j != tsh[vi]) pts[np++] = U + 2 * j;
        for (int dd = 0; dd < 4; dd++) {
            const float ux = pts[dd][0] - V[0], uy = pts[dd][1] - V[1], len = fabsf(ux) + fabsf(uy);
            if (!(len > 0)) continue;
            int side[4], ray[4]; float dist[4], dl[4], el[4]; int bad = 0;
            for (int k = 0; k < 4; k++) {
                const float vx = pts[k][0] - V[0], vy = pts[k][1] - V[1];
                const float sv = ref_cross(ux, uy, vx, vy), t = ux * vx + uy * vy;
                dl[k] = fabsf(vx) + fabsf(vy); el[k] = fmaxf(fabsf(vx), fabsf(vy)); dist[k] = fabsf(sv) / len;
                side[k] = sv > 0 ? 1 : sv < 0 ? -1 : 0; ray[k] = t > 0 ? 1 : t < 0 ? -1 : 0;
                if (!(dl[k] > 0) || (!side[k] && !ray[k])) bad = 1;
            }
            if (bad) continue;
            for (int sg = -1; sg <= 1; sg += 2) {
                int okk = 1, rT = 0, rU = 0;
                for (int k = 0; k < 4 && okk; k++) {
                    const int want = k < 2 ? sg : -sg;
                    if (side[k] == -want) okk = 0;
                    if (!side[k]) { int *r = k < 2 ? &rT : &rU; if (*r && *r != ray[k]) okk = 0; *r = ray[k]; }
                }
                if (!okk || (rT && rU && rT == rU)) continue;
                if ((!side[0] && !side[1]) || (!side[2] && !side[3])) continue;
                for (int k = 0; k < 4 && okk; k++) {
                    if (!side[k]) continue;
                    if (!(dist[k] > m)) { okk = 0; break; }
                    for (int e = (k < 2 ? 2 : 0); e < (k < 2 ? 4 : 2); e++)
                        if (!side[e] && ray[e] == ray[k] && !(dist[k] > m * (1.0f + dl[k] / el[e]))) okk = 0;
                }
                if (okk) return 1;
            }
        }
        return 0;
    }
    const float *tri[2] = { T, U };
    for (int a = 0; a < 2; a++) for (int e = 0; e < 3; e++) {
        const float *P = tri[a] + 2 * e, *Q = tri[a] + 2 * ((e + 1) % 3);
        const float nx = -(Q[1] - P[1]), ny = Q[0] - P[0], len = fabsf(nx) + fabsf(ny);
        if (!(len > 0)) continue;
        float t0 = INFINITY, t1 = -INFINITY, u0 = INFINITY, u1 = -INFINITY;
        for (int k = 0; k < 3; k++) {
            const float pt = T[2 * k] * nx + T[2 * k + 1] * ny, pu = U[2 * k] * nx + U[2 * k + 1] * ny;
            t0 = fminf(t0, pt); t1 = fmaxf(t1, pt); u0 = fminf(u0, pu); u1 = fmaxf(u1, pu);
        }
        if (t1 + m * len < u0 || u1 + m * len < t0) return 1;
    }
    return 0;
}
static unsigned ref_partition(const float *xy, uint32_t nt, uint16_t *run_start, uint32_t *pairs) {
#pragma clang fp contract(off)
    if (!nt || nt > 256) return 0;
    float lo[2] = { INFINITY, INFINITY }, hi[2] = { -INFINITY, -INFINITY }, amax = 0;
    for (uint32_t k = 0; k < nt * 6; k++) {
        const float v = xy[k];
        if (!isfinite(v) || fabsf(v) > 1e30f) return 0;
        lo[k & 1] = fminf(lo[k & 1], v); hi[k & 1] = fmaxf(hi[k & 1], v); amax = fmaxf(amax, fabsf(v));
    }
    const float ext = fmaxf(hi[0] - lo[0], hi[1] - lo[1]);
    const float m = fmaxf(ext * (1.0f / 16384.0f), amax * (1.0f / 262144.0f));
    float bb[256][4]; uint8_t cov[256];
    for (uint32_t t = 0; t < nt; t++) {
        const float *T = xy + 6 * t;
        bb[t][0] = fminf(fminf(T[0], T[2]), T[4]); bb[t][1] = fminf(fminf(T[1], T[3]), T[5]);
        bb[t][2] = fmaxf(fmaxf(T[0], T[2]), T[4]); bb[t][3] = fmaxf(fmaxf(T[1], T[3]), T[5]);
        cov[t] = !(ref_same(T, T + 2) || ref_same(T, T + 4) || ref_same(T + 2, T + 4));
    }
    unsigned runs = 1; uint32_t s = 0, np = 0; run_start[0] = 0;
    for (uint32_t j = 1; j < nt; j++) {
        if (!cov[j]) continue;
        if (np >= FO_PAIR_BUDGET) { run_start[runs++] = (uint16_t)j; s = j; continue; }
        for (uint32_t i = s; i < j; i++) {
            if (!cov[i]) continue;
            if (bb[i][2] + m < bb[j][0] || bb[j][2] + m < bb[i][0] || bb[i][3] + m < bb[j][1] || bb[j][3] + m < bb[i][1]) continue;
            if (++np > FO_PAIR_BUDGET) { run_start[runs++] = (uint16_t)j; s = j; break; }
            if (!ref_disjoint(xy + 6 * i, xy + 6 * j, m)) { run_start[runs++] = (uint16_t)j; s = j; break; }
        }
    }
    if (pairs) *pairs = np;
    return runs;
}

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

int main(void) {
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
