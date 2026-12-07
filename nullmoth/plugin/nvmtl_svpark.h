/*
 * Shared-VRAM IOSurface backing park (nvmtl_svpark) + Private IOSurface image
 * park (nvmtl_privpark).
 *
 * 1. nvmtl_svpark:
 *    Processes (WindowServer, CoreAnimation, Chromium/Electron, WebKit) wrap
 *    the same live IOSurface ID in a fresh MTLTexture every frame and release
 *    it at frame end. In WindowServer (CA::Render::FlattenManager), distinct
 *    IOSurfaceRef handles can refer to the same kernel IOSurface ID across
 *    lookups, so the key matches by (sid, plane, w, h, vkf, bpp, row, a8, stex)
 *    rather than IOSurfaceRef pointer identity. While an entry is parked, the
 *    park holds CFRetain(surf), which prevents XNU from recycling that sid.
 *
 * 2. nvmtl_privpark:
 *    When an IOSurface wrapper falls back to a private VkImage (e.g.
 *    WindowServer full-screen composites under surfvram_wsfull, or CoreAnimation
 *    FlattenNode Liquid Glass intermediates), destroying that VkImage at frame
 *    end triggers VM_UNBIND + GuC TLB invalidation and forces the next frame's
 *    nvmtl_vk_image_create_typed -> xe_gem_create -> synchronous sysCcsClear
 *    (1-10 ms each, 200+ MB/s under Liquid Glass). Parking the standalone
 *    private nvk_image by (w, h, vkf, bpp, a8, stex) lets the next frame reuse
 *    the already-allocated, already-CCS-cleared, already-VM_BOUND image.
 *
 * Design invariants (matching nvmtl_surfimp and svfix2):
 *   - Exclusive ownership: parked entries are moved out of -dealloc (after
 *     nvmtl_vk_image_upload_barrier) and moved into a single new NVMTLTexture.
 *   - Prompt release: svpark evicts entries whose refcnt(surf) <= 1 after
 *     NVMTL_SVPARK_LAST_NS (250 ms) and any entry idle > NVMTL_SVPARK_IDLE_NS
 *     (4 s); privpark evicts entries idle > NVMTL_PRIVPARK_IDLE_NS (4 s) or
 *     over slot/byte budget (LRU).
 *   - Lock discipline: pure table ops run under leaf spin locks and return
 *     victims in dead[] arrays; Vulkan defer/destroy and CFRelease run outside.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef NVMTL_SVPARK_SLOTS
#define NVMTL_SVPARK_SLOTS 128u
#endif
#ifndef NVMTL_SVPARK_BYTES
#define NVMTL_SVPARK_BYTES ((size_t)512u << 20)
#endif
#ifndef NVMTL_SVPARK_IDLE_NS
#define NVMTL_SVPARK_IDLE_NS (4000000000ull)
#endif
#ifndef NVMTL_SVPARK_LAST_NS
#define NVMTL_SVPARK_LAST_NS (250000000ull)
#endif
#ifndef NVMTL_SVPARK_REAP_NS
#define NVMTL_SVPARK_REAP_NS (100000000ull)
#endif

#ifndef NVMTL_PRIVPARK_SLOTS
#define NVMTL_PRIVPARK_SLOTS 128u
#endif
#ifndef NVMTL_PRIVPARK_BYTES
#define NVMTL_PRIVPARK_BYTES ((size_t)512u << 20)
#endif
#ifndef NVMTL_PRIVPARK_IDLE_NS
#define NVMTL_PRIVPARK_IDLE_NS (4000000000ull)
#endif

typedef struct {
    const void *surf;   /* retained IOSurfaceRef keeping sid alive; NOT part of equality key */
    uint32_t sid;
    uint32_t plane;
    uint32_t w, h;
    uint32_t vkf, bpp;
    size_t row;
    uint8_t a8;
    uint8_t stex;
} nvmtl_svpark_key;

typedef struct {
    nvmtl_svpark_key key;
    uint8_t tiled;
    uint8_t writable;   /* 1: VkImage created with render=1 (safe for both writers and readers) */
    size_t bytes;
    uint64_t used;
#ifndef NVMTL_SVPARK_HOST_TEST
    nvk_buffer buf;
    nvk_image img;
#else
    uintptr_t buf_tag;
    uintptr_t img_tag;
#endif
} nvmtl_svpark_ent;

