/* SPDX-License-Identifier: MIT */
/* fetchorder_diff: differential check of nvmtl_fetch_order.h's nvmtl_fo_partition / nvmtl_fo_disjoint against the
   pre-PR #16 versions (fetchorder_ref.h), from the PR's review.
   Partition level: equal, or differs; a differing partition must be sound by the reference's own pair test (every pair
   inside a run that the reference's bbox test would compare passes ref_disjoint).
   Pair level: boundary sweeps (one vertex moved by ulps around the point where ref_disjoint flips). The two are not
   bit-exact (the division-free margins of the one-shared-vertex case round differently), so a pair on which they
   disagree must agree once the margin is moved by FO_TOL relative: the new test is the reference with m within FO_TOL.
     fetchorder_diff [N]     N iterations of each (default 20000) */
#include "../nvmtl_fetch_order.h"
#include "fetchorder_ref.h"
#include <stdio.h>
#include <stdlib.h>
#ifndef FO_TOL
#define FO_TOL (1.0f / 1048576.0f)   /* 9.5e-7 relative: the shift measured (Dec 2026) is within 2.4e-7, and 6e-8 fails */
#endif
static unsigned old_partition(const float *xy, uint32_t nt, uint16_t *r, uint32_t *p) { return ref_partition(xy, nt, r, p); }
static unsigned new_partition(const float *xy, uint32_t nt, uint16_t *r, uint32_t *p) { return nvmtl_fo_partition(xy, nt, r, p); }
static int old_disjoint(const float *T, const float *U, float m) { return ref_disjoint(T, U, m); }
static int new_disjoint(const float *T, const float *U, float m) { return nvmtl_fo_disjoint(T, U, m); }
static int new_disjoint_skip(const float *T, const float *U, float m) {
    return nvmtl_fo_disjoint_core(T, fo_ptbits(T), fo_ptbits(T + 2), fo_ptbits(T + 4), U, fo_ptbits(U), fo_ptbits(U + 2), fo_ptbits(U + 4), m, 1);
}

static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static float rf(float a, float b) { return a + (b - a) * (float)((rnd() >> 11) * (1.0 / 9007199254740992.0)); }
static int ri(int n) { return (int)(rnd() % (uint64_t)n); }

static float draw_m(const float *xy, uint32_t nt) {
    float lo[2] = { INFINITY, INFINITY }, hi[2] = { -INFINITY, -INFINITY }, amax = 0;
    for (uint32_t k = 0; k < nt * 6; k++) { const float v = xy[k]; lo[k & 1] = fminf(lo[k & 1], v); hi[k & 1] = fmaxf(hi[k & 1], v); amax = fmaxf(amax, fabsf(v)); }
    const float ext = fmaxf(hi[0] - lo[0], hi[1] - lo[1]);
    return fmaxf(ext * (1.0f / 16384.0f), amax * (1.0f / 262144.0f));
}
static int degen(const float *T) { return !memcmp(T, T + 2, 8) || !memcmp(T, T + 4, 8) || !memcmp(T + 2, T + 4, 8); }
static void bb(const float *T, float *b) {
    b[0] = fminf(fminf(T[0], T[2]), T[4]); b[1] = fminf(fminf(T[1], T[3]), T[5]);
    b[2] = fmaxf(fmaxf(T[0], T[2]), T[4]); b[3] = fmaxf(fmaxf(T[1], T[3]), T[5]);
}
/* 1 = new's runs are sound by old's pair test */
static int sound(const float *xy, uint32_t nt, const uint16_t *st, unsigned n) {
    const float m = draw_m(xy, nt);
    for (unsigned r = 0; r < n; r++) {
        const uint32_t a = st[r], b = r + 1 < n ? st[r + 1] : nt;
        for (uint32_t j = a; j < b; j++) for (uint32_t i = a; i < j; i++) {
            const float *I = xy + 6 * i, *J = xy + 6 * j;
            if (degen(I) || degen(J)) continue;
            float bi[4], bj[4]; bb(I, bi); bb(J, bj);
            if (bi[2] + m < bj[0] || bj[2] + m < bi[0] || bi[3] + m < bj[1] || bj[3] + m < bi[1]) continue;
            if (!old_disjoint(I, J, m)) return 0;
        }
    }
    return 1;
}

