// SPDX-License-Identifier: MIT
// slpcboost: debug.intelxe.slpc_boost, a ten-second lease on the GT's lowest clock that any user may ask for
// (docs/design/DESIGN-game-mode.md, section 2), and since 14 Nov the kernel's own short display lease on the same floor
// (dispboost, XeDispLease below; docs/design/DESIGN-display-boost.md). The pure parts, so that tests/slpcboost_test.cpp builds them on the host;
// the glue (the sysctl, the timer, the H2G) is in xe_core.cpp next to slpcParams.
//
// Linux (v7.2 xe_guc_pc.c) has one minimum: xe_guc_pc_set_min_freq (sysfs freq0/min_freq, root) checks RPn..RP0,
// returns -EAGAIN while the PC is not ready ("might be in the middle of a gt reset"), and pc_set_min_freq sends
// SLPC_PARAM_IGNORE_EFFICIENT_FREQUENCY (min < RPe) and then SLPC_PARAM_GLOBAL_MIN_GT_UNSLICE_FREQ_MHZ. The lease uses
// the same two parameters; what it adds is who may ask and for how long:
//  - a write of N MHz asks for a floor of N for kXeBoostLeaseNs after the write; a write before the end renews it (and
//    may change N); 0 ends it. One lease for the whole GPU, not one per requester: the latest write wins. Two users
//    share it: B's write replaces A's floor and end, and a release by either ends it for both (the other's next
//    renewal, every few seconds in the app, takes a new one). No user can hold the clock above the administrator's
//    ceiling or for longer than 10 s after the last write, so sharing costs at most power, never a lower floor;
//  - the floor is clamped to [RPn, the ceiling], the ceiling being debug.intelxe.slpc_max (0 = RP0) clamped to RPn..RP0
//    as slpcParams clamps it, so the lease never lifts the clock above what the administrator allowed. The minimum the
//    GuC is given while a lease runs is the higher of the lease's floor and the administrator's own (slpc_min): a lease
//    never lowers the floor;
//  - at most kXeBoostRateMax requests (N > 0) per kXeBoostRateWindowNs, whoever makes them (EBUSY beyond): a renewal
//    every few seconds needs one. Releases (0) are always taken and not counted;
//  - nothing while the GT is suspended, in a reset, wedged or without SLPC (EAGAIN, as Linux), except a release;
//  - system sleep ends the lease (the GuC is reset; the resume sends the administrator's floor).
//
// Live range (sysman2, 13 Nov): debug.intelxe.slpc_min and slpc_max are the administrator's floor and ceiling, root
// only, as Linux's freq0/min_freq and max_freq (xe_gt_freq.c min_freq_store / max_freq_store, mode 0644): a write is
// sent to the GuC at once while SLPC runs (xeSlpcKnobWrite: MAX = the new ceiling, then the minimum the lease rules
// give with it), and kept for every later SLPC start (bring-up, GT reset, wake: slpcParams), as Linux keeps
// user_requested_min/max and re-sends them from pc_adjust_requested_freq. Where Linux answers a value outside RPn..RP0
// with EINVAL, the knob takes it clamped to RPn..RP0 (xeSlpcKnobValue; 0 = the default: 1200 MHz floor, RP0
// ceiling); a negative value is EINVAL. Linux sends min > max as asked ("min becomes a fixed request"); so does this.
// With the lease: a lease still never goes above the ceiling (lowering slpc_max below a running lease lowers the
// minimum the GuC has at once) and never lowers the floor (raising slpc_min above a lease's floor raises the minimum);
// only who may write differs: slpc_boost any user for 10 s, slpc_min/max root until changed.
#pragma once
#include <stdint.h>

static constexpr uint64_t kXeBoostLeaseNs = 10000000000ull;      // 10 s
static constexpr uint64_t kXeBoostRateWindowNs = 1000000000ull;  // 1 s
static constexpr uint32_t kXeBoostRateMax = 10;                  // writes per window
static constexpr uint64_t kXeBoostRetryNs = 100000000ull;        // a send the GT was not ready for: again in 100 ms
static constexpr uint32_t kXeSlpcDefaultMinMhz = 1200;           // BMG_MIN_FREQ (primary GT, every BMG), slpcParams' default

// The GT's frequency limits (from RP_STATE_CAP, MHz) and the administrator's knobs as the sysctls hold them.
struct XeSlpcBounds {
	uint32_t rpn, rp0;
	int userMin;   // debug.intelxe.slpc_min (<= 0: the default floor)
	int userMax;   // debug.intelxe.slpc_max (<= 0: RP0)
};

// slpcParams' ceiling: slpc_max or RP0, within RPn..RP0.
static inline uint32_t xeSlpcCeiling(const XeSlpcBounds &b) {
	uint32_t max = b.userMax > 0 ? (uint32_t)b.userMax : b.rp0;
	if (max > b.rp0) max = b.rp0;
	if (max < b.rpn) max = b.rpn;
	return max;
}

// slpcParams' floor without a lease: slpc_min or 1200, within RPn..RP0.
static inline uint32_t xeSlpcUserFloor(const XeSlpcBounds &b) {
	uint32_t min = b.userMin > 0 ? (uint32_t)b.userMin : kXeSlpcDefaultMinMhz;
	if (min < b.rpn) min = b.rpn;
	if (min > b.rp0) min = b.rp0;
	return min;
}

// A requested floor clamped to [RPn, the ceiling].
static inline uint32_t xeBoostClamp(uint32_t mhz, const XeSlpcBounds &b) {
	const uint32_t ceil = xeSlpcCeiling(b);
	if (mhz > ceil) mhz = ceil;
	if (mhz < b.rpn) mhz = b.rpn;
	return mhz;
}

