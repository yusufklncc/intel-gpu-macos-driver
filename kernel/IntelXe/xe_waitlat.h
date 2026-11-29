// SPDX-License-Identifier: MIT
// dispatchlat: the completion side of a small job's round trip (branch dispatchlat, 29 Nov 2026), the parts that can be
// checked off the GPU (tests/waitlat_test.cpp).
//
// debug.intelxe.sync_spin_us (default 0): a SYNCOBJ_WAIT whose fences are all queue seqnos polls them, with the client
// lock dropped, for up to that long before it sleeps. A short job's waiter then sees the seqno as it lands instead of
// after MSI -> work loop thread -> wakeAll -> waiter (the plugin's NVMTL_FENCE_SPIN_US polled the same way from user
// space, one ioctl and one client-lock round per poll). Linux xe does not poll (drm_syncobj.c:1174 schedule_timeout).
//
// The filter interrupt source (IntelXe::irqInit) is opt-in: the plain IOInterruptEventSource of 0.1.7 is the default; the
// boot-arg -intelxe_irqfilter or NVRAM intelxe-irqfilter=1 (read once, when the interrupt is first set up) installs the
// IOFilterInterruptEventSource whose filter is xeIrqFilter. -intelxe_noirqfilter (the switch of the first dispatchlat
// build, when the filter was the default) is kept and wins over both. debug.intelxe.irq_wake acts only with the filter.
//
// debug.intelxe.irq_wake (default 0; needs the filter source): the interrupt's filter routine (primary interrupt context) bumps the wait
// generation and wakes the waiters at once; the work loop's handler still acknowledges the interrupt and wakes them
// again under gWaitLock, so a wakeup the filter loses to the sleep race (no lock in interrupt context) costs what it
// costs today. Linux signals the fence from the hard interrupt (xe_irq.c:767 request_irq, xe_hw_engine.c:1046
// xe_hw_fence_irq_run -> irq_work, xe_hw_fence.c:50) and wakes only the waiting task (drm_syncobj.c:1010).
#pragma once
#include <stdint.h>

static constexpr uint32_t kXeSpinMaxFences = 8;   // a wait on more handles does not poll
static constexpr int kXeSpinMaxUs = 1000;         // the knob's ceiling

// The end of the poll (mach-absolute ns): min(spinUs, the wait's own deadline); 0 = no poll (knob off, a poll-only wait
// with timeout 0, or a deadline already past).
static inline uint64_t xeSpinUntil(uint64_t now, int spinUs, int64_t timeoutAbs) {
	if (spinUs <= 0 || timeoutAbs <= 0 || (uint64_t)timeoutAbs <= now) return 0;
	const uint64_t us = (uint64_t)(spinUs > kXeSpinMaxUs ? kXeSpinMaxUs : spinUs);
	const uint64_t end = now + us * 1000ull;
	return end < (uint64_t)timeoutAbs ? end : (uint64_t)timeoutAbs;
}

// The poll's stop condition over n fences of which `signaled` have signaled: WAIT_ALL every one, else any one. Only a
// hint: the wait itself re-checks its condition under the locks afterwards (waitUntil), so a poll that stops early or
// late changes when the waiter looks, never what it decides.
static inline bool xeSpinMet(uint32_t signaled, uint32_t n, bool all) { return n && (all ? signaled == n : signaled > 0); }

// debug.intelxe.jobtime with polled waits: a waiter that saw the seqno before the interrupt was handled woke after the
// end-of-job store (d) and before the interrupt time stamp; its job is counted with the interrupt at the wake (the
// "->irq handled" bin is then the poll's detection, "irq->waiter" 0) instead of being skipped as out of order.
static inline uint32_t xeJtIrqFor(uint32_t d, uint32_t irq, uint32_t wake) {
	if ((int32_t)(wake - irq) < 0 && (int32_t)(wake - d) >= 0) return wake;
	return irq;
}

// Whether irqInit installs the filter source: the request (boot-arg -intelxe_irqfilter, or NVRAM intelxe-irqfilter whose
// value starts with '1'; nv may be null: not set) unless -intelxe_noirqfilter is given.
static inline bool xeIrqFilterWanted(bool argOn, bool argOff, const char *nv) {
	if (argOff) return false;
	return argOn || (nv && nv[0] == '1');
}
// irq_wake's effect: only with the filter source installed (without it nothing runs in interrupt context).
static inline bool xeIrqWakeActive(int irqWake, bool filterInstalled) { return irqWake != 0 && filterInstalled; }

// Counters of debug.intelxe.waitlat_stats (relaxed atomics: interrupt context and waiters update them).
struct XeWaitLatStats {
	uint64_t filterIrqs;     // filter routine runs
	uint64_t earlyWakes;     // of them, wakeups made there (irq_wake 1)
	uint64_t spins;          // waits that polled
	uint64_t spinHits;       // polls that saw the condition met
	uint64_t spinNs;         // time spent polling
	uint64_t spinSkipped;    // waits that could not poll (a fence not yet submitted, a sync file, a bind or TLB fence)
};
