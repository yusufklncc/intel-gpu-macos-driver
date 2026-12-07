#define NVMTL_SVPARK_HOST_TEST 1
#include "../nvmtl_svpark.h"

#include <stdio.h>
#include <stdlib.h>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, ...) do { \
    g_checks++; \
    if (!(cond)) { \
        g_fails++; \
        fprintf(stderr, "FAIL line %d: ", __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
    } \
} while (0)

typedef struct {
    long rc;
} FakeSurf;

static long fake_refcnt(const void *p) { return ((const FakeSurf *)p)->rc; }

static nvmtl_svpark_key make_key(const FakeSurf *s, uint32_t sid, uint32_t w, uint32_t h) {
    nvmtl_svpark_key k;
    memset(&k, 0, sizeof k);
    k.surf = s;
    k.sid = sid;
    k.plane = 0;
    k.w = w;
    k.h = h;
    k.vkf = 44;   /* VK_FORMAT_B8G8R8A8_UNORM */
    k.bpp = 4;
    k.row = (size_t)w * 4;
    k.a8 = 0;
    k.stex = 0;
    return k;
}

static nvmtl_svpark_ent make_ent(nvmtl_svpark_key k, uint8_t tiled, size_t bytes, uintptr_t tag) {
    nvmtl_svpark_ent e;
    memset(&e, 0, sizeof e);
    e.key = k;
    e.tiled = tiled;
    e.bytes = bytes;
    e.buf_tag = tag;
    e.img_tag = tag + 1000;
    return e;
}