// dispboost (docs/design/DESIGN-display-boost.md): the kernel's own short lease on the same floor, taken when a frame's GPU
// work was not done at the vblank it was due (NMXAccel's present worker tells IntelXe, "intelxeDispBoost"), the
// counterpart of i915's intel_display_rps_boost_after_vblank -> intel_rps_boost -> slpc_boost_work (min = boost_freq,
// RP0 by default). Rules:
//  - a miss while a display lease runs renews it (until = miss + lease length): it lasts only while misses keep coming;
//  - with no lease, a miss counts towards a streak (misses less than one lease length apart); the lease starts at the
//    streak's misses-th miss (debug.intelxe.disp_boost_misses; 1 = every miss, as i915), so one late frame of an
//    otherwise idle desktop does not lift the clock;
//  - at most kXeDispGrantMax new leases per kXeDispGrantWindowNs (renewals are not counted: they send nothing);
//  - the floor is debug.intelxe.disp_boost_mhz (0 = the ceiling: i915's boost_freq is RP0), clamped to [RPn, the
//    ceiling] like slpc_boost's, so never above slpc_max; it only ever raises the minimum the GuC gets;
//  - nothing while switched off, while the clock is under manual control (freq_manual), with the power-saving SLPC
//    profile (i915 does no waitboost there either), or while the GT cannot take a new minimum; each counted;
//  - system sleep and switching it off end the lease at once.
static constexpr uint32_t kXeDispCeiling = 0xffffffffu;           // disp.mhz meaning "the ceiling" (clamped where used)
static constexpr uint32_t kXeDispGrantMax = 5;                     // new display leases per window
static constexpr uint64_t kXeDispGrantWindowNs = 1000000000ull;    // 1 s

// Why a miss may not boost now (the glue decides; the pure part counts).
enum XeDispGate { kXeDispGateOk, kXeDispGateOff, kXeDispGateManual, kXeDispGatePowerSaving, kXeDispGateNotReady };
enum XeDispVerdict { kXeDispGranted, kXeDispRenewed, kXeDispStreak, kXeDispRateLimited, kXeDispIgnored,
                     // the adaptive trigger's (xeDispAdaptMiss)
                     kXeDispStepUp, kXeDispHeldOff, kXeDispIneffective, kXeDispIdleLease };

// dispadapt (16 Nov 2026, docs/design/DESIGN-display-boost.md "Adaptive miss trigger"): the miss trigger with an
// effectiveness check, a stepped floor and a sustained lease (debug.intelxe.disp_boost_adapt 1 or 2, 1 the default;
// 0 = misses take the lease above, as before). Its lease (XeDispAdapt) is separate from the one above, which the
// idle-exit trigger keeps using unchanged; the GuC gets the higher of the two. Rules (second version, after the B580
// run of 16 Nov evening: HEVC10 video missed ~4/s singly and the first version never judged it; cab12-web went to RP0
// on stray pairs at 2400):
//  - a lease starts as before (the streak; at most kXeDispGrantMax new leases a second, shared with the idle exits) at
//    the lowest step, steps[0], unless a hold-off runs. base: the rate of the misses while nothing was boosted, per
//    evalNs (W, 1 s), over up to kXeDispBaseSpan W before it (a ring of the last kXeDispRing such miss times), at least
//    1;
//  - misses in the first kXeDispSettleNs after a step change are frames already running at the old clock: they renew
//    the lease and are not judged;
//  - the epoch: W of boosted time at the current step (from its settle on; a step change starts a new one). A lease that
//    ends at the lowest step and is started again within W carries its epoch on (sparse misses, as in video, end a
//    200 ms lease between them), so every stream of misses reaches a verdict after W boosted;
//  - the verdict when an epoch is full (or as soon as its misses reach thr, when base >= kXeDispStrongBase), at any step
//    (third version, after the B580 run of v2: cab12-web settled at 2000 with its misses halved, not gone):
//      ineffective, misses >= thr (no meaningful drop: more than pct% of base remain; with base below kXeDispStrongBase
//        pct/2 % already, the counts being small; kXeDispMinBase while base is below it): the lease ends, hold-off holdNs << failures up to
//        holdMaxNs (misses in it start nothing; they feed the next base). With base below kXeDispMinBase (not known: the
//        first misses of a burst) the first such verdict is "inconclusive": a hold-off of W that measures the unboosted
//        rate (it ends as soon as kXeDispMeasureMisses misses came: blur misses ~80/s, so ~100 ms; base is then their
//        rate per W), no failure counted. Below the top with at least kXeDispTryTopMisses misses: once per lease
//        straight to the top for one epoch first. The lease after a measuring hold-off resumes at the step it was on;
//      effective, the misses are gone: at most xeDispAdaptClear (kXeDispClearPerS a second, at most half of thr, at
//        least 1): the lease is proven; with base >= kXeDispStrongBase the failures are forgotten;
//      partial, a meaningful drop but misses left: proven, and one step up (at the top: kept); with only a few left
//        (at most twice the cleared count) on the second such epoch in a row;
//    a lone miss (base 1, no other miss under the lease) proves nothing: its lease ends after leaseNs (a stream's lease,
//    from its second miss on, lasts sustainNs after each miss);
//  - fast step up: four judged misses within kXeDispPairNs below the top (a floor far too low: >= ~27 misses/s). Stray
//    misses at a step that is enough (cab12-web at 2400: a pair now and then) do not step up, nor do chance bursts of
//    sparse misses (video at ~3/s: four within 150 ms about once in 40 s);
//  - a proven lease lasts sustainNs after its last miss at the lowest step; above it the lease never ends by itself: after
//    downNs without a pair of misses (kXeDispPairNs) it steps down one step, never before the step's first epoch is full;
//    more than twice the cleared count of misses at the lower step take it straight back up. A step-down undone by the lower step's first two verdicts (or
//    a proven lease started again that soon after it ended) failed: that step's wait doubles (shift[step], at most 8x;
//    one back for each step-down from it that held; shift[0] is the lowest step's end);
//  - no misses for kXeDispQuietNs: the hold-off and its failures are forgotten (a new workload is probed afresh);
//  - misses while the idle-exit lease runs (it holds its own floor) are counted and do nothing else.
static constexpr uint32_t kXeDispMaxSteps = 3;
static constexpr uint64_t kXeDispSettleNs = 20000000ull;        // 20 ms
static constexpr uint64_t kXeDispPairNs = 150000000ull;         // 150 ms
static constexpr uint64_t kXeDispFailNs = 300000000ull;         // 300 ms
static constexpr uint32_t kXeDispMinBase = 3;
static constexpr uint32_t kXeDispStrongBase = 12;
static constexpr uint32_t kXeDispMeasureMisses = 8;
static constexpr uint32_t kXeDispClearPerS = 3;                 // misses a second that count as cleared
static constexpr uint32_t kXeDispBaseSpan = 3;                  // the pre-boost rate over up to 3 W
static constexpr uint32_t kXeDispTryTopMisses = 8;
static constexpr uint64_t kXeDispQuietNs = 5000000000ull;       // 5 s
static constexpr uint32_t kXeDispDownShiftMax = 3;              // the step-down wait at most 8x
static constexpr uint32_t kXeDispHoldFailsMax = 16;
static constexpr uint32_t kXeDispRing = 64;                     // unboosted miss times kept (base saturates at 64 per W)

