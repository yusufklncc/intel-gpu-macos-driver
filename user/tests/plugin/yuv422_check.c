// SPDX-License-Identifier: MIT
// yuv422_check: the plugin's packed 4:2:2 formats (nullmoth/plugin/nvmtl_yuv422.h, nvmtl_y422_convert.h,
// nvmtl_y422_pixel.inc), off the GPU. Upstream's two host tests (tools/test_yuv422.c, tools/test_y422_convert.c, nullmoth
// 29a183c / 6477073 / 10a0b26) in one file, the switch of e09445e as the plugin runs it, and a few arms of our own:
//  - the CPU decoder gives the eight values upstream measured on an Apple GPU for each format (bytes 10 100 20 200 ...);
//  - the GPU conversion's pixel rule (the same .inc the shader includes) equals the CPU decoder on padded and random rows;
//  - the conversion's bounds check refuses every request whose products overflow (the arms the first check failed);
//  - 4:2:2 textures are made unless NVMTL_YUV422 starts with 0 (unset, 1, anything else: made);
//  - the SPIR-V the plugin embeds has its magic, SPIR-V 1.5 (glslang -V --target-env vulkan1.2), 1452 words, and a
//    64-wide compute entry point "main".
//
//   clang -O1 -Wall -Wextra -Werror -I nullmoth/plugin -o yuv422_check user/tests/plugin/yuv422_check.c && ./yuv422_check
// Exit: 0 every arm holds, 1 one does not.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nvmtl_yuv422.h"
#include "nvmtl_y422_convert.h"
typedef uint32_t uint;
#include "nvmtl_y422_pixel.inc"

static int fails, arms;
static void arm(const char *w, int ok) { arms++; if (!ok) { fails++; printf("FAIL  %s\n", w); } }
static int rows_equal(const uint8_t *got, const uint8_t want[][3], int n)
{
    for (int x = 0; x < n; x++) for (int c = 0; c < 3; c++) if (got[4 * x + c] != want[x][c]) return 0;
    return 1;
}
/* the shader's main(), one invocation per pixel, over a width x height image with a pitch in words */
static void run_kernel(uint fmt, const uint32_t *src, uint w, uint h, uint pitch, uint32_t *dst)
{
    for (uint i = 0; i < w * h; i++) {
        uint y = i / w, x = i % w, k = x / 2u, pairs = w / 2u, odd = x & 1u;
        uint kn = odd ? (k + 1u < pairs ? k + 1u : k) : (k > 0u ? k - 1u : k);
        dst[i] = y422_pixel(fmt, src[y * pitch + k], src[y * pitch + kn], odd);
    }
}
static int kernel_matches_cpu(uint fmt, const uint32_t *src, uint w, uint h, uint pitch)
{
    uint32_t *out = malloc((size_t)w * h * 4); uint8_t *cpu = malloc((size_t)w * 4); int same = out && cpu;
    if (same) {
        run_kernel(fmt, src, w, h, pitch, out);
        for (uint y = 0; y < h && same; y++) {
            nvmtl_y422_decode_row(fmt, (const uint8_t *)(src + (size_t)y * pitch), w, cpu);
            if (memcmp(cpu, (uint8_t *)out + (size_t)y * w * 4, (size_t)w * 4)) same = 0;
        }
    }
    free(out); free(cpu);
    return same;
}

