// SPDX-License-Identifier: MIT
// presentcost: the GPU L2 write-back NMXAccel asks for before every flip ("intelxeL2Flush", IntelXe::l2Flush), as pure
// parts so that tests/l2flush_test.cpp builds them on the host: which forcewake domains a get or put wakes or releases,
// and the debug.intelxe.l2flush_us text.
//
// Linux 7.2 xe_device_l2_flush (drivers/gpu/drm/xe/xe_device.c:1213-1235) takes the GT domain alone
// (CLASS(xe_force_wake, fw_ref)(gt_to_fw(gt), XE_FW_GT), :1224), writes XE2_GLOBAL_INVAL and waits up to 1 ms for it to
// clear. xe_device_td_flush (:1255-1281), which the display calls before each commit (xe_display.c:444-465,
// transient_data_flush), takes that path on BMG (Wa_16023588340, xe_wa_oob.rules:34, graphics 20.01). IntelXe's general
// forcewake (IntelXe::forcewake) wakes GT and render together: the render well is what engine registers need, and it
// is the slower one to leave RC6. debug.intelxe.l2flush_fw 1 takes the GT domain alone for the flush, as Linux; 0 (the
// default) is unchanged.
//
// The references: `full` counts IntelXe::forcewake(true) on the primary GT (GT + render), `gt` the flush's GT-only
// references. The GT domain is awake while either is held, render while `full` is.
#pragma once
#include <stdint.h>
#include <stddef.h>
#ifndef KERNEL
#include <stdio.h>   // snprintf (the kext has the kernel's)
#endif

enum : unsigned { kXeFwWakeGt = 1u, kXeFwWakeRender = 2u, kXeFwSleepRender = 4u, kXeFwSleepGt = 8u };
struct XeFwRefs { uint32_t full, gt; };

// The writes of a get, from the counts before it (the caller counts the reference only when every wake acked).
static inline unsigned xeFwGetFull(XeFwRefs r) { return r.full ? 0u : (r.gt ? kXeFwWakeRender : kXeFwWakeGt | kXeFwWakeRender); }
static inline unsigned xeFwGetGt(XeFwRefs r) { return (r.full || r.gt) ? 0u : kXeFwWakeGt; }
// A full get whose render wake did not ack: what it releases again (the GT domain only if it woke it).
static inline unsigned xeFwGetFullUndo(XeFwRefs before) { return before.gt ? kXeFwSleepRender : kXeFwSleepRender | kXeFwSleepGt; }
// The writes of a put, from the counts after its decrement (a put with no reference writes nothing: the caller checks).
static inline unsigned xeFwPutFull(XeFwRefs after) { return after.full ? 0u : (after.gt ? kXeFwSleepRender : kXeFwSleepRender | kXeFwSleepGt); }
static inline unsigned xeFwPutGt(XeFwRefs after) { return (after.full || after.gt) ? 0u : kXeFwSleepGt; }

// debug.intelxe.l2flush_us: each flush in microseconds, since the last write to it. Diagnostics only (updated without a
// lock by whoever flushes).
struct XeL2Stat {
	uint64_t n, fail, gtOnly;   // flushes, flushes that failed (no forcewake ack, or the invalidation never cleared), GT-only ones
	uint64_t sum[4], max[4];    // wake (the forcewake get), inval (XE2_GLOBAL_INVAL to clear), release (the put), total
};
enum { kXeL2Wake = 0, kXeL2Inval, kXeL2Release, kXeL2Total };
static inline void xeL2StatAdd(XeL2Stat &s, const uint64_t us[4], bool ok, bool gtOnly)
{
	s.n++;
	if (!ok) s.fail++;
	if (gtOnly) s.gtOnly++;
	for (int i = 0; i < 4; i++) { s.sum[i] += us[i]; if (us[i] > s.max[i]) s.max[i] = us[i]; }
}
static inline int xeL2StatFormat(char *b, size_t n, const XeL2Stat &s)
{
	if (!n) return 0;
	static const char *const k[4] = { "wake", "inval", "release", "total" };
	int at = snprintf(b, n, "n %llu fail %llu gt_only %llu", (unsigned long long)s.n, (unsigned long long)s.fail,
	                  (unsigned long long)s.gtOnly);
	if (at < 0) { b[0] = 0; return 0; }
	for (int i = 0; i < 4 && (size_t)at < n; i++) {
		const int r = snprintf(b + at, n - (size_t)at, " | %s avg %llu max %llu", k[i],
		                       (unsigned long long)(s.n ? s.sum[i] / s.n : 0), (unsigned long long)s.max[i]);
		if (r < 0) break;
		at += r;
	}
	if ((size_t)at >= n) at = (int)n - 1;
	return at;
}