// The knobs as the glue reads them, for one miss (the timer uses the last miss's).
struct XeDispAdaptCfg {
	uint32_t steps[kXeDispMaxSteps];   // floors, ascending, MHz (kXeDispCeiling = the ceiling; clamped where used)
	uint32_t nSteps;                   // 1..kXeDispMaxSteps
	uint32_t misses;                   // the streak that starts a lease (debug.intelxe.disp_boost_misses, >= 1)
	uint32_t pct;                      // effectiveness threshold, % of base (debug.intelxe.disp_boost_eff_pct)
	uint64_t leaseNs;                  // an unproven lease (debug.intelxe.disp_boost_ms)
	uint64_t sustainNs;                // a proven lease (debug.intelxe.disp_boost_sustain_ms)
	uint64_t evalNs;                   // W: the epoch and the pre-boost window (debug.intelxe.disp_boost_eval_ms)
	uint64_t downNs;                   // quiet time before a step down (debug.intelxe.disp_boost_down_ms)
	uint64_t holdNs, holdMaxNs;        // hold-off (debug.intelxe.disp_boost_hold_ms, _hold_max_ms)
};

struct XeDispAdapt {
	XeDispAdaptCfg cfg;
	// the lease (mhz 0 = none)
	uint32_t mhz, step;
	uint64_t startNs, stepNs;   // the lease's start, the current step's start
	uint64_t untilNs;           // the end at the lowest step (unless a miss renews it)
	uint64_t downAtNs;          // the step-down above the lowest step
	uint64_t epochAcc;          // boosted time of the epoch in earlier (carried) leases
	uint64_t epochStart;        // where its time in this lease counts from
	uint32_t epochMisses;
	uint64_t lastNs, prevNs, prev2Ns;   // the last three judged misses at this step (0: none)
	uint32_t base;
	uint32_t leaseMisses;       // misses under this lease (judged or settling): with base 1, a verdict needs one
	bool proven, triedTop;
	bool nearUp;                // the last epoch at this step was partial with few misses left: a second one steps up
	uint32_t shift[kXeDispMaxSteps];   // the step-down wait from each step (shift[0]: the end at the lowest), as a shift
	bool downOpen;              // a step-down whose outcome is not known yet
	uint32_t downFrom;          // the step it left
	uint64_t downNs;            // when it happened
	// between leases (a carry)
	uint64_t endNs;             // the last lease's end (0: none to carry)
	bool endProven, endTriedTop;
	uint32_t endShift[kXeDispMaxSteps], endBase, endEpochMisses;
	uint64_t endEpochNs;
	uint64_t lastStopNs;        // when the last adaptive lease ended (the pre-boost window starts no earlier, from W on)
	uint64_t holdUntilNs;
	uint32_t holdFails;
	bool measured;              // there was an inconclusive verdict: the next one counts (until quiet or a strong effective)
	bool measuring;             // the hold-off running measures the unboosted rate (it ends at kXeDispMeasureMisses misses)
	uint32_t resumeStep;        // the step the lease was on when the measuring hold-off began
	uint64_t holdStartNs;
	uint64_t lastMissNs;        // any miss (the quiet reset)
	uint32_t streak;
	uint64_t streakNs;
	uint64_t ring[kXeDispRing];
	uint32_t ringPos;
	// counters (debug.intelxe.disp_boost_stats: a_* and the decisions)
	uint64_t grants, renewals, settling, carried, stepUps, stepDowns, downFails;
	uint64_t effective, partial, ineffective, inconclusive, tops;   // verdicts (one per full epoch)
	uint64_t held, idleMisses, expiries, sleepEnds, knobEnds, quietResets;
	uint64_t holdTotalNs;       // hold-off time started (the sum)
	uint64_t stepTimeNs[kXeDispMaxSteps];   // time at each step, the running one's part not included
};

struct XeDispLease {
	uint32_t mhz;          // the floor asked while the lease runs (0 = no lease; kXeDispCeiling = the ceiling)
	uint64_t untilNs;      // when it ends unless a miss renews it
	uint64_t startNs;      // when it began (the time boosted is counted when it ends)
	uint32_t streak;       // misses towards a new lease, each less than a lease length after the one before
	uint64_t lastMissNs;
	uint64_t windowNs;     // the grant rate limit's current window
	uint32_t windowGrants;
	// counters (debug.intelxe.disp_boost_stats)
	uint64_t misses;       // misses taken (whatever came of them)
	uint64_t grants, renewals, streakMisses, rateLimited, off, manual, powerSaving, notReady;
	uint64_t expiries, sleepEnds, knobEnds;
	uint64_t boostedNs;    // time with a display lease, the running one not included
	XeDispAdapt a;         // dispadapt: the adaptive miss trigger's lease and state
};

struct XeSlpcBoost {
	uint32_t askedMhz;     // the active lease's request as written (0 = no lease); clamped where it is used
	uint64_t untilNs;      // when it ends
	uint32_t sentMhz;      // the minimum the GuC was last given (slpcParams or the lease); 0 = unknown, nothing to restore
	uint32_t sentMaxMhz;   // the maximum the GuC was last given (slpcParams or a slpc_max write); 0 = unknown
	uint64_t windowNs;     // the rate limit's current window
	uint32_t windowWrites;
	// counters (debug.intelxe.stats "slpc boost")
	uint32_t grants, renewals, releases, expiries, sleepEnds, rateLimited, notReady, clamped, sends;
	uint32_t rangeWrites, maxSends;   // slpc_min/slpc_max writes, MAX sends they made
	XeDispLease disp;      // dispboost: the display lease (its own counters)
};

enum XeBoostVerdict { kXeBoostGranted, kXeBoostRenewed, kXeBoostReleased, kXeBoostNoLease, kXeBoostRateLimited, kXeBoostNotReady };

static inline bool xeBoostActive(const XeSlpcBoost &s, uint64_t now) { return s.askedMhz && now < s.untilNs; }

// The lease's floor now (0 = none), clamped to the current bounds (slpc_max may have changed since the write).
static inline uint32_t xeBoostFloor(const XeSlpcBoost &s, const XeSlpcBounds &b, uint64_t now) {
	return xeBoostActive(s, now) ? xeBoostClamp(s.askedMhz, b) : 0;
}

static inline bool xeDispActive(const XeDispLease &d, uint64_t now) { return d.mhz && now < d.untilNs; }