static long n_cases, n_eq, n_diff_sound, n_diff_unsound, n_more_runs, n_fewer_runs, n_pairs_diff;
static void check(const float *xy, uint32_t nt, const char *gen) {
    uint16_t s1[256], s2[256]; uint32_t p1 = 0, p2 = 0;
    const unsigned n1 = old_partition(xy, nt, s1, &p1), n2 = new_partition(xy, nt, s2, &p2);
    n_cases++;
    if (n1 == n2 && (!n1 || !memcmp(s1, s2, n1 * 2))) { n_eq++; if (p1 != p2) n_pairs_diff++; return; }
    if (n2 > n1) n_more_runs++; else n_fewer_runs++;
    if (n2 && sound(xy, nt, s2, n2)) { n_diff_sound++; return; }
    n_diff_unsound++;
    if (n_diff_unsound <= 5) {
        fprintf(stderr, "UNSOUND (%s) nt=%u old runs=%u new runs=%u\n", gen, nt, n1, n2);
        for (uint32_t t = 0; t < nt && t < 8; t++) fprintf(stderr, "  %a %a  %a %a  %a %a\n", xy[6*t], xy[6*t+1], xy[6*t+2], xy[6*t+3], xy[6*t+4], xy[6*t+5]);
    }
}

static void quad(float *a, float x0, float y0, float x1, float y1, int diag) {
    if (!diag) { const float q[12] = { x0,y0, x1,y0, x1,y1,  x0,y0, x1,y1, x0,y1 }; memcpy(a, q, sizeof q); }
    else       { const float q[12] = { x0,y0, x1,y0, x0,y1,  x1,y0, x1,y1, x0,y1 }; memcpy(a, q, sizeof q); }
}
static float nudge(float v, int k) { while (k > 0) { v = nextafterf(v, INFINITY); k--; } while (k < 0) { v = nextafterf(v, -INFINITY); k++; } return v; }