int main(void)
{
    /* ---- 29a183c: the decoder against the values measured on an Apple GPU */
    const uint8_t packed[16] = { 10, 100, 20, 200, 30, 120, 40, 220, 50, 140, 60, 240, 70, 160, 80, 250 };
    const uint8_t gbgr[8][3] = { { 200, 10, 100 }, { 205, 20, 105 }, { 215, 30, 115 }, { 225, 40, 125 },
                                 { 235, 50, 135 }, { 243, 60, 145 }, { 248, 70, 155 }, { 250, 80, 160 } };
    const uint8_t bgrg[8][3] = { { 20, 100, 10 }, { 25, 200, 15 }, { 35, 120, 25 }, { 45, 220, 35 },
                                 { 55, 140, 45 }, { 65, 240, 55 }, { 75, 160, 65 }, { 80, 250, 70 } };
    uint8_t out[32];
    nvmtl_y422_decode_row(NVMTL_PF_GBGR422, packed, 8, out);
    arm("GBGR422 decodes the eight measured pixels exactly (bytes G B G R)", rows_equal(out, gbgr, 8));
    { int alpha = 1; for (int x = 0; x < 8; x++) alpha &= out[4 * x + 3] == 255; arm("alpha reads 1", alpha); }
    arm("pixel 0 takes its own pair's chroma at the left edge (clamped, no read before the row)", out[0] == 200 && out[2] == 100);
    arm("pixel 7 takes its own pair's chroma at the right edge (clamped, no read past the row)", out[28] == 250 && out[30] == 160);
    nvmtl_y422_decode_row(NVMTL_PF_BGRG422, packed, 8, out);
    arm("BGRG422 decodes the eight measured pixels exactly (bytes B G R G)", rows_equal(out, bgrg, 8));
    const uint8_t flat[8] = { 7, 90, 9, 180, 7, 90, 9, 180 };
    nvmtl_y422_decode_row(NVMTL_PF_GBGR422, flat, 4, out);
    arm("equal neighbouring pairs give their chroma unchanged at every pixel", out[0] == 180 && out[4] == 180 && out[8] == 180 && out[12] == 180
        && out[2] == 90 && out[6] == 90);
    arm("rounding is half up: 3*240+250 = 970, +2 = 972, >>2 = 243", nvmtl_y422_mix(240, 250) == 243 && nvmtl_y422_mix(240, 240) == 240);
    arm("a 255 mix never overflows a byte", nvmtl_y422_mix(255, 255) == 255 && nvmtl_y422_mix(0, 255) == 64);
    arm("a row of w pixels packs into 2w bytes", nvmtl_y422_row_bytes(8) == 16 && nvmtl_y422_row_bytes(1920) == 3840);
    arm("only whole pairs are writable regions", nvmtl_y422_region_ok(0, 8) && nvmtl_y422_region_ok(2, 2) && !nvmtl_y422_region_ok(1, 2) && !nvmtl_y422_region_ok(0, 3));
    arm("only formats 240 and 241 are 4:2:2", nvmtl_y422_is_format(240) && nvmtl_y422_is_format(241) && !nvmtl_y422_is_format(70) && !nvmtl_y422_is_format(242)
        && !nvmtl_y422_is_format(0) && !nvmtl_y422_is_format(500) /* x6 BGR10_XR */);
    arm("MTLPixelFormatGBGR422 is 240 and BGRG422 241 (Metal's MTLPixelFormat values)", NVMTL_PF_GBGR422 == 240 && NVMTL_PF_BGRG422 == 241);

    /* ---- 6477073: the shader's rule equals the CPU decoder */
    {   enum { W = 12, H = 3, PITCH = 8 };   /* 6 pairs per row, rows padded to 8 words */
        uint32_t src[H * PITCH]; uint8_t *sb = (uint8_t *)src;
        for (unsigned i = 0; i < sizeof src; i++) sb[i] = (uint8_t)(i * 37u + 11u);
        arm("GBGR422: the shader's rule equals the CPU decoder on every pixel of a padded 12x3 image", kernel_matches_cpu(NVMTL_PF_GBGR422, src, W, H, PITCH));
        arm("BGRG422: the shader's rule equals the CPU decoder on every pixel of a padded 12x3 image", kernel_matches_cpu(NVMTL_PF_BGRG422, src, W, H, PITCH)); }
    {   /* ours: random frames 2 to 1920 pixels wide, rows padded (pitch in words >= width / 2) */
        unsigned seed = 0x422u; int all = 1;
        const uint sizes[][3] = { { 2, 1, 1 }, { 4, 2, 3 }, { 640, 4, 336 }, { 1280, 3, 672 }, { 1920, 2, 1000 } };
        for (unsigned s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
            const uint w = sizes[s][0], h = sizes[s][1], pitch = sizes[s][2];
            uint32_t *src = malloc((size_t)h * pitch * 4); if (!src) { all = 0; break; }
            for (size_t i = 0; i < (size_t)h * pitch; i++) { seed = seed * 1103515245u + 12345u; src[i] = seed ^ (seed >> 13); }
            all &= kernel_matches_cpu(NVMTL_PF_GBGR422, src, w, h, pitch) && kernel_matches_cpu(NVMTL_PF_BGRG422, src, w, h, pitch);
            free(src);
        }
        arm("the shader's rule equals the CPU decoder on random 2x1 .. 1920x2 frames with padded rows (both formats)", all); }
    arm("one invocation per pixel: 12x3 needs 1 group, 1920x1080 needs 32400", nvmtl_y422_convert_groups(12, 3) == 1 && nvmtl_y422_convert_groups(1920, 1080) == 32400);

    /* ---- 10a0b26: overflow-checked bounds */
    arm("pitch*(h-1) that wraps 64 bits is refused", nvmtl_y422_convert_check(64, 0x2000000000000001ull, 0x100, 0, 4096, 4096) != NULL);
    arm("a pitch above 32 bits of words is refused", nvmtl_y422_convert_check(2, 1, 0x400000000ull, 0, 0x500000000ull, 64) != NULL);
    arm("a row offset beyond the shader's 32-bit index is refused", nvmtl_y422_convert_check(2, 0x20000, 0x40000 * 4ull, 0, 0x4000000000ull, 0x20000ull * 8) != NULL);
    arm("w*h beyond 32 bits is refused", nvmtl_y422_convert_check(0x10000, 0x10000, 0x20000, 0, ~0ull >> 1, ~0ull >> 1) != NULL);
    arm("a source extent plus offset that overflows is refused", nvmtl_y422_convert_check(2, 2, 8, ~0ull - 3, ~0ull, 64) != NULL);
    arm("an ordinary padded 1920x1080 frame is accepted", nvmtl_y422_convert_check(1920, 1080, 4096, 256, 4096ull * 1080 + 256, 1920ull * 1080 * 4) == NULL);
    arm("a source buffer one byte short is refused", nvmtl_y422_convert_check(1920, 1080, 4096, 256, 4096ull * 1079 + 3840 + 255, 1920ull * 1080 * 4) != NULL);
    arm("a destination one RGBA8 pixel short is refused", nvmtl_y422_convert_check(1920, 1080, 3840, 0, 3840ull * 1080, 1920ull * 1080 * 4 - 4) != NULL);
    arm("odd width, unaligned offset or pitch, zero size are refused", nvmtl_y422_convert_check(3, 1, 8, 0, 64, 64) && nvmtl_y422_convert_check(2, 1, 8, 2, 64, 64)
        && nvmtl_y422_convert_check(2, 1, 6, 0, 64, 64) && nvmtl_y422_convert_check(0, 1, 8, 0, 64, 64) && nvmtl_y422_convert_check(2, 0, 8, 0, 64, 64));
    arm("push constants are 32 bytes", sizeof(nvmtl_y422_convert_args) == 32);

    /* ---- e09445e: on by default, NVMTL_YUV422=0 turns it off */
    arm("unset: made", !nvmtl_y422_switched_off(NULL));
    arm("NVMTL_YUV422=1: made, as before", !nvmtl_y422_switched_off("1"));
    arm("NVMTL_YUV422=0: refused", nvmtl_y422_switched_off("0"));
    arm("anything else (empty, yes, 2) leaves them on", !nvmtl_y422_switched_off("") && !nvmtl_y422_switched_off("yes") && !nvmtl_y422_switched_off("2"));

    /* ---- the embedded SPIR-V */
    {   const size_t n = sizeof nvmtl_y422_convert_spv / 4; const uint32_t *v = nvmtl_y422_convert_spv;
        arm("the SPIR-V has its magic and is version 1.5 (vulkan1.2 target), 1452 words", v[0] == 0x07230203u && v[1] == 0x00010500u && n == 1452);
        int entry = 0, ls64 = 0;
        for (size_t i = 5; i < n; ) { const uint32_t op = v[i] & 0xffffu, wc = v[i] >> 16; if (!wc || i + wc > n) break;
            if (op == 15 && wc >= 4 && v[i + 1] == 5 /* GLCompute */ && !memcmp(&v[i + 3], "main", 5)) entry = 1;
            if (op == 16 && wc >= 6 && v[i + 2] == 17 /* LocalSize */ && v[i + 3] == 64 && v[i + 4] == 1 && v[i + 5] == 1) ls64 = 1;
            i += wc; }
        arm("the SPIR-V's GLCompute entry point is main, local size 64x1x1 (convert_groups divides by 64)", entry && ls64); }

    printf("yuv422_check: %d arms, %d failed\n", arms, fails);
    return fails != 0;
}
