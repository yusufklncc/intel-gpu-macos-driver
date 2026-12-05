/*
 * Per-command-buffer implicit IOSurface sync list (nvmtl_isync_list).
 *
 * Previously nvk_cmdbuf held a fixed 8-slot array (isync_sid[8]); on a real
 * desktop with surfvram=2, WindowServer's composite command buffer routinely
 * samples 15-50+ shared IOSurfaces in a single frame, silently dropping both
 * writer-fence imports and reader-fence attaches from the 9th surface onward
 * and causing live animated background Electron/Chromium layers to race with
 * WindowServer (flickering whenever another window is brought forward).
 *
 * Uses an inline fast path (NVMTL_ISYNC_INLINE = 64 entries, zero malloc for
 * typical frames) and grows dynamically on demand if a single command buffer
 * touches more than 64 distinct IOSurfaces.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef NVMTL_ISYNC_INLINE
#define NVMTL_ISYNC_INLINE 64u
#endif

typedef struct {
    uint32_t inline_sid[NVMTL_ISYNC_INLINE];
    uint8_t  inline_write[NVMTL_ISYNC_INLINE];
    uint32_t *ext_sid;
    uint8_t  *ext_write;
    unsigned  n;
    unsigned  cap;   /* 0 when using inline storage; > NVMTL_ISYNC_INLINE when using ext_* */
} nvmtl_isync_list;

static inline const uint32_t *nvmtl_isync_sids(const nvmtl_isync_list *l)
{
    return l->ext_sid ? l->ext_sid : l->inline_sid;
}

static inline const uint8_t *nvmtl_isync_writes(const nvmtl_isync_list *l)
{
    return l->ext_write ? l->ext_write : l->inline_write;
}

static inline int nvmtl_isync_add(nvmtl_isync_list *l, uint32_t sid, int write)
{
    if (!l || !sid) return -1;
    uint32_t *sids = l->ext_sid ? l->ext_sid : l->inline_sid;
    uint8_t  *wr   = l->ext_write ? l->ext_write : l->inline_write;
    for (unsigned i = 0; i < l->n; i++) {
        if (sids[i] == sid) {
            if (write) wr[i] = 1;
            return 0;
        }
    }
    const unsigned cur_cap = l->ext_sid ? l->cap : NVMTL_ISYNC_INLINE;
    if (l->n >= cur_cap) {
        const unsigned new_cap = cur_cap < 1024u ? cur_cap * 2u : cur_cap + 1024u;
        if (new_cap <= cur_cap || new_cap > 65536u) return -1;
        uint32_t *ns = (uint32_t *)malloc((size_t)new_cap * sizeof(uint32_t));
        uint8_t  *nw = (uint8_t *)malloc((size_t)new_cap * sizeof(uint8_t));
        if (!ns || !nw) { free(ns); free(nw); return -1; }
        memcpy(ns, sids, (size_t)l->n * sizeof(uint32_t));
        memcpy(nw, wr,   (size_t)l->n * sizeof(uint8_t));
        free(l->ext_sid);
        free(l->ext_write);
        l->ext_sid = ns;
        l->ext_write = nw;
        l->cap = new_cap;
        sids = ns;
        wr = nw;
    }
    sids[l->n] = sid;
    wr[l->n] = write ? 1u : 0u;
    l->n++;
    return 0;
}

static inline void nvmtl_isync_free(nvmtl_isync_list *l)
{
    if (!l) return;
    free(l->ext_sid);
    free(l->ext_write);
    l->ext_sid = NULL;
    l->ext_write = NULL;
    l->n = 0;
    l->cap = 0;
}