typedef struct {
    nvmtl_svpark_ent slots[NVMTL_SVPARK_SLOTS];
    uint32_t count;
    size_t bytes;
    uint32_t max_slots;
    size_t max_bytes;
    uint64_t idle_ns;
    uint64_t last_ns;
    uint64_t hits;
    uint64_t misses;
    uint64_t parked;
    uint64_t evicted;
    uint64_t dropped;
} nvmtl_svpark_table;

typedef long (*nvmtl_svpark_refcnt_fn)(const void *surf);

static inline void nvmtl_svpark_init(nvmtl_svpark_table *t)
{
    memset(t, 0, sizeof *t);
    t->max_slots = NVMTL_SVPARK_SLOTS;
    t->max_bytes = NVMTL_SVPARK_BYTES;
    t->idle_ns = NVMTL_SVPARK_IDLE_NS;
    t->last_ns = NVMTL_SVPARK_LAST_NS;
}

/* Match by kernel IOSurface ID (sid) + layout/format, NOT IOSurfaceRef pointer:
   WindowServer/CoreAnimation frequently wrap the same sid in distinct IOSurfaceRef
   handles across frames, while our CFRetain(e->key.surf) prevents sid recycling. */
static inline int nvmtl_svpark_key_eq(const nvmtl_svpark_key *a, const nvmtl_svpark_key *b)
{
    return a->sid != 0 && a->sid == b->sid && a->plane == b->plane &&
           a->w == b->w && a->h == b->h && a->vkf == b->vkf && a->bpp == b->bpp &&
           a->row == b->row && a->a8 == b->a8 && a->stex == b->stex;
}

static inline void nvmtl_svpark_remove_at(nvmtl_svpark_table *t, uint32_t idx,
                                          nvmtl_svpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    nvmtl_svpark_ent e = t->slots[idx];
    if (t->bytes >= e.bytes) t->bytes -= e.bytes; else t->bytes = 0;
    t->count--;
    if (idx < t->count) t->slots[idx] = t->slots[t->count];
    memset(&t->slots[t->count], 0, sizeof t->slots[t->count]);
    if (dead && nd && *nd < max_dead) dead[(*nd)++] = e;
}

static inline int nvmtl_svpark_is_expired(const nvmtl_svpark_table *t, const nvmtl_svpark_ent *e,
                                          uint64_t now, nvmtl_svpark_refcnt_fn refcnt_fn)
{
    if (now <= e->used) return 0;
    const uint64_t idle = now - e->used;
    if (idle > t->idle_ns) return 1;
    if (idle > t->last_ns && refcnt_fn && refcnt_fn(e->key.surf) <= 1) return 1;
    return 0;
}

static inline void nvmtl_svpark_sweep_locked(nvmtl_svpark_table *t, uint64_t now,
                                             nvmtl_svpark_refcnt_fn refcnt_fn,
                                             nvmtl_svpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    uint32_t i = 0;
    while (i < t->count) {
        if (nvmtl_svpark_is_expired(t, &t->slots[i], now, refcnt_fn)) {
            if (dead && nd && *nd >= max_dead) break;
            nvmtl_svpark_remove_at(t, i, dead, nd, max_dead);
            t->evicted++;
            continue;
        }
        i++;
    }
}

static inline int nvmtl_svpark_take_locked(nvmtl_svpark_table *t, const nvmtl_svpark_key *key,
                                           int reader_ok, uint64_t now,
                                           nvmtl_svpark_refcnt_fn refcnt_fn,
                                           nvmtl_svpark_ent *out,
                                           nvmtl_svpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    int best = -1;
    uint32_t i = 0;
    while (i < t->count) {
        nvmtl_svpark_ent *e = &t->slots[i];
        const int match = nvmtl_svpark_key_eq(&e->key, key) && (!e->tiled || (!key->a8 && (reader_ok || e->writable)));
        if (!match && nvmtl_svpark_is_expired(t, e, now, refcnt_fn)) {
            if (!dead || !nd || *nd < max_dead) {
                if (best == (int)(t->count - 1)) best = (int)i;
                nvmtl_svpark_remove_at(t, i, dead, nd, max_dead);
                t->evicted++;
                continue;
            }
        }
        if (match && (best < 0 || e->used >= t->slots[best].used)) best = (int)i;
        i++;
    }
    if (best >= 0) {
        *out = t->slots[best];
        if (t->bytes >= out->bytes) t->bytes -= out->bytes; else t->bytes = 0;
        t->count--;
        if ((uint32_t)best < t->count) t->slots[best] = t->slots[t->count];
        memset(&t->slots[t->count], 0, sizeof t->slots[t->count]);
        t->hits++;
        return 1;
    }
    t->misses++;
    return 0;
}

