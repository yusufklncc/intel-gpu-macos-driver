/*
 * NMXAccel (kexts/NVRM/accel, PolyForm Noncommercial 1.0.0 with the rest of this directory): where the time of one
 * presented frame goes, stage by stage, for debug.nmxaccel_present_us. Plain data and a formatter, so the text can be
 * checked off the machine (tests/nmx_present_stats_test.cpp).
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 *
 * A frame WindowServer presents (performTransaction -> nmxIopAsyncStart) is taken by the present worker (a thread call),
 * waits for its GPU work (the plugin's mark), has the GPU's L2 written back (intelxeL2Flush, BMG Wa_16023588340), is armed
 * as a flip that latches at the next start of vblank, is seen on the panel by IntelXeFB's VBL thread (nmxFlipDone), and
 * is finished on the worker again (signalTransactionInterrupt; on the VBL thread itself with debug.nmxaccel_finish_direct,
 * nmx_finish_route.h), which is when WindowServer may present the next one.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifndef KERNEL
#include <stdio.h>   // snprintf (the kext has the kernel's)
#endif

enum NmxStage {
    kNmxStGap = 0,   // between two presents (1 / the present rate)
    kNmxStTake,      // present (or the landing of the frame it queued behind) -> the worker starts on it
    kNmxStMark,      // the wait for its GPU work
    kNmxStL2,        // the L2 write-back before the flip
    kNmxStFlip,      // armed -> IntelXeFB saw it on the panel
    kNmxStFinish,    // seen -> finished on the worker (the transaction completes)
    kNmxStTotal,     // present -> finished
    kNmxStCount
};

struct NmxStat { uint64_t n, sum, max; };

static inline void nmxStatAdd(NmxStat &s, uint64_t us)
{
    s.n++; s.sum += us;
    if (us > s.max) s.max = us;
}

static inline const char *nmxStageName(int i)
{
    static const char *const k[kNmxStCount] = { "gap", "take", "mark", "l2", "flip", "finish", "total" };
    return i >= 0 && i < kNmxStCount ? k[i] : "?";
}

// "name n avg max" per stage, in microseconds; the length written (at most n - 1)
static inline int nmxStatsFormat(char *b, size_t n, const NmxStat *st)
{
    if (!n) return 0;
    b[0] = 0;
    size_t at = 0;
    for (int i = 0; i < kNmxStCount; i++) {
        const NmxStat &s = st[i];
        const int r = snprintf(b + at, n - at, "%s%s n %llu avg %llu max %llu", i ? " | " : "", nmxStageName(i),
                         (unsigned long long)s.n, (unsigned long long)(s.n ? s.sum / s.n : 0), (unsigned long long)s.max);
        if (r > 0) at += (size_t)r;
        if (at >= n) { at = n - 1; break; }
    }
    return (int)at;
}