int main(int argc, char **argv) {
    const long N = argc > 1 ? atol(argv[1]) : 20000;
    (void)nvmtl_fo_certify; (void)nvmtl_fo_spirv_writes;
    static float xy[256 * 6];
    for (long it = 0; it < N; it++) {
        const int g = (int)(it % 8);
        uint32_t nt = 0;
        if (g == 0 || g == 1) {          /* AA quad grids: random cell sizes, exact touching / tiny gaps / T-junctions, both diagonals */
            const int cols = 1 + ri(16), rows = 1 + ri(8); float xs[18], ys[10];
            const float sc = powf(10.0f, rf(-2.0f, 4.0f)); xs[0] = rf(-1000, 1000) * sc / 100; ys[0] = rf(-1000, 1000) * sc / 100;
            for (int i = 1; i <= cols; i++) xs[i] = xs[i - 1] + sc * (ri(5) ? rf(0.5f, 3.0f) : rf(0.0001f, 0.01f));
            for (int i = 1; i <= rows; i++) ys[i] = ys[i - 1] + sc * (ri(5) ? rf(0.5f, 3.0f) : rf(0.0001f, 0.01f));
            const int mixdiag = g == 1 && ri(2);
            const int d0 = ri(2);
            for (int r = 0; r < rows; r++) for (int c = 0; c < cols && nt + 2 <= 256; c++) {
                float x0 = xs[c], x1 = xs[c + 1], y0 = ys[r], y1 = ys[r + 1];
                if (!ri(30)) x0 = nudge(x0, ri(7) - 3);           /* near-touching by ulps */
                if (!ri(30)) y1 = nudge(y1, ri(7) - 3);
                if (!ri(60)) { x1 = xs[c] + (x1 - xs[c]) * 0.5f; } /* T-junction / gap */
                if (!ri(80)) { const float s = (x1 - x0) * rf(0.0f, 0.3f); x0 += s; x1 += s; }  /* overlap */
                quad(xy + 6 * nt, x0, y0, x1, y1, mixdiag ? ri(2) : d0); nt += 2;
            }
            if (ri(4) == 0 && nt >= 4) for (uint32_t k = 0; k < nt / 2; k++) {   /* shuffle quads */
                const uint32_t j = (uint32_t)ri((int)(nt / 2)); float tmp[12]; memcpy(tmp, xy + 12 * k, 48); memcpy(xy + 12 * k, xy + 12 * j, 48); memcpy(xy + 12 * j, tmp, 48);
            }
            if (ri(6) == 0) { const uint32_t t = (uint32_t)ri((int)nt); memcpy(xy + 6 * t, xy + 6 * ((t + 3) % nt), 24); }  /* duplicate triangle */
            check(xy, nt, "aaquad");
        } else if (g == 2) {             /* small integer grids: collinear / shared vertices / degenerates */
            nt = 1 + (uint32_t)ri(64); const int R = 2 + ri(12);
            for (uint32_t k = 0; k < nt * 6; k++) xy[k] = (float)ri(R);
            check(xy, nt, "intgrid");
        } else if (g == 3) {             /* integer grid scaled to a non-dyadic extent + ulp nudges: margin boundaries */
            nt = 2 + (uint32_t)ri(40); const int R = 4 + ri(60); const float sc = rf(0.001f, 3000.0f);
            for (uint32_t k = 0; k < nt * 6; k++) { xy[k] = (float)ri(R) * sc; if (!ri(8)) xy[k] = nudge(xy[k], ri(9) - 4); }
            check(xy, nt, "scaledgrid");
        } else if (g == 4) {             /* strips and fans sharing vertices (nsh 1 / 2) with jitter */
            nt = 2 + (uint32_t)ri(254); const float cx = rf(-100, 100), cy = rf(-100, 100), R = rf(1, 2000);
            const float da = rf(0.001f, 0.5f); const int fan = ri(2);
            for (uint32_t t = 0; t < nt; t++) {
                const float a0 = da * t, a1 = da * (t + 1);
                float *a = xy + 6 * t;
                if (fan) { a[0] = cx; a[1] = cy; } else { a[0] = cx + R * 0.5f * cosf(a0); a[1] = cy + R * 0.5f * sinf(a0); }
                a[2] = cx + R * cosf(a0); a[3] = cy + R * sinf(a0); a[4] = cx + R * cosf(a1); a[5] = cy + R * sinf(a1);
                if (!ri(10)) a[2 + ri(4)] = nudge(a[2 + ri(4)], ri(5) - 2);
            }
            check(xy, nt, "fanstrip");
        } else if (g == 5) {             /* genie-like warped grids */
            const int cols = 2 + ri(15), rows = 2 + ri(7); const float k = rf(0.0f, 0.9f);
            for (int r = 0; r < rows; r++) for (int c = 0; c < cols && nt + 2 <= 256; c++) {
                const float s0 = 1 - k * (float)r * r / (rows * rows), s1 = 1 - k * (float)(r + 1) * (r + 1) / (rows * rows), cx = cols * 10.0f;
                const float ax0 = cx + (c * 20 - cx) * s0, ax1 = cx + ((c + 1) * 20 - cx) * s0, bx0 = cx + (c * 20 - cx) * s1, bx1 = cx + ((c + 1) * 20 - cx) * s1;
                float *a = xy + 6 * nt; a[0]=ax0; a[1]=r*20.f; a[2]=ax1; a[3]=r*20.f; a[4]=bx1; a[5]=(r+1)*20.f; a[6]=ax0; a[7]=r*20.f; a[8]=bx1; a[9]=(r+1)*20.f; a[10]=bx0; a[11]=(r+1)*20.f; nt += 2;
            }
            check(xy, nt, "genie");
        } else if (g == 6) {             /* random continuous */
            nt = 1 + (uint32_t)ri(256); const float sc = powf(10.0f, rf(-3, 5));
            for (uint32_t k = 0; k < nt * 6; k++) xy[k] = rf(-1, 1) * sc;
            check(xy, nt, "random");
        } else {                         /* many small disjoint glyph-like quads, near-touching */
            nt = 2 * (1 + (uint32_t)ri(128)); float x = 0, y = 0;
            for (uint32_t q = 0; q < nt / 2; q++) {
                const float w = rf(1, 12), h = rf(4, 20);
                quad(xy + 12 * q, x, y, x + w, y + h, 0);
                x += w + (ri(3) ? rf(0, 3) : 0.0f); if (x > 1500) { x = 0; y += 24; }
            }
            check(xy, nt, "glyphs");
        }
    }
    printf("partition: %ld cases, %ld equal (%ld with a different pair count), %ld differ: %ld sound by old's pair test, %ld UNSOUND; new has more runs in %ld, fewer in %ld\n",
           n_cases, n_eq, n_pairs_diff, n_diff_sound + n_diff_unsound, n_diff_sound, n_diff_unsound, n_more_runs, n_fewer_runs);

    /* pair level: boundary sweeps */
    long bykind_more[3]={0}, bykind_less[3]={0}; int maxk=0; long pc = 0, n_beyond = 0, d_new_more = 0, d_new_less = 0, ds_new_more = 0, ds_new_less = 0;
    for (long it = 0; it < N; it++) {
        float T[6], U[6]; const int kind = (int)(it % 3); const float sc = powf(10.0f, rf(-2, 4));
        for (int k = 0; k < 6; k++) { T[k] = rf(-1, 1) * sc; U[k] = rf(-1, 1) * sc; }
        if (kind == 1) { const int a = ri(3), b = ri(3); U[2*b] = T[2*a]; U[2*b+1] = T[2*a+1]; }                       /* nsh 1 */
        if (kind == 2) { const int a = ri(3), b = (a + 1) % 3, c = ri(3), d = (c + 1 + ri(2)) % 3;                  /* nsh 2 */
                         U[2*c] = T[2*a]; U[2*c+1] = T[2*a+1]; U[2*d] = T[2*b]; U[2*d+1] = T[2*b+1]; }
        const float m = sc * rf(0.00001f, 0.05f);
        /* move one free vertex of U along y: find a flip of old_disjoint by bisection, then sweep +-64 ulps around it */
        int fv = ri(3); if (kind) { for (int t = 0; t < 3; t++) { int sh = 0; for (int i = 0; i < 3; i++) if (!memcmp(U + 2*fv, T + 2*i, 8)) sh = 1; if (!sh) break; fv = (fv + 1) % 3; } }
        float lo = U[2*fv+1] - 2 * sc, hi = U[2*fv+1] + 2 * sc;
        U[2*fv+1] = lo; const int ol = old_disjoint(T, U, m); U[2*fv+1] = hi; const int oh = old_disjoint(T, U, m);
        if (ol != oh) for (int b = 0; b < 60; b++) { const float mid = lo + (hi - lo) * 0.5f; if (mid == lo || mid == hi) break; U[2*fv+1] = mid; if (old_disjoint(T, U, m) == ol) lo = mid; else hi = mid; }
        U[2*fv+1] = lo;
        for (int k = -64; k <= 64; k++) {
            float V[6]; memcpy(V, U, sizeof V); V[2*fv+1] = nudge(lo, k);
            const int o = old_disjoint(T, V, m), n = new_disjoint(T, V, m), s = new_disjoint_skip(T, V, m); pc++;
            if (n && !o) { d_new_more++; bykind_more[kind]++; } if (o && !n) { d_new_less++; bykind_less[kind]++; } if (n != o && abs(k) > maxk) maxk = abs(k);
            if (s && !o) ds_new_more++; if (o && !s) ds_new_less++;
            /* beyond the tolerance: new disjoint where the reference with a margin FO_TOL smaller is not, or the reverse */
            const float mt = m * (1.0f - FO_TOL);
            const int bad = (n && !o && !old_disjoint(T, V, mt)) || (s && !o && !old_disjoint(T, V, mt)) ||
                            (o && !n && !new_disjoint(T, V, mt)) || (o && !s && !new_disjoint_skip(T, V, mt));
            if (bad && ++n_beyond <= 3) fprintf(stderr, "PAIR beyond FO_TOL (kind %d, new %d skip %d ref %d): T %a %a %a %a %a %a U %a %a %a %a %a %a m %a\n", kind, n, s, o, T[0],T[1],T[2],T[3],T[4],T[5], V[0],V[1],V[2],V[3],V[4],V[5], m);
        }
    }
    printf("pairs: %ld boundary tests; nvmtl_fo_disjoint: new says disjoint where old does not %ld, old disjoint where new not %ld; "
           "skip_axis core (partition path): %ld / %ld\n", pc, d_new_more, d_new_less, ds_new_more, ds_new_less);
    printf("by kind (nsh0/nsh1/nsh2): new-more %ld/%ld/%ld new-less %ld/%ld/%ld; max distance from old flip %d ulps\n", bykind_more[0],bykind_more[1],bykind_more[2],bykind_less[0],bykind_less[1],bykind_less[2],maxk);
    printf("fetchorder_diff: %ld partitions UNSOUND, %ld pair tests beyond the tolerance (%g of m): %s\n", n_diff_unsound, n_beyond,
           (double)FO_TOL, n_diff_unsound || n_beyond ? "FAIL" : "ok");
    return n_diff_unsound || n_beyond ? 1 : 0;
}