static inline int nvmtl_svpark_put_locked(nvmtl_svpark_table *t, const nvmtl_svpark_ent *in,
                                          uint64_t now, nvmtl_svpark_refcnt_fn refcnt_fn,
                                          nvmtl_svpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    nvmtl_svpark_sweep_locked(t, now, refcnt_fn, dead, nd, max_dead);
    if (!in || !in->key.surf || !in->key.sid || !t->max_slots || in->bytes > t->max_bytes) return 0;
    while (t->count >= t->max_slots || t->bytes + in->bytes > t->max_bytes) {
        if (!t->count || (dead && nd && *nd >= max_dead)) return 0;
        uint32_t lru = 0;
        for (uint32_t i = 1; i < t->count; i++)
            if (t->slots[i].used < t->slots[lru].used) lru = i;
        nvmtl_svpark_remove_at(t, lru, dead, nd, max_dead);
        t->evicted++;
    }
    nvmtl_svpark_ent e = *in;
    e.used = now;
    t->slots[t->count++] = e;
    t->bytes += e.bytes;
    t->parked++;
    return 1;
}

static inline uint32_t nvmtl_svpark_drop_sid_locked(nvmtl_svpark_table *t, uint32_t sid,
                                                    nvmtl_svpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    uint32_t removed = 0, i = 0;
    while (i < t->count) {
        if (t->slots[i].key.sid == sid) {
            if (dead && nd && *nd >= max_dead) break;
            nvmtl_svpark_remove_at(t, i, dead, nd, max_dead);
            t->dropped++;
            removed++;
            continue;
        }
        i++;
    }
    return removed;
}

static inline uint32_t nvmtl_svpark_drain_all_locked(nvmtl_svpark_table *t,
                                                     nvmtl_svpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    uint32_t removed = 0;
    while (t->count) {
        if (dead && nd && *nd >= max_dead) break;
        nvmtl_svpark_remove_at(t, t->count - 1, dead, nd, max_dead);
        t->dropped++;
        removed++;
    }
    return removed;
}

/* ─── Private IOSurface-fallback VkImage park (nvmtl_privpark) ─── */

typedef struct {
    uint32_t w, h;
    uint32_t vkf, bpp;
    uint8_t a8;
    uint8_t stex;
    uint8_t depth;
    uint8_t samples;
    uint8_t aspect;
    uint8_t mips;
} nvmtl_privpark_key;

typedef struct {
    nvmtl_privpark_key key;
    size_t bytes;
    uint64_t used;
    uint64_t seq;       /* GPU submission sequence when parked; only reusable once sub_wm >= seq */
#ifndef NVMTL_SVPARK_HOST_TEST
    nvk_image img;
#else
    uintptr_t img_tag;
#endif
} nvmtl_privpark_ent;

typedef struct {
    nvmtl_privpark_ent slots[NVMTL_PRIVPARK_SLOTS];
    uint32_t count;
    size_t bytes;
    uint32_t max_slots;
    size_t max_bytes;
    uint64_t idle_ns;
    uint64_t hits;
    uint64_t misses;
    uint64_t parked;
    uint64_t evicted;
} nvmtl_privpark_table;

static inline void nvmtl_privpark_init(nvmtl_privpark_table *t)
{
    memset(t, 0, sizeof *t);
    t->max_slots = NVMTL_PRIVPARK_SLOTS;
    t->max_bytes = NVMTL_PRIVPARK_BYTES;
    t->idle_ns = NVMTL_PRIVPARK_IDLE_NS;
}