int main(void) {
    nvmtl_svpark_table tbl;
    nvmtl_svpark_ent dead[NVMTL_SVPARK_SLOTS + 4], out;
    uint32_t nd = 0;
    uint64_t now = 10000000000ull;

    /* 1. Basic put + exact key hit + distinct IOSurfaceRef pointer with SAME sid hits! */
    nvmtl_svpark_init(&tbl);
    FakeSurf s1 = { 2 }, s1_other_handle = { 2 }, s2 = { 2 };
    nvmtl_svpark_key k1 = make_key(&s1, 10, 1440, 900);
    nvmtl_svpark_ent e1 = make_ent(k1, 0, 1440 * 900 * 4, 1);
    nd = 0;
    CHECK(nvmtl_svpark_put_locked(&tbl, &e1, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put e1");
    CHECK(tbl.count == 1 && tbl.bytes == e1.bytes && nd == 0, "count/bytes after put");

    /* Key mismatches must miss */
    nvmtl_svpark_key km = k1; km.w = 1280;
    CHECK(nvmtl_svpark_take_locked(&tbl, &km, 1, now + 1000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 0, "width mismatch");
    km = k1; km.stex = 1;
    CHECK(nvmtl_svpark_take_locked(&tbl, &km, 1, now + 1000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 0, "stex mismatch");
    km = k1; km.row += 64;
    CHECK(nvmtl_svpark_take_locked(&tbl, &km, 1, now + 1000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 0, "row mismatch");
    km = k1; km.sid = 11;
    CHECK(nvmtl_svpark_take_locked(&tbl, &km, 1, now + 1000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 0, "sid mismatch");

    /* Distinct IOSurfaceRef handle with SAME sid MUST HIT (WindowServer Mach-port lookup case!) */
    nvmtl_svpark_key k1_alias = make_key(&s1_other_handle, 10, 1440, 900);
    CHECK(nvmtl_svpark_take_locked(&tbl, &k1_alias, 0, now + 2000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "same sid with different handle hits");
    CHECK(out.buf_tag == 1 && out.img_tag == 1001 && out.key.surf == &s1 && tbl.count == 0 && tbl.bytes == 0, "returns parked surf for CFRelease");
    CHECK(nvmtl_svpark_take_locked(&tbl, &k1, 1, now + 3000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 0, "second take misses");

    /* 2. Multiple parked instances for same surface -> LIFO take */
    nvmtl_svpark_ent e1a = make_ent(k1, 0, 65536, 11);
    nvmtl_svpark_ent e1b = make_ent(k1, 0, 65536, 22);
    nd = 0;
    CHECK(nvmtl_svpark_put_locked(&tbl, &e1a, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put e1a");
    CHECK(nvmtl_svpark_put_locked(&tbl, &e1b, now + 1000, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put e1b");
    CHECK(tbl.count == 2, "two instances parked");
    CHECK(nvmtl_svpark_take_locked(&tbl, &k1, 1, now + 2000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "take LIFO 1");
    CHECK(out.buf_tag == 22, "LIFO returns newest (22)");
    CHECK(nvmtl_svpark_take_locked(&tbl, &k1, 1, now + 3000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "take LIFO 2");
    CHECK(out.buf_tag == 11, "LIFO returns older (11)");

    /* 3. Tile4 entry: read-only (writable=0) hits reader only; writable=1 hits both writer and reader */
    nvmtl_svpark_ent et = make_ent(k1, 1, 65536, 33);
    nd = 0;
    CHECK(nvmtl_svpark_put_locked(&tbl, &et, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put Tile4");
    CHECK(nvmtl_svpark_take_locked(&tbl, &k1, 0, now + 1000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 0, "Tile4 ro writer misses");
    CHECK(nvmtl_svpark_take_locked(&tbl, &k1, 1, now + 1000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "Tile4 reader hits");
    CHECK(out.tiled == 1 && out.buf_tag == 33, "Tile4 payload");
    et.writable = 1;
    CHECK(nvmtl_svpark_put_locked(&tbl, &et, now + 2000, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put Tile4 writable");
    CHECK(nvmtl_svpark_take_locked(&tbl, &k1, 0, now + 3000, fake_refcnt, &out, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "Tile4 writable writer hits");
    CHECK(out.tiled == 1 && out.writable == 1, "Tile4 writable payload");

    /* 4. Dead-surface fast expiry (rc <= 1 after last_ns) vs live surface (idle_ns) */
    FakeSurf s_dead = { 1 }, s_live = { 2 };
    nvmtl_svpark_ent ed = make_ent(make_key(&s_dead, 20, 64, 64), 0, 65536, 40);
    nvmtl_svpark_ent el = make_ent(make_key(&s_live, 21, 64, 64), 0, 65536, 41);
    nd = 0;
    CHECK(nvmtl_svpark_put_locked(&tbl, &ed, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put dead");
    CHECK(nvmtl_svpark_put_locked(&tbl, &el, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put live");
    nd = 0;
    nvmtl_svpark_sweep_locked(&tbl, now + 100000000ull, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS);
    CHECK(nd == 0 && tbl.count == 2, "neither expired at 100ms");
    nd = 0;
    nvmtl_svpark_sweep_locked(&tbl, now + 300000000ull, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS);
    CHECK(nd == 1 && dead[0].buf_tag == 40 && tbl.count == 1, "dead surface evicted at 300ms");
    nd = 0;
    nvmtl_svpark_sweep_locked(&tbl, now + 4100000000ull, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS);
    CHECK(nd == 1 && dead[0].buf_tag == 41 && tbl.count == 0 && tbl.bytes == 0, "live surface evicted at 4.1s");

    /* 5. Demotion drop_sid & drain_all */
    nvmtl_svpark_key k2 = make_key(&s2, 99, 256, 256);
    nd = 0;
    CHECK(nvmtl_svpark_put_locked(&tbl, &e1a, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put sid 10 #1");
    CHECK(nvmtl_svpark_put_locked(&tbl, &e1b, now + 1, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put sid 10 #2");
    nvmtl_svpark_ent e2 = make_ent(k2, 0, 262144, 99);
    CHECK(nvmtl_svpark_put_locked(&tbl, &e2, now + 2, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "put sid 99");
    nd = 0;
    CHECK(nvmtl_svpark_drop_sid_locked(&tbl, 10, dead, &nd, NVMTL_SVPARK_SLOTS) == 2 && nd == 2 && tbl.count == 1, "drop_sid");
    nd = 0;
    CHECK(nvmtl_svpark_drain_all_locked(&tbl, dead, &nd, NVMTL_SVPARK_SLOTS) == 1 && nd == 1 && tbl.count == 0, "drain_all");

    /* 6. Slot cap & byte cap LRU eviction */
    nvmtl_svpark_init(&tbl);
    tbl.max_slots = 4;
    FakeSurf fs[5] = { {2}, {2}, {2}, {2}, {2} };
    for (uint32_t i = 0; i < 4; i++) {
        nd = 0;
        nvmtl_svpark_ent ei = make_ent(make_key(&fs[i], 100 + i, 64, 64), 0, 65536, 100 + i);
        CHECK(nvmtl_svpark_put_locked(&tbl, &ei, now + i * 1000, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "fill %u", i);
    }
    nd = 0;
    nvmtl_svpark_ent e4 = make_ent(make_key(&fs[4], 104, 64, 64), 0, 65536, 104);
    CHECK(nvmtl_svpark_put_locked(&tbl, &e4, now + 5000, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1 && nd == 1 && dead[0].buf_tag == 100, "slot LRU");

    nvmtl_svpark_init(&tbl);
    tbl.max_bytes = 200000;
    nd = 0;
    nvmtl_svpark_ent big = make_ent(make_key(&fs[0], 200, 512, 512), 0, 300000, 200);
    CHECK(nvmtl_svpark_put_locked(&tbl, &big, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 0, "oversized refused");
    nvmtl_svpark_ent b1 = make_ent(make_key(&fs[0], 201, 64, 64), 0, 90000, 201);
    nvmtl_svpark_ent b2 = make_ent(make_key(&fs[1], 202, 64, 64), 0, 90000, 202);
    nvmtl_svpark_ent b3 = make_ent(make_key(&fs[2], 203, 64, 64), 0, 150000, 203);
    CHECK(nvmtl_svpark_put_locked(&tbl, &b1, now, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "b1");
    CHECK(nvmtl_svpark_put_locked(&tbl, &b2, now + 1000, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1, "b2");
    nd = 0;
    CHECK(nvmtl_svpark_put_locked(&tbl, &b3, now + 2000, fake_refcnt, dead, &nd, NVMTL_SVPARK_SLOTS) == 1 && nd == 2 && tbl.bytes == 150000, "byte LRU");

    /* 7. nvmtl_privpark tests */
    nvmtl_privpark_table pt;
    nvmtl_privpark_ent pdead[NVMTL_PRIVPARK_SLOTS + 4], pout;
    nvmtl_privpark_init(&pt);
    nvmtl_privpark_key pk1 = { 2880, 1800, 44, 4, 0, 1, 0, 1, 0, 1 };
    nvmtl_privpark_ent pe1 = { pk1, 20736000, 0, 10, 501 };
    nvmtl_privpark_ent pe2 = { pk1, 20736000, 0, 20, 502 };
    nd = 0;
    CHECK(nvmtl_privpark_put_locked(&pt, &pe1, now, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "priv put 1");
    CHECK(nvmtl_privpark_put_locked(&pt, &pe2, now + 500, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "priv put 2");
    CHECK(pt.count == 2 && pt.bytes == 41472000, "priv count/bytes");

    /* GPU submission fence safety: never reuse an entry whose seq > sub_wm */
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pk1, now + 1000, 5, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "priv in-flight rejected (wm 5)");
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pk1, now + 1000, 15, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 501, "priv ready seq 10 hits (wm 15)");
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pk1, now + 1000, 15, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "priv in-flight seq 20 still rejected");
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pk1, now + 1000, 20, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 502, "priv ready seq 20 hits (wm 20)");
    CHECK(pt.count == 0 && pt.bytes == 0, "priv empty after seq test");
    CHECK(nvmtl_privpark_put_locked(&pt, &pe1, now, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "priv re-put 1");
    CHECK(nvmtl_privpark_put_locked(&pt, &pe2, now + 500, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "priv re-put 2");

    nvmtl_privpark_key pkm = pk1; pkm.stex = 0;
    CHECK(nvmtl_privpark_take_locked(&pt, &pkm, now + 1000, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "priv stex mismatch");
    CHECK(nvmtl_privpark_take_locked(&pt, &pk1, now + 1000, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 502, "priv LIFO hit 502");
    CHECK(nvmtl_privpark_take_locked(&pt, &pk1, now + 1500, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 501, "priv LIFO hit 501");
    CHECK(pt.count == 0 && pt.bytes == 0, "priv empty");

    /* 8. privpark depth, MSAA, mipmap, and a8 swizzle isolation */
    nvmtl_privpark_key pkd1 = { 512, 512, 126, 0, 0, 0, 1, 1, 2, 1 };
    nvmtl_privpark_key pkd4 = { 512, 512, 126, 0, 0, 0, 1, 4, 2, 1 };
    nvmtl_privpark_key pkds = { 512, 512, 126, 0, 0, 0, 1, 1, 6, 1 };
    nvmtl_privpark_key pkc4 = { 512, 512, 44,  4, 0, 0, 0, 4, 0, 1 };
    nvmtl_privpark_ent ed1 = { pkd1, 1048576, 0, 0, 701 };
    nvmtl_privpark_ent ed4 = { pkd4, 4194304, 0, 0, 702 };
    nvmtl_privpark_ent ec4 = { pkc4, 4194304, 0, 0, 703 };
    nd = 0;
    CHECK(nvmtl_privpark_put_locked(&pt, &ed1, now, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "depth 1x put");
    CHECK(nvmtl_privpark_put_locked(&pt, &ed4, now + 100, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "depth 4x put");
    CHECK(nvmtl_privpark_put_locked(&pt, &ec4, now + 200, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "color 4x put");
    CHECK(nvmtl_privpark_take_locked(&pt, &pkds, now + 300, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "depth aspect mismatch");
    nvmtl_privpark_key pkc1 = pkc4; pkc1.samples = 1;
    CHECK(nvmtl_privpark_take_locked(&pt, &pkc1, now + 300, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "color samples mismatch");
    nvmtl_privpark_key pkd_as_c = pkd1; pkd_as_c.depth = 0;
    CHECK(nvmtl_privpark_take_locked(&pt, &pkd_as_c, now + 300, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "depth vs color mismatch");
    CHECK(nvmtl_privpark_take_locked(&pt, &pkd4, now + 300, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 702, "depth 4x hit");
    CHECK(nvmtl_privpark_take_locked(&pt, &pkc4, now + 300, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 703, "color 4x hit");
    CHECK(nvmtl_privpark_take_locked(&pt, &pkd1, now + 300, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 701, "depth 1x hit");
    CHECK(pt.count == 0 && pt.bytes == 0, "depth/msaa empty");

    /* 9. privpark mipmapped variable-blur backdrop & a8 swizzle separation */
    nvmtl_privpark_key pkmip1 = { 1440, 900, 37, 4, 0, 0, 0, 1, 0, 1 };
    nvmtl_privpark_key pkmip6 = { 1440, 900, 37, 4, 0, 0, 0, 1, 0, 6 };
    nvmtl_privpark_key pka8_2 = { 1440, 900, 37, 4, 2, 0, 0, 1, 0, 1 };
    nvmtl_privpark_ent emip6 = { pkmip6, 6912000, 0, 30, 801 };
    nvmtl_privpark_ent ea8_2 = { pka8_2, 5184000, 0, 30, 802 };
    nd = 0;
    CHECK(nvmtl_privpark_put_locked(&pt, &emip6, now, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "mip6 put");
    CHECK(nvmtl_privpark_put_locked(&pt, &ea8_2, now + 100, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "a8=2 put");
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pkmip1, now + 200, 30, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "mip1 misses mip6 and a8=2");
    nvmtl_privpark_key pkmip5 = pkmip6; pkmip5.mips = 5;
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pkmip5, now + 200, 30, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "mip5 misses mip6");
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pkmip6, now + 200, 29, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 0, "mip6 in-flight rejected");
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pkmip6, now + 200, 30, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 801, "mip6 ready hit");
    CHECK(nvmtl_privpark_take_ready_locked(&pt, &pka8_2, now + 200, 30, &pout, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && pout.img_tag == 802, "a8=2 ready hit");
    CHECK(pt.count == 0 && pt.bytes == 0, "mip/a8 empty");

    /* privpark idle expiry + byte LRU */
    pt.max_bytes = 50000000;
    nvmtl_privpark_key pk2 = { 1440, 900, 44, 4, 0, 1, 0, 1, 0, 1 };
    nvmtl_privpark_ent pa = { pk1, 25000000, 0, 0, 601 };
    nvmtl_privpark_ent pb = { pk2, 25000000, 0, 0, 602 };
    nvmtl_privpark_ent pc = { pk2, 30000000, 0, 0, 603 };
    nd = 0;
    CHECK(nvmtl_privpark_put_locked(&pt, &pa, now, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "priv pa");
    CHECK(nvmtl_privpark_put_locked(&pt, &pb, now + 1000, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1, "priv pb");
    nd = 0;
    CHECK(nvmtl_privpark_put_locked(&pt, &pc, now + 2000, pdead, &nd, NVMTL_PRIVPARK_SLOTS) == 1 && nd == 2 && pt.bytes == 30000000, "priv byte LRU");
    nd = 0;
    nvmtl_privpark_sweep_locked(&pt, now + 5000000000ull, pdead, &nd, NVMTL_PRIVPARK_SLOTS);
    CHECK(nd == 1 && pdead[0].img_tag == 603 && pt.count == 0 && pt.bytes == 0, "priv idle sweep");

    printf("svpark_test: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