// The display lease's floor now (0 = none), clamped to the current bounds.
static inline uint32_t xeDispFloor(const XeDispLease &d, const XeSlpcBounds &b, uint64_t now) {
	return xeDispActive(d, now) ? xeBoostClamp(d.mhz, b) : 0;
}

// dispadapt: the adaptive lease runs (above the lowest step it ends only by stepping down; the timer does that).
static inline bool xeDispAdaptActive(const XeDispAdapt &a, uint64_t now) {
	return a.mhz && (a.step > 0 || now < a.untilNs);
}
static inline uint32_t xeDispAdaptFloor(const XeDispAdapt &a, const XeSlpcBounds &b, uint64_t now) {
	return xeDispAdaptActive(a, now) ? xeBoostClamp(a.mhz, b) : 0;
}

// The minimum the GuC should have now: the administrator's floor, raised to the leases' (slpc_boost's, the display's:
// the idle-exit / plain miss lease and the adaptive one).
static inline uint32_t xeBoostEffectiveMin(const XeSlpcBoost &s, const XeSlpcBounds &b, uint64_t now) {
	const uint32_t user = xeSlpcUserFloor(b), lease = xeBoostFloor(s, b, now), disp = xeDispFloor(s.disp, b, now),
		adapt = xeDispAdaptFloor(s.disp.a, b, now);
	uint32_t m = lease > user ? lease : user;
	if (disp > m) m = disp;
	return adapt > m ? adapt : m;
}

// ms left on the lease (0 = none).
static inline uint64_t xeBoostLeftMs(const XeSlpcBoost &s, uint64_t now) {
	return xeBoostActive(s, now) ? (s.untilNs - now + 999999) / 1000000 : 0;
}

// A write of mhz (0 = release) at now. ready: the GT can take a new minimum (up, not suspended, not in reset, SLPC running).
// A release (0) is taken before the rate limit and does not count against it: it can only lower the clock back to the
// administrator's floor, and a client that hit EBUSY must still be able to end its lease (night of 13 Nov: eleven writes
// in a second, then the release was refused and the lease ran its 10 s).
static inline XeBoostVerdict xeBoostWrite(XeSlpcBoost &s, uint64_t now, uint32_t mhz, const XeSlpcBounds &b, bool ready) {
	const bool active = xeBoostActive(s, now);
	if (!mhz) {
		if (!active) {
			s.askedMhz = 0;
			return kXeBoostNoLease;
		}
		s.askedMhz = 0;
		s.untilNs = 0;
		s.releases++;
		return kXeBoostReleased;
	}
	if (!s.windowNs || now - s.windowNs >= kXeBoostRateWindowNs || now < s.windowNs) {
		s.windowNs = now ? now : 1;
		s.windowWrites = 0;
	}
	if (s.windowWrites >= kXeBoostRateMax) {
		s.rateLimited++;
		return kXeBoostRateLimited;
	}
	s.windowWrites++;
	if (!ready) {
		s.notReady++;
		return kXeBoostNotReady;
	}
	if (xeBoostClamp(mhz, b) != mhz) s.clamped++;
	s.askedMhz = mhz;
	s.untilNs = now + kXeBoostLeaseNs;
	if (active) s.renewals++;
	else s.grants++;
	return active ? kXeBoostRenewed : kXeBoostGranted;
}

// Ends the display lease at now (or at its own end, if that came first), adding its time to boostedNs. False: none ran.
static inline bool xeDispEnd(XeDispLease &d, uint64_t now) {
	if (!d.mhz) return false;
	const uint64_t end = now < d.untilNs ? now : d.untilNs;
	if (end > d.startNs) d.boostedNs += end - d.startNs;
	d.mhz = 0;
	d.untilNs = 0;
	d.streak = 0;
	return true;
}

// The time boosted so far, the running lease's part included.
static inline uint64_t xeDispBoostedNs(const XeDispLease &d, uint64_t now) {
	if (!d.mhz) return d.boostedNs;
	const uint64_t end = now < d.untilNs ? now : d.untilNs;
	return d.boostedNs + (end > d.startNs ? end - d.startNs : 0);
}