static inline int nvmtl_privpark_key_eq(const nvmtl_privpark_key *a, const nvmtl_privpark_key *b)
{
    return a->w == b->w && a->h == b->h && a->vkf == b->vkf && a->bpp == b->bpp &&
           a->a8 == b->a8 && a->stex == b->stex &&
           a->depth == b->depth && a->samples == b->samples && a->aspect == b->aspect &&
           a->mips == b->mips;
}

static inline void nvmtl_privpark_remove_at(nvmtl_privpark_table *t, uint32_t idx,
                                            nvmtl_privpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    nvmtl_privpark_ent e = t->slots[idx];
    if (t->bytes >= e.bytes) t->bytes -= e.bytes; else t->bytes = 0;
    t->count--;
    if (idx < t->count) t->slots[idx] = t->slots[t->count];
    memset(&t->slots[t->count], 0, sizeof t->slots[t->count]);
    if (dead && nd && *nd < max_dead) dead[(*nd)++] = e;
}

static inline void nvmtl_privpark_sweep_locked(nvmtl_privpark_table *t, uint64_t now,
                                               nvmtl_privpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    uint32_t i = 0;
    while (i < t->count) {
        if (now > t->slots[i].used && (now - t->slots[i].used) > t->idle_ns) {
            if (dead && nd && *nd >= max_dead) break;
            nvmtl_privpark_remove_at(t, i, dead, nd, max_dead);
            t->evicted++;
            continue;
        }
        i++;
    }
}

static inline int nvmtl_privpark_take_ready_locked(nvmtl_privpark_table *t, const nvmtl_privpark_key *key,
                                                   uint64_t now, uint64_t sub_wm, nvmtl_privpark_ent *out,
                                                   nvmtl_privpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    int best = -1;
    uint32_t i = 0;
    while (i < t->count) {
        nvmtl_privpark_ent *e = &t->slots[i];
        const int match = nvmtl_privpark_key_eq(&e->key, key) && e->seq <= sub_wm;
        if (!match && now > e->used && (now - e->used) > t->idle_ns) {
            if (!dead || !nd || *nd < max_dead) {
                if (best == (int)(t->count - 1)) best = (int)i;
                nvmtl_privpark_remove_at(t, i, dead, nd, max_dead);
                t->evicted++;
                continue;
            }
        }
        if (match && (best < 0 || e->used >= t->slots[best].used)) best = (int)i;
        i++;
    }
    if (best >= 0) {
        *out = t->slots[best];
        if (t->bytes >= out->bytes) t->bytes -= out->bytes; else t->bytes = 0;
        t->count--;
        if ((uint32_t)best < t->count) t->slots[best] = t->slots[t->count];
        memset(&t->slots[t->count], 0, sizeof t->slots[t->count]);
        t->hits++;
        return 1;
    }
    t->misses++;
    return 0;
}

static inline int nvmtl_privpark_take_locked(nvmtl_privpark_table *t, const nvmtl_privpark_key *key,
                                             uint64_t now, nvmtl_privpark_ent *out,
                                             nvmtl_privpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    return nvmtl_privpark_take_ready_locked(t, key, now, UINT64_MAX, out, dead, nd, max_dead);
}

static inline int nvmtl_privpark_put_locked(nvmtl_privpark_table *t, const nvmtl_privpark_ent *in,
                                            uint64_t now,
                                            nvmtl_privpark_ent *dead, uint32_t *nd, uint32_t max_dead)
{
    nvmtl_privpark_sweep_locked(t, now, dead, nd, max_dead);
    if (!in || !in->key.w || !in->key.h || !t->max_slots || in->bytes > t->max_bytes) return 0;
    while (t->count >= t->max_slots || t->bytes + in->bytes > t->max_bytes) {
        if (!t->count || (dead && nd && *nd >= max_dead)) return 0;
        uint32_t lru = 0;
        for (uint32_t i = 1; i < t->count; i++)
            if (t->slots[i].used < t->slots[lru].used) lru = i;
        nvmtl_privpark_remove_at(t, lru, dead, nd, max_dead);
        t->evicted++;
    }
    nvmtl_privpark_ent e = *in;
    e.used = now;
    t->slots[t->count++] = e;
    t->bytes += e.bytes;
    t->parked++;
    return 1;
}
