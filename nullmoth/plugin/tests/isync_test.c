/*
 * Host unit test for nvmtl_isync_list (per-command-buffer implicit IOSurface
 * sync table with inline fast path + dynamic overflow).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../nvmtl_isync_list.h"

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, (msg)); g_fail++; } \
} while (0)

int main(void)
{
    nvmtl_isync_list l;
    memset(&l, 0, sizeof l);

    /* Reject null / zero sid */
    CHECK(nvmtl_isync_add(NULL, 1, 0) == -1, "null list rejected");
    CHECK(nvmtl_isync_add(&l, 0, 0) == -1, "zero sid rejected");
    CHECK(l.n == 0 && l.ext_sid == NULL, "empty after rejected adds");

    /* Fill past the old 8-slot cap and up to NVMTL_ISYNC_INLINE (64) without heap alloc */
    for (uint32_t i = 1; i <= NVMTL_ISYNC_INLINE; i++) {
        CHECK(nvmtl_isync_add(&l, 100u + i, (i % 7u) == 0 ? 1 : 0) == 0, "inline add");
    }
    CHECK(l.n == NVMTL_ISYNC_INLINE, "inline count == 64");
    CHECK(l.ext_sid == NULL && l.ext_write == NULL && l.cap == 0, "no heap alloc within inline cap");

    /* Deduplication & read -> write upgrade in inline storage */
    CHECK(nvmtl_isync_add(&l, 105u, 0) == 0, "inline dedup read");
    CHECK(l.n == NVMTL_ISYNC_INLINE, "count unchanged after dedup");
    CHECK(nvmtl_isync_writes(&l)[4] == 0, "entry 4 stays read");
    CHECK(nvmtl_isync_add(&l, 105u, 1) == 0, "inline upgrade read -> write");
    CHECK(nvmtl_isync_writes(&l)[4] == 1, "entry 4 upgraded to write");
    CHECK(nvmtl_isync_add(&l, 105u, 0) == 0, "write not downgraded to read");
    CHECK(nvmtl_isync_writes(&l)[4] == 1, "entry 4 stays write");

    /* Spill past NVMTL_ISYNC_INLINE into dynamic storage (200 total entries) */
    for (uint32_t i = NVMTL_ISYNC_INLINE + 1u; i <= 200u; i++) {
        CHECK(nvmtl_isync_add(&l, 100u + i, (i % 5u) == 0 ? 1 : 0) == 0, "dynamic add");
    }
    CHECK(l.n == 200u, "dynamic count == 200");
    CHECK(l.ext_sid != NULL && l.ext_write != NULL && l.cap >= 200u, "dynamic buffers allocated");

    const uint32_t *sids = nvmtl_isync_sids(&l);
    const uint8_t  *wr   = nvmtl_isync_writes(&l);
    for (uint32_t i = 0; i < 200u; i++) {
        CHECK(sids[i] == 101u + i, "sid preserved across inline -> dynamic migration");
        const uint8_t expect_w = (i == 4u) ? 1u
            : ((i < NVMTL_ISYNC_INLINE) ? (((i + 1u) % 7u) == 0 ? 1u : 0u)
                                        : (((i + 1u) % 5u) == 0 ? 1u : 0u));
        CHECK(wr[i] == expect_w, "write bit preserved across growth");
    }

    /* Dedup + upgrade in dynamic storage */
    CHECK(nvmtl_isync_add(&l, 299u, 1) == 0, "dynamic upgrade");
    CHECK(l.n == 200u, "dynamic dedup keeps count");
    CHECK(nvmtl_isync_writes(&l)[198] == 1, "dynamic entry upgraded");

    /* Move-by-value ownership transfer (mirrors NVMTLEventSync part->commands = _c) */
    nvmtl_isync_list moved = l;
    memset(&l, 0, sizeof l);
    CHECK(moved.n == 200u && nvmtl_isync_sids(&moved)[199] == 300u, "moved list intact");
    nvmtl_isync_free(&moved);
    CHECK(moved.n == 0 && moved.cap == 0 && moved.ext_sid == NULL && moved.ext_write == NULL, "freed cleanly");
    nvmtl_isync_free(&moved); /* double-free safe */

    if (g_fail) {
        fprintf(stderr, "isync_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("isync_test: ALL PASS\n");
    return 0;
}