// ─── dispadapt: the adaptive lease (rules above XeDispAdaptCfg) ───────────────────────────────────────────────────────
static inline void xeDispRingAdd(XeDispAdapt &a, uint64_t now) {
	a.ring[a.ringPos % kXeDispRing] = now;
	a.ringPos = (a.ringPos + 1) % kXeDispRing;
}
// Unboosted misses in [from, to].
static inline uint32_t xeDispRingCount(const XeDispAdapt &a, uint64_t from, uint64_t to) {
	uint32_t n = 0;
	for (uint32_t i = 0; i < kXeDispRing; i++)
		if (a.ring[i] && a.ring[i] >= from && a.ring[i] <= to) n++;
	return n;
}
// The pre-boost base at now, per W: the unboosted misses' rate over up to kXeDispBaseSpan W before it (the time since
// the last adaptive lease ended, at least W: one W of a sparse stream, video at ~4/s, is too noisy); when the ring is
// full of them (blur at ~80/s), their rate over the span the ring holds.
static inline uint32_t xeDispAdaptBaseNow(const XeDispAdapt &a, uint64_t now, uint64_t W) {
	uint64_t span = kXeDispBaseSpan * W;
	if (a.lastStopNs && now > a.lastStopNs && now - a.lastStopNs < span) span = now - a.lastStopNs;
	if (span < W) span = W;
	const uint64_t from = now > span ? now - span : 0;
	uint32_t n = 0;
	uint64_t oldest = now;
	for (uint32_t i = 0; i < kXeDispRing; i++)
		if (a.ring[i] && a.ring[i] >= from && a.ring[i] <= now) {
			n++;
			if (a.ring[i] < oldest) oldest = a.ring[i];
		}
	uint64_t b = ((uint64_t)n * W + span / 2) / span;
	if (n >= kXeDispRing && now > oldest) b = (uint64_t)n * W / (now - oldest);
	if (!b && n) b = 1;
	return b > 0xffffu ? 0xffffu : b ? (uint32_t)b : 1;
}
// Misses in a full epoch that make the boost ineffective (no meaningful drop): more than pct% of base. With a small base
// (below kXeDispStrongBase: few, noisy counts; video at ~4/s) the drop must be twice as clear: pct/2 % of base already
// is ineffective. At least 2; kXeDispMinBase while base is not known (below it), so that a stray pair in a lease begun
// on the first miss of a burst does not end it.
static inline uint32_t xeDispAdaptThr(const XeDispAdapt &a) {
	if (a.base < kXeDispMinBase) return kXeDispMinBase;
	const uint32_t t = a.base >= kXeDispStrongBase ? a.cfg.pct * a.base / 100 + 1 : (a.cfg.pct * a.base + 199) / 200;
	return t < 2 ? 2 : t;
}
// Misses in a full epoch that count as cleared (effective): near zero, at most kXeDispClearPerS a second and half of
// thr (thr - 1 while base is not known), at least 1.
static inline uint32_t xeDispAdaptClear(const XeDispAdapt &a) {
	const uint64_t abs = (uint64_t)kXeDispClearPerS * a.cfg.evalNs / 1000000000ull;
	const uint32_t thr = xeDispAdaptThr(a);
	uint64_t c = a.base < kXeDispMinBase ? thr - 1 : thr / 2;
	if (c > abs) c = abs;
	return c < 1 ? 1 : (uint32_t)c;
}
// The lease's length at the lowest step: leaseNs for a lone miss, sustainNs once a second miss came (a stream: its
// misses must fall under the lease to be judged), sustainNs times the back-off once proven.
static inline uint64_t xeDispAdaptLen(const XeDispAdapt &a) {
	return a.proven ? a.cfg.sustainNs << a.shift[0] : a.leaseMisses ? a.cfg.sustainNs : a.cfg.leaseNs;
}
// Where the running lease's time stops counting by now: its end at the lowest step, else now.
static inline uint64_t xeDispAdaptUpTo(const XeDispAdapt &a, uint64_t now) {
	if (a.step == 0 && a.untilNs < now) return a.untilNs;
	if (a.step > 0 && a.downAtNs < now) return a.downAtNs;
	return now;
}
// The epoch's boosted time so far.
static inline uint64_t xeDispAdaptEpochNs(const XeDispAdapt &a, uint64_t now) {
	if (!a.mhz) return a.epochAcc;
	const uint64_t end = xeDispAdaptUpTo(a, now);
	return a.epochAcc + (end > a.epochStart ? end - a.epochStart : 0);
}
// When the epoch will be full (0: no lease).
static inline uint64_t xeDispAdaptEpochEnd(const XeDispAdapt &a) {
	if (!a.mhz) return 0;
	return a.epochStart + (a.epochAcc < a.cfg.evalNs ? a.cfg.evalNs - a.epochAcc : 0);
}
static inline void xeDispAdaptEpochReset(XeDispAdapt &a, uint64_t from) {
	a.epochAcc = 0;
	a.epochStart = from;
	a.epochMisses = 0;
}

// Time at step i so far, the running lease's part included.
static inline uint64_t xeDispAdaptStepNs(const XeDispAdapt &a, uint32_t i, uint64_t now) {
	uint64_t t = i < kXeDispMaxSteps ? a.stepTimeNs[i] : 0;
	if (a.mhz && i == a.step) {
		const uint64_t end = xeDispAdaptUpTo(a, now);
		if (end > a.stepNs) t += end - a.stepNs;
	}
	return t;
}
static inline uint64_t xeDispAdaptBoostedNs(const XeDispAdapt &a, uint64_t now) {
	uint64_t t = 0;
	for (uint32_t i = 0; i < kXeDispMaxSteps; i++) t += xeDispAdaptStepNs(a, i, now);
	return t;
}

// The lease ends at end (its step's time counted to then); what a lease started again soon after needs is kept.
static inline bool xeDispAdaptStop(XeDispAdapt &a, uint64_t end) {
	if (!a.mhz) return false;
	if (end > a.stepNs && a.step < kXeDispMaxSteps) a.stepTimeNs[a.step] += end - a.stepNs;
	a.endEpochNs = a.epochAcc + (end > a.epochStart ? end - a.epochStart : 0);
	a.endEpochMisses = a.epochMisses;
	a.endNs = end ? end : 1;
	a.lastStopNs = a.endNs;
	a.endProven = a.proven;
	a.endTriedTop = a.triedTop;
	for (uint32_t i = 0; i < kXeDispMaxSteps; i++) a.endShift[i] = a.shift[i];
	a.endBase = a.base;
	a.mhz = 0;
	a.step = 0;
	a.untilNs = a.downAtNs = 0;
	a.downOpen = false;
	a.streak = 0;
	xeDispAdaptEpochReset(a, 0);
	return true;
}

// Moves to step at time at: a new settle time and epoch; the step-down (above the lowest) or the end (at it) from then.
static inline void xeDispAdaptSetStep(XeDispAdapt &a, uint32_t step, uint64_t at) {
	if (step >= a.cfg.nSteps) step = a.cfg.nSteps ? a.cfg.nSteps - 1 : 0;
	if (at > a.stepNs && a.step < kXeDispMaxSteps) a.stepTimeNs[a.step] += at - a.stepNs;
	a.step = step;
	a.mhz = a.cfg.steps[step] ? a.cfg.steps[step] : kXeDispCeiling;
	a.stepNs = at;
	a.lastNs = a.prevNs = a.prev2Ns = 0;
	a.nearUp = false;
	uint64_t wait = a.cfg.downNs << a.shift[step];
	if (wait < kXeDispSettleNs + a.cfg.evalNs) wait = kXeDispSettleNs + a.cfg.evalNs;   // not before its first verdict
	a.downAtNs = at + wait;
	a.untilNs = at + xeDispAdaptLen(a);
	xeDispAdaptEpochReset(a, at + kXeDispSettleNs);
}
// One step (or more) up at at: a step-down just before that is undone failed.
static inline void xeDispAdaptUp(XeDispAdapt &a, uint32_t step, uint64_t at) {
	if (a.downOpen) {
		uint32_t &sh = a.shift[a.downFrom < kXeDispMaxSteps ? a.downFrom : 0];
		// back up within the step's first two verdicts after it: the step-down failed, wait longer next time
		if (step >= a.downFrom && at - a.downNs <= kXeDispSettleNs + 2 * a.cfg.evalNs + kXeDispFailNs) {
			if (sh < kXeDispDownShiftMax) sh++;
			a.downFails++;
		} else if (sh) {
			sh--;
		}
		a.downOpen = false;
	}
	xeDispAdaptSetStep(a, step, at);
	a.stepUps++;
}

