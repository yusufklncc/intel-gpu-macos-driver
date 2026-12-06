/* SPDX-License-Identifier: MIT */
/* fetchorder_ref.h: the pair test and partition of nvmtl_fetch_order.h as they were before PR #16's fast paths (base
   990b650), kept as the reference for fetchorder_test.c and fetchorder_diff.c. Include after nvmtl_fetch_order.h
   (FO_PAIR_BUDGET). */
#ifndef NVMTL_FETCHORDER_REF_H
#define NVMTL_FETCHORDER_REF_H
#include <math.h>
#include <stdint.h>
#include <string.h>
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
#endif