enum XeDispJudge { kXeDispJudgeNone, kXeDispJudgeKept, kXeDispJudgeStepped, kXeDispJudgeEnded };
// The verdict on a full epoch, at now (rules above XeDispAdaptCfg); early: before it is full, when its misses already
// reach thr against a well-known base (they only grow).
static inline XeDispJudge xeDispAdaptJudge(XeDispAdapt &a, uint64_t now, bool early = false) {
	if (!a.mhz) return kXeDispJudgeNone;
	const uint32_t m = a.epochMisses;
	if (xeDispAdaptEpochNs(a, now) < a.cfg.evalNs && !(early && a.base >= kXeDispStrongBase && m >= xeDispAdaptThr(a)))
		return kXeDispJudgeNone;
	const bool top = a.step + 1 >= a.cfg.nSteps;
	const bool cleared = m <= xeDispAdaptClear(a);
	const bool evidence = a.base > 1 || a.leaseMisses;
	if (m >= xeDispAdaptThr(a)) {   // ineffective: no meaningful drop
		if (!top && !a.triedTop && m >= kXeDispTryTopMisses) {   // much missed below the top: try the top once first
			a.triedTop = true;
			a.tops++;
			xeDispAdaptUp(a, a.cfg.nSteps - 1, now);
			return kXeDispJudgeStepped;
		}
		uint64_t hold;
		if (a.base < kXeDispMinBase && !a.measured) {   // the pre-boost rate unknown: measure it
			a.inconclusive++;
			a.measured = true;
			a.measuring = true;
			a.resumeStep = a.step;
			hold = a.cfg.evalNs;
		} else {
			a.ineffective++;   // measured stays: one inconclusive verdict per burst (until quiet or a strong effective one)
			a.measuring = false;
			const uint32_t f = a.holdFails < kXeDispHoldFailsMax ? a.holdFails : kXeDispHoldFailsMax;
			hold = a.cfg.holdNs << f;
			if (hold > a.cfg.holdMaxNs || hold < a.cfg.holdNs) hold = a.cfg.holdMaxNs;
			if (a.holdFails < kXeDispHoldFailsMax) a.holdFails++;
		}
		a.holdUntilNs = now + hold;
		a.holdStartNs = now;
		a.holdTotalNs += hold;
		xeDispAdaptStop(a, now);
		a.endNs = 0;   // a verdict is not carried
		return kXeDispJudgeEnded;
	}
	if (evidence) {
		if (!a.proven) {
			a.proven = true;
			if (!a.step) {   // the lease at the lowest step now lasts sustainNs after its last event
				const uint64_t from = a.lastNs > a.stepNs ? a.lastNs : a.stepNs;
				if (from + xeDispAdaptLen(a) > a.untilNs) a.untilNs = from + xeDispAdaptLen(a);
			}
		}
		if (cleared) {   // effective: the misses are (nearly) gone at this step
			a.nearUp = false;
			a.effective++;
			if (a.base >= kXeDispStrongBase) {
				a.holdFails = 0;
				a.measured = false;
			}
		} else {
			a.partial++;
			// fewer misses, not gone: one step up; with only a few left (<= 2x cleared: a stray burst at a step that is
			// enough) only on the second such epoch in a row
			if (!top && (m > 2 * xeDispAdaptClear(a) || a.nearUp)) {
				xeDispAdaptUp(a, a.step + 1, now);
				return kXeDispJudgeStepped;
			}
			a.nearUp = true;
		}
	}
	xeDispAdaptEpochReset(a, now);
	return kXeDispJudgeKept;
}

// The timer's part, in time order: full epochs, step-downs that are due, the end at the lowest step. True when the
// floor changed.
static inline bool xeDispAdaptTick(XeDispAdapt &a, uint64_t now) {
	bool changed = false;
	for (int i = 0; i < 64 && a.mhz; i++) {
		const uint64_t ep = xeDispAdaptEpochEnd(a), lim = a.step ? a.downAtNs : a.untilNs;
		if (ep <= now && ep <= lim) {   // the epoch filled before the lease stepped down or ended
			const XeDispJudge j = xeDispAdaptJudge(a, ep);
			if (j == kXeDispJudgeStepped || j == kXeDispJudgeEnded) changed = true;
			continue;
		}
		if (lim > now) break;
		if (a.step) {
			const uint64_t at = a.downAtNs;
			if (a.downOpen && a.shift[a.downFrom]) a.shift[a.downFrom]--;   // the step-down before this one held
			a.downOpen = true;
			a.downFrom = a.step;
			a.downNs = at;
			xeDispAdaptSetStep(a, a.step - 1, at);
			a.stepDowns++;
		} else {
			xeDispAdaptStop(a, a.untilNs);
			a.expiries++;
		}
		changed = true;
	}
	return changed;
}

// The timer: a lease past its end is over. True when one ended now (slpc_boost's or the display's) or the adaptive
// lease stepped down.
static inline bool xeBoostExpire(XeSlpcBoost &s, uint64_t now) {
	bool ended = xeDispAdaptTick(s.disp.a, now);
	if (s.disp.mhz && now >= s.disp.untilNs) {
		xeDispEnd(s.disp, now);
		s.disp.expiries++;
		ended = true;
	}
	if (!s.askedMhz || now < s.untilNs) return ended;
	s.askedMhz = 0;
	s.untilNs = 0;
	s.expiries++;
	return true;
}

// System sleep: the leases end, and the GuC forgets what it was given (the resume's slpcParams sends the administrator's
// floor and sets sentMhz again). now: for the display lease's time boosted (0: counted to its end).
static inline void xeBoostSleep(XeSlpcBoost &s, uint64_t now = 0) {
	if (s.askedMhz) s.sleepEnds++;
	s.askedMhz = 0;
	s.untilNs = 0;
	if (xeDispEnd(s.disp, now ? now : s.disp.untilNs)) s.disp.sleepEnds++;
	s.disp.streak = 0;
	XeDispAdapt &a = s.disp.a;
	if (a.mhz && xeDispAdaptStop(a, now ? now : a.step ? a.downAtNs : a.untilNs)) a.sleepEnds++;
	a.endNs = 0;   // after the wake a new lease is a fresh one
	s.sentMhz = 0;
	s.sentMaxMhz = 0;
}

// A missed vblank at now (dispboost). leaseNs: the lease length (debug.intelxe.disp_boost_ms); misses: the streak that
// starts a lease (>= 1); mhz: the floor to ask (0 = the ceiling). The glue then sends what is owed (xeBoostToSend).
static inline XeDispVerdict xeDispMiss(XeDispLease &d, uint64_t now, uint64_t leaseNs, uint32_t misses, uint32_t mhz,
                                       XeDispGate gate) {
	d.misses++;
	switch (gate) {
	case kXeDispGateOk: break;
	case kXeDispGateOff: d.off++; return kXeDispIgnored;
	case kXeDispGateManual: d.manual++; return kXeDispIgnored;
	case kXeDispGatePowerSaving: d.powerSaving++; return kXeDispIgnored;
	case kXeDispGateNotReady: d.notReady++; return kXeDispIgnored;
	}
	if (!misses) misses = 1;
	if (xeDispActive(d, now)) {   // still late with the floor raised: keep it while the misses go on
		if (now + leaseNs > d.untilNs) d.untilNs = now + leaseNs;   // never shortens a longer (idle-exit) lease
		d.lastMissNs = now;
		d.renewals++;
		return kXeDispRenewed;
	}
	if (d.mhz && xeDispEnd(d, now)) d.expiries++;   // ended, the timer not run yet: its time counted to its end
	if (d.streak && d.lastMissNs && now >= d.lastMissNs && now - d.lastMissNs < leaseNs) d.streak++;
	else d.streak = 1;
	d.lastMissNs = now;
	if (d.streak < misses) {
		d.streakMisses++;
		return kXeDispStreak;
	}
	if (!d.windowNs || now < d.windowNs || now - d.windowNs >= kXeDispGrantWindowNs) {
		d.windowNs = now ? now : 1;
		d.windowGrants = 0;
	}
	if (d.windowGrants >= kXeDispGrantMax) {
		d.rateLimited++;
		return kXeDispRateLimited;   // the streak stays: the next miss past the window starts the lease
	}
	d.windowGrants++;
	d.mhz = mhz ? mhz : kXeDispCeiling;
	d.startNs = now;
	d.untilNs = now + leaseNs;
	d.streak = 0;
	d.grants++;
	return kXeDispGranted;
}

// debug.intelxe.disp_boost written 0: the leases end now. True when one ran.
static inline bool xeDispSwitchOff(XeDispLease &d, uint64_t now) {
	d.streak = 0;
	bool any = false;
	if (d.a.mhz && xeDispAdaptStop(d.a, now)) {
		d.a.knobEnds++;
		d.a.endNs = 0;
		any = true;
	}
	if (!xeDispEnd(d, now)) return any;
	d.knobEnds++;
	return true;
}
// The adaptive trigger switched off (disp_boost_adapt 0 or disp_boost_misses 0): its lease ends now, its hold-off is
// forgotten. True when a lease ran.
static inline bool xeDispAdaptOff(XeDispLease &d, uint64_t now) {
	XeDispAdapt &a = d.a;
	const bool ran = a.mhz && xeDispAdaptStop(a, now);
	if (ran) a.knobEnds++;
	a.endNs = 0;
	a.holdUntilNs = 0;
	a.holdFails = 0;
	a.measured = a.measuring = false;
	a.streak = 0;
	return ran;
}

// dispadapt: a missed vblank at now with the adaptive trigger on (debug.intelxe.disp_boost_adapt). The glue has run
// xeBoostExpire first; then it sends what is owed (xeBoostToSend).
static inline XeDispVerdict xeDispAdaptMiss(XeDispLease &d, uint64_t now, const XeDispAdaptCfg &cfg, XeDispGate gate) {
	d.misses++;
	switch (gate) {
	case kXeDispGateOk: break;
	case kXeDispGateOff: d.off++; return kXeDispIgnored;
	case kXeDispGateManual: d.manual++; return kXeDispIgnored;
	case kXeDispGatePowerSaving: d.powerSaving++; return kXeDispIgnored;
	case kXeDispGateNotReady: d.notReady++; return kXeDispIgnored;
	}
	XeDispAdapt &a = d.a;
	a.cfg = cfg;
	if (!a.cfg.nSteps) a.cfg.nSteps = 1;
	if (a.cfg.nSteps > kXeDispMaxSteps) a.cfg.nSteps = kXeDispMaxSteps;
	if (!a.cfg.misses) a.cfg.misses = 1;
	if (!a.cfg.evalNs) a.cfg.evalNs = 1;
	const uint64_t W = a.cfg.evalNs;
	if (a.lastMissNs && now >= a.lastMissNs && now - a.lastMissNs >= kXeDispQuietNs) {   // quiet: forget the history
		if (a.holdFails || a.holdUntilNs > now || a.measured) a.quietResets++;
		a.holdFails = 0;
		a.holdUntilNs = 0;
		a.measured = a.measuring = false;
		a.endNs = 0;
	}
	a.lastMissNs = now;
	if (a.mhz) xeDispAdaptTick(a, now);   // the timer late: what it owed first
	if (xeDispActive(d, now)) {   // the idle-exit lease holds its own floor: nothing to judge or start
		a.idleMisses++;
		return kXeDispIdleLease;
	}
	if (a.mhz && a.step >= a.cfg.nSteps) xeDispAdaptSetStep(a, a.cfg.nSteps - 1, now);   // fewer steps since (a knob)
	if (a.mhz && xeDispAdaptJudge(a, now) == kXeDispJudgeEnded) {   // a full epoch: its verdict before this miss
		xeDispRingAdd(a, now);
		a.held++;
		return kXeDispIneffective;
	}
	if (!a.mhz) {
		xeDispRingAdd(a, now);
		if (now < a.holdUntilNs && a.measuring && xeDispRingCount(a, a.holdStartNs, now) >= kXeDispMeasureMisses)
			a.holdUntilNs = now;   // a measuring hold-off with enough misses: the rate is known, no need to wait
		if (now < a.holdUntilNs) {
			a.held++;
			return kXeDispHeldOff;
		}
		if (a.streak && now >= a.streakNs && now - a.streakNs < a.cfg.leaseNs) a.streak++;
		else a.streak = 1;
		a.streakNs = now;
		if (a.streak < a.cfg.misses) {
			d.streakMisses++;
			return kXeDispStreak;
		}
		if (!d.windowNs || now < d.windowNs || now - d.windowNs >= kXeDispGrantWindowNs) {
			d.windowNs = now ? now : 1;
			d.windowGrants = 0;
		}
		if (d.windowGrants >= kXeDispGrantMax) {
			d.rateLimited++;
			return kXeDispRateLimited;
		}
		d.windowGrants++;
		const bool soon = a.endNs && now >= a.endNs && now - a.endNs < W;
		if (soon) {   // the misses came back: the same stream, its epoch goes on
			a.base = a.endBase;
			a.proven = a.endProven;
			a.triedTop = a.endTriedTop;
			for (uint32_t i = 0; i < kXeDispMaxSteps; i++) a.shift[i] = a.endShift[i];
			if (a.endProven && now - a.endNs < kXeDispFailNs) {   // a proven lease ended too early
				if (a.shift[0] < kXeDispDownShiftMax) a.shift[0]++;
				a.downFails++;
			}
			a.carried++;
		} else if (a.measuring && now > a.holdStartNs) {   // after a measuring hold-off: its rate, per W
			const uint64_t n = xeDispRingCount(a, a.holdStartNs, now), span = now - a.holdStartNs;
			uint64_t r = span < W ? n * W / span : n;
			if (r < n) r = n;
			a.base = r > 0xffffu ? 0xffffu : r ? (uint32_t)r : 1;
			a.proven = false;
			a.triedTop = false;
			for (uint32_t i = 0; i < kXeDispMaxSteps; i++) a.shift[i] = 0;
		} else {
			a.base = xeDispAdaptBaseNow(a, now, W);
			a.proven = false;
			a.triedTop = false;
			const bool recent = a.endNs && now >= a.endNs && now - a.endNs < kXeDispQuietNs;
			for (uint32_t i = 0; i < kXeDispMaxSteps; i++) a.shift[i] = recent && a.endShift[i] ? a.endShift[i] - 1 : 0;
		}
		const uint32_t resume = a.measuring && !soon ? a.resumeStep : 0;
		a.measuring = false;
		const uint64_t carryNs = soon ? a.endEpochNs : 0;
		const uint32_t carryMisses = soon ? a.endEpochMisses : 0;
		a.endNs = 0;
		a.downOpen = false;
		a.streak = 0;
		a.leaseMisses = soon ? 1 : 0;   // a stream, not a lone miss
		a.startNs = a.stepNs = now;
		a.step = 0;
		xeDispAdaptSetStep(a, 0, now);
		if (resume && resume < a.cfg.nSteps) xeDispAdaptSetStep(a, resume, now);   // after measuring: where it was
		a.epochAcc = carryNs;
		a.epochMisses = carryMisses;
		a.grants++;
		return kXeDispGranted;
	}
	// a lease runs
	a.mhz = a.cfg.steps[a.step] ? a.cfg.steps[a.step] : kXeDispCeiling;
	a.leaseMisses++;
	if (now < a.stepNs + kXeDispSettleNs) {   // a frame already running at the old clock: not judged
		a.settling++;
		if (now + xeDispAdaptLen(a) > a.untilNs) a.untilNs = now + xeDispAdaptLen(a);
		return kXeDispRenewed;
	}
	a.epochMisses++;
	if (a.step + 1 < a.cfg.nSteps && a.prev2Ns && now - a.prev2Ns < kXeDispPairNs) {   // four in 150 ms: far too low
		xeDispAdaptUp(a, a.step + 1, now);
		a.renewals++;
		return kXeDispStepUp;
	}
	if (a.downOpen && a.downFrom == a.step + 1 && a.epochMisses > 2 * xeDispAdaptClear(a)) {   // the step-down did not hold
		xeDispAdaptUp(a, a.step + 1, now);
		a.renewals++;
		return kXeDispStepUp;
	}
	const XeDispJudge j = xeDispAdaptJudge(a, now, true);   // early: misses already at thr against a known base
	if (j == kXeDispJudgeEnded) return kXeDispIneffective;
	if (j == kXeDispJudgeStepped) return kXeDispStepUp;
	if (a.step && a.lastNs && now - a.lastNs < kXeDispPairNs) a.downAtNs = now + (a.cfg.downNs << a.shift[a.step]);   // a pair
	a.prev2Ns = a.prevNs;
	a.prevNs = a.lastNs;
	a.lastNs = now;
	if (now + xeDispAdaptLen(a) > a.untilNs) a.untilNs = now + xeDispAdaptLen(a);
	a.renewals++;
	return kXeDispRenewed;
}

// What to send now: the effective minimum when it differs from what the GuC has (0: nothing). Nothing while sentMhz is
// unknown (before SLPC started, during sleep): slpcParams sends the whole set then.
static inline uint32_t xeBoostToSend(const XeSlpcBoost &s, const XeSlpcBounds &b, uint64_t now) {
	if (!s.sentMhz) return 0;
	const uint32_t want = xeBoostEffectiveMin(s, b, now);
	return want != s.sentMhz ? want : 0;
}

// When the timer should run next (0 = not needed): the end of the lease that ends first, or soon when a send is still
// owed.
static inline uint64_t xeBoostNextNs(const XeSlpcBoost &s, const XeSlpcBounds &b, uint64_t now) {
	if (xeBoostToSend(s, b, now)) return now + kXeBoostRetryNs;
	uint64_t next = s.askedMhz ? s.untilNs : 0;
	if (s.disp.mhz && (!next || s.disp.untilNs < next)) next = s.disp.untilNs;
	const XeDispAdapt &a = s.disp.a;
	if (a.mhz) {   // the step-down above the lowest step or the end at it, and the epoch's verdict
		uint64_t t = a.step ? a.downAtNs : a.untilNs;
		const uint64_t ep = xeDispAdaptEpochEnd(a);
		if (ep && ep < t) t = ep;
		if (!next || t < next) next = t;
	}
	return next;
}

// A slpc_min / slpc_max write: false (EINVAL) for a negative value; else what the knob keeps: 0 (the default) as is, a
// value clamped to [RPn, RP0] once the GT's limits are known (rp0 != 0; before SLPC's first start slpcParams clamps).
static inline bool xeSlpcKnobValue(int mhz, uint32_t rpn, uint32_t rp0, int *out) {
	if (mhz < 0) return false;
	uint32_t v = (uint32_t)mhz;
	if (v && rp0) {
		if (v > rp0) v = rp0;
		if (v < rpn) v = rpn;
	}
	*out = (int)v;
	return true;
}

// The ceiling to send after a knob write (0: the GuC has it already, or what it has is not known).
static inline uint32_t xeSlpcMaxToSend(const XeSlpcBoost &s, const XeSlpcBounds &b) {
	if (!s.sentMaxMhz) return 0;
	const uint32_t want = xeSlpcCeiling(b);
	return want != s.sentMaxMhz ? want : 0;
}
