// SPDX-License-Identifier: MIT
// dispboost_test: offline check of the display boost lease (xe_slpcboost.h, XeDispLease; docs/design/DESIGN-display-boost.md).
//   1. the streak: one late frame does not boost; the second within a lease length does; misses far apart never do;
//      disp_boost_misses 1 boosts on the first (i915's rule)
//   2. the floor: the ceiling (RP0, or slpc_max) or disp_boost_mhz clamped to it; never below slpc_min; the higher of the
//      display lease and slpc_boost's; the GuC told once, and back to the administrator's floor at the end
//   3. renewal: misses during the lease move its end; it ends a lease length after the last miss; the time boosted
//   4. rate limit: 5 new leases a second, renewals not counted; a new second takes them again
//   5. gates: off, freq_manual, the power-saving profile, a GT that cannot take it: counted, nothing changes
//   6. sleep and switching off end the lease at once (time counted to then); sleep leaves nothing to send
//   7. slpc_max lowered during a lease: the floor follows it at once
//   8. the timer late: a miss after the lease's end but before its timer ran starts a new streak, the old lease's time
//      counted to its end; xeBoostNextNs names the earlier of the two leases' ends
//  dispadapt (16 Nov 2026, the adaptive miss trigger: xeDispAdaptMiss, debug.intelxe.disp_boost_adapt 1; third version
//  after the B580 runs of v1 and v2):
//   9. the rules one by one: the grant at the lowest step and its base; settle; a lone miss (200 ms, no verdict); four
//      misses within 150 ms step up, pairs and triples do not; the epoch verdicts: ineffective against a known base with
//      hold-offs growing to 30 s, one inconclusive verdict with an unknown base and its measuring hold-off that ends at 8
//      misses; sparse misses carry the epoch across leases; effective only with the misses gone (failures forgotten),
//      partial (one step up; with few left on the second such epoch), the top tried once; the step-down only after the step's first verdict; a proven lease started again at once; mode 2,
//      slpc_max, gates, the rate limit
//  10. switch-off, the adaptive trigger off, sleep: the adaptive lease ends at once, the floor goes back
//  11-15. simulated workloads (1 ms ticks; the GT follows the GuC's minimum 10 ms later; misses per second from the
//      clock, the B580 measurements of 16 Nov at 2560x1440 180 Hz; the timer runs at xeBoostNextNs):
//      11. blur like cab12-web (1200: 80 misses/s, 1800: 45, 2000: 30, 2400 and up: none): ~180 fps, never RP0, the
//          clock never back at 1200; the same with a stray pair at 2400 every 3 s: still never RP0
//      11c. the B580 v2 case: 2000 halves the misses (80 -> 40/s, also -> 20/s), 2400 clears them (0.5/s), Poisson, 5
//          seeds each, and evenly spread 20/s (no fast step-up): partial steps up, settles at 2400, >= 178 fps, RP0 rarely
//      12. heavier blur that needs RP0, lighter blur that 2000 fixes: each held at the step it needs;
//          12b: Poisson misses, 5 seeds: blur with 1.5 stray misses/s at 2400 (at most one short measuring hold-off,
//          RP0 under 10% of the 2400 time) and the measured HEVC10 case (4.1 misses/s unboosted, 2.8 boosted, single
//          misses): verdicts reached, hold-offs growing, under 10% of 180 s boosted
//      13. video at 58 misses/s whatever the clock (14 Nov): under 10% boosted (the plain trigger: all of it)
//      14. idle desktop: no misses, no lease; a stray miss every 2.5 s: one 200 ms lease each, nothing held
//      15. the idle-exit lease: its floor and length as before, misses under it start no adaptive lease, and a hold-off
//          does not stop it
// c++ -std=c++17 -Wall -Wextra -I.. -o dispboost_test dispboost_test.cpp && ./dispboost_test
#include <stdio.h>
#include "xe_slpcboost.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

static constexpr uint64_t s = 1000000000ull, ms = 1000000ull;
static constexpr uint64_t L = 50 * ms;   // debug.intelxe.disp_boost_ms default

// xe_core.cpp boostSync as far as the GuC is concerned: send what is owed.
static uint32_t sync(XeSlpcBoost &b, const XeSlpcBounds &bd, uint64_t now) {
	const uint32_t m = xeBoostToSend(b, bd, now);
	if (m) {
		b.sentMhz = m;
		b.sends++;
	}
	return m;
}
// A booted GT: slpcParams sent the administrator's floor.
static XeSlpcBoost fresh(const XeSlpcBounds &bd) {
	XeSlpcBoost b = {};
	b.sentMhz = xeSlpcUserFloor(bd);
	b.sentMaxMhz = xeSlpcCeiling(bd);
	return b;
}
static XeDispVerdict miss(XeSlpcBoost &b, uint64_t now, uint32_t misses = 2, uint32_t mhz = 0, XeDispGate g = kXeDispGateOk) {
	xeBoostExpire(b, now);   // the glue (dispRun) runs the timer's work first
	return xeDispMiss(b.disp, now, L, misses, mhz, g);
}

// ─── dispadapt ────────────────────────────────────────────────────────────────────────────────────────────────────────
static XeDispAdaptCfg acfg(uint32_t nSteps = 3) {
	XeDispAdaptCfg c = {};
	if (nSteps == 1) {
		c.steps[0] = 2850;
	} else {
		c.steps[0] = 2000;   // what xe_core.cpp dispAdaptCfg gives the B580 with RPe <= slpc_min 1200: (1200+2850)/2, (2000+2850)/2
		c.steps[1] = 2400;
		c.steps[2] = 2850;
	}
	c.nSteps = nSteps;
	c.misses = 1;
	c.pct = 50;
	c.leaseNs = 200 * ms;
	c.sustainNs = 500 * ms;
	c.evalNs = 1000 * ms;
	c.downNs = 1000 * ms;
	c.holdNs = 2000 * ms;
	c.holdMaxNs = 30000 * ms;
	return c;
}
static XeDispVerdict amiss(XeSlpcBoost &b, uint64_t now, const XeDispAdaptCfg &c, XeDispGate g = kXeDispGateOk) {
	xeBoostExpire(b, now);
	return xeDispAdaptMiss(b.disp, now, c, g);
}
// n unboosted misses every gap before *now (held off), so that the next miss starts a lease with a known base (the
// rate over the 3 s before it, per second).
static void preload(XeSlpcBoost &b, uint64_t &now, int n, uint64_t gap, const XeDispAdaptCfg &c) {
	for (int i = 0; i < n; i++) {
		b.disp.a.holdUntilNs = now + 10 * s;
		amiss(b, now, c);
		now += gap;
	}
	b.disp.a.holdUntilNs = 0;
}

// A workload: misses per second at a GT clock.
typedef double (*RateFn)(uint32_t mhz);
static double rateBlur(uint32_t m) { return m >= 2400 ? 0 : m >= 2000 ? 30 : m >= 1800 ? 45 : 80; }
static double rateHeavy(uint32_t m) { return m >= 2850 ? 1 : m >= 2400 ? 25 : m >= 2000 ? 60 : 90; }
static double rateLight(uint32_t m) { return m >= 2000 ? 0 : 60; }
static double rateVideo(uint32_t) { return 58; }
static double rateIdle(uint32_t) { return 0; }
static double rateBlurNoisy(uint32_t m) { return m >= 2400 ? 1.5 : rateBlur(m); }   // a stray miss now and then at 2400
static double rateHevc(uint32_t m) { return m >= 2000 ? 2.8 : 4.1; }   // B580 16 Nov, HEVC10 4K60: 4.1/s off, 2.8/s boosted
// B580 16 Nov night (v2): cab12-web settled at 2000, where its misses were halved, not gone; 2400 clears them
static double rateCabHalf(uint32_t m) { return m >= 2400 ? 0.5 : m >= 2000 ? 40 : 80; }
static double rateCab20(uint32_t m) { return m >= 2400 ? 0.5 : m >= 2000 ? 20 : 80; }   // 2000 at ~160 fps, as seen

// Poisson misses (seeded LCG) instead of evenly spaced ones: simulate(..., seed != 0).
static uint64_t gRng;
static double rnd() {
	gRng = gRng * 6364136223846793005ull + 1442695040888963407ull;
	return (double)(gRng >> 11) / 9007199254740992.0;
}

struct SimOut {
	uint64_t misses, missesAfter1s;        // misses overall, after the first second
	uint64_t floorMs[4];                   // ms with the GuC's minimum at 1200 / step 0 / 1 / 2
	uint64_t lowAfter1s;                   // ms after the first second at the 1200 floor
	double fpsAfter1s;                     // 180 - misses a second (each miss costs a refresh)
};
// secs of a workload, 1 ms ticks. adapt 0: the plain trigger (xeDispMiss, 200 ms lease at RP0) for comparison.
static SimOut simulate(XeSlpcBoost &b, const XeSlpcBounds &bd, RateFn rate, uint64_t t0, uint64_t secs,
                       const XeDispAdaptCfg &c, int adapt = 1, uint64_t seed = 0, uint64_t pairEveryMs = 0) {
	SimOut o = {};
	gRng = seed;
	uint64_t timerAt = 0;
	double phase = 0.5;
	uint32_t hist[16];   // the GuC's minimum over the last 16 ms (the clock follows it 10 ms later)
	for (uint32_t &h : hist) h = b.sentMhz;
	for (uint64_t i = 0; i < secs * 1000; i++) {
		const uint64_t now = t0 + i * ms;
		if (timerAt && now >= timerAt) {   // gBoostCall
			xeBoostExpire(b, now);
			sync(b, bd, now);
			timerAt = xeBoostNextNs(b, bd, now);
		}
		const uint32_t clk = hist[(i + 16 - 10) % 16];
		bool hit;
		if (seed) {
			hit = rnd() < rate(clk) / 1000.0;
		} else {
			phase += rate(clk) / 1000.0;
			hit = phase >= 1.0;
			if (hit) phase -= 1.0;
		}
		if (pairEveryMs && i >= 1000 && clk >= 2400 && (i % pairEveryMs == 0 || i % pairEveryMs == 100)) hit = true;   // a stray pair
		if (hit) {
			o.misses++;
			if (i >= 1000) o.missesAfter1s++;
			xeBoostExpire(b, now);
			if (adapt) xeDispAdaptMiss(b.disp, now, c, kXeDispGateOk);
			else xeDispMiss(b.disp, now, 200 * ms, 1, 0, kXeDispGateOk);
			sync(b, bd, now);
			timerAt = xeBoostNextNs(b, bd, now);
		}
		const uint32_t m = b.sentMhz;
		hist[i % 16] = m;
		const int k = m >= 2850 ? 3 : m >= 2400 ? 2 : m >= 2000 ? 1 : 0;
		o.floorMs[k]++;
		if (i >= 1000 && !k) o.lowAfter1s++;
	}
	o.fpsAfter1s = secs > 1 ? 180.0 - (double)o.missesAfter1s / (double)(secs - 1) : 0;
	return o;
}

static void adaptTests() {
	const XeSlpcBounds def = {400, 2850, 0, 0};
	const XeDispAdaptCfg c = acfg();
	const uint64_t t = 7 * s;

	// 9. the rules
	{   // the grant, settle, a lone miss
		XeSlpcBoost b = fresh(def);
		CHECK(amiss(b, t, c) == kXeDispGranted && b.disp.a.mhz == 2000 && b.disp.a.base == 1, "first miss: lease at step 0, base 1");
		CHECK(sync(b, def, t) == 2000 && !xeDispActive(b.disp, t), "the GuC gets 2000; the plain lease untouched");
		CHECK(xeBoostNextNs(b, def, t) == t + 200 * ms, "a lone miss: ends after disp_boost_ms");
		CHECK(amiss(b, t + 10 * ms, c) == kXeDispRenewed && b.disp.a.settling == 1 && !b.disp.a.epochMisses,
			"a miss in the settle time: not judged");
		CHECK(b.disp.a.untilNs == t + 10 * ms + 500 * ms, "a second miss: a stream, sustain_ms");
		XeSlpcBoost l = fresh(def);
		amiss(l, t, c);
		CHECK(xeBoostExpire(l, t + 200 * ms) && !l.disp.a.mhz && xeDispAdaptBoostedNs(l.disp.a, t + s) == 200 * ms,
			"a lone miss: 200 ms");
		CHECK(!l.disp.a.effective && !l.disp.a.partial && !l.disp.a.ineffective && !l.disp.a.inconclusive, "and no verdict");
	}
	{   // fast step up: four judged misses within 150 ms; pairs and triples do not
		XeSlpcBoost b = fresh(def);
		amiss(b, t, c);
		CHECK(amiss(b, t + 30 * ms, c) == kXeDispRenewed && amiss(b, t + 60 * ms, c) == kXeDispRenewed &&
			amiss(b, t + 90 * ms, c) == kXeDispRenewed && !b.disp.a.step, "three: no step");
		CHECK(amiss(b, t + 120 * ms, c) == kXeDispStepUp && b.disp.a.mhz == 2400 && sync(b, def, t + 120 * ms) == 2400,
			"the fourth within 150 ms: 2400");
		CHECK(xeBoostNextNs(b, def, t + 120 * ms) == t + 120 * ms + 20 * ms + 1000 * ms &&
			b.disp.a.downAtNs == t + 1140 * ms, "the timer: the epoch's end; the step-down not before it");
		XeSlpcBoost p = fresh(def);
		amiss(p, t, c);
		const uint64_t pairs[] = {30, 60, 400, 430, 800, 830, 900, 1230, 1260};
		for (uint64_t x : pairs) amiss(p, t + x * ms, c);
		CHECK(!p.disp.a.step && !p.disp.a.stepUps, "pairs and a triple: no step up");
	}
	{   // epoch verdicts: ineffective against a known base, hold-offs growing to 30 s, the quiet reset
		XeSlpcBoost b = fresh(def);
		const XeDispAdaptCfg one = acfg(1);   // the top only, so that the steps do not enter
		uint64_t now = t;
		preload(b, now, 15, 200 * ms, one);   // 16 in 3 s with the one that starts it: base 5
		CHECK(amiss(b, now, one) == kXeDispGranted && b.disp.a.base == 5 && xeDispAdaptThr(b.disp.a) == 2,
			"base 5, thr 2 (a small base: 25%%) (%u)", b.disp.a.base);
		for (int i = 0; i < 8 && !b.disp.a.ineffective; i++) {   // the same rate under the lease
			now += 300 * ms;
			amiss(b, now, one);
		}
		CHECK(b.disp.a.ineffective == 1 && !b.disp.a.inconclusive && b.disp.a.holdFails == 1 && !b.disp.a.mhz,
			"misses on at the same rate: ineffective after one epoch");
		CHECK(b.disp.a.holdUntilNs - b.disp.a.holdStartNs == 2000 * ms && xeBoostEffectiveMin(b, def, now) == 1200,
			"2 s hold-off, floor back");
		const uint64_t h[] = {4000, 8000, 16000, 30000, 30000};
		for (uint64_t want : h) {
			const uint64_t n0 = b.disp.a.ineffective;
			for (int i = 0; i < 200 && b.disp.a.ineffective == n0; i++) {
				now += 300 * ms;
				amiss(b, now, one);
			}
			CHECK(b.disp.a.ineffective == n0 + 1 && b.disp.a.holdUntilNs - b.disp.a.holdStartNs == want * ms, "hold-off %llu ms",
				(unsigned long long)want);
		}
		CHECK(!b.disp.a.inconclusive && !b.disp.a.effective, "never effective, never inconclusive (base known)");
		now = b.disp.a.lastMissNs + kXeDispQuietNs + 1 * ms;
		CHECK(amiss(b, now, one) == kXeDispGranted && b.disp.a.quietResets == 1 && b.disp.a.holdFails == 0,
			"5 s quiet: the hold-off forgotten, a new lease");
	}
	{   // an unknown base: one inconclusive verdict, a measuring hold-off that ends at 8 misses
		XeSlpcBoost u = fresh(def);
		const XeDispAdaptCfg one = acfg(1);
		uint64_t now = t;
		amiss(u, now, one);
		for (int i = 0; i < 8 && !u.disp.a.inconclusive; i++) {
			now += 300 * ms;
			amiss(u, now, one);
		}
		CHECK(u.disp.a.inconclusive == 1 && !u.disp.a.ineffective && !u.disp.a.holdFails && u.disp.a.measuring &&
			u.disp.a.holdUntilNs - u.disp.a.holdStartNs == 1000 * ms, "unknown base: inconclusive, up to 1 s, no failure");
		const uint64_t h0 = u.disp.a.holdStartNs;
		XeDispVerdict v = kXeDispHeldOff;
		int n = 0;
		for (now = h0 + 10 * ms; v == kXeDispHeldOff && n < 20; now += 10 * ms, n++) v = amiss(u, now, one);
		CHECK(v == kXeDispGranted && (n == 7 || n == 8) && u.disp.a.base >= 100 && u.disp.a.base <= 114,
			"8 misses in 70-80 ms end it: base 100-114 a second (%d, %u)", n, u.disp.a.base);
		u.disp.a.holdUntilNs = 0;
	}
	{   // sparse misses: leases end between them, a carried epoch goes on
		XeSlpcBoost b = fresh(def);
		const XeDispAdaptCfg one = acfg(1);
		uint64_t now = t;
		amiss(b, now, one);
		now += 450 * ms;
		xeBoostExpire(b, now - 1 * ms);
		CHECK(!b.disp.a.mhz && amiss(b, now, one) == kXeDispGranted && b.disp.a.carried == 1 && b.disp.a.epochAcc == 180 * ms,
			"a miss 250 ms after the lone lease ended: carried, its 180 ms of epoch kept");
		for (int i = 0; i < 30 && !b.disp.a.inconclusive && !b.disp.a.ineffective; i++) {
			now += 450 * ms;
			amiss(b, now, one);
		}
		CHECK(b.disp.a.inconclusive + b.disp.a.ineffective == 1, "a verdict");
	}
	{   // effective, partial, trying the top
		XeSlpcBoost e = fresh(def);
		uint64_t now = t;
		preload(e, now, 39, 76 * ms, c);   // 40 in 3 s: base 13
		e.disp.a.holdFails = 3;
		CHECK(amiss(e, now, c) == kXeDispGranted && e.disp.a.base == 13, "base 13 (%u)", e.disp.a.base);
		amiss(e, now + 100 * ms, c);   // a stream: sustain_ms
		amiss(e, now + 450 * ms, c);
		amiss(e, now + 800 * ms, c);
		xeBoostExpire(e, now + 1020 * ms);
		CHECK(e.disp.a.effective == 1 && e.disp.a.proven && e.disp.a.holdFails == 0 && e.disp.a.mhz == 2000,
			"three misses in the epoch against 13: effective, failures forgotten, stays at 2000");
		XeSlpcBoost q = fresh(def);
		now = t;
		preload(q, now, 74, 40 * ms, c);   // base 25: thr 13, cleared at 3
		CHECK(amiss(q, now, c) == kXeDispGranted && q.disp.a.base == 25, "base 25 (%u)", q.disp.a.base);
		for (int i = 0; i < 7; i++) amiss(q, now + 100 * ms + (uint64_t)i * 130 * ms, c);   // 7 against 25: partial
		xeBoostExpire(q, now + 1020 * ms);
		CHECK(q.disp.a.partial == 1 && q.disp.a.step == 1 && q.disp.a.proven, "partial, 7 left: proven, one step up");
		XeSlpcBoost n2 = fresh(def);
		now = t;
		preload(n2, now, 74, 40 * ms, c);
		amiss(n2, now, c);
		for (int i = 0; i < 5; i++) amiss(n2, now + 100 * ms + (uint64_t)i * 180 * ms, c);   // 5 left (<= 2x cleared)
		xeBoostExpire(n2, now + 1020 * ms);
		CHECK(n2.disp.a.partial == 1 && n2.disp.a.step == 0 && n2.disp.a.nearUp, "partial, 5 left: wait one more epoch");
		for (int i = 0; i < 5; i++) amiss(n2, now + 1100 * ms + (uint64_t)i * 180 * ms, c);
		xeBoostExpire(n2, now + 2020 * ms);
		CHECK(n2.disp.a.partial == 2 && n2.disp.a.step == 1, "the second such epoch: one step up");
		XeSlpcBoost tt = fresh(def);
		now = t;
		amiss(tt, now, c);
		for (int i = 1; i <= 9; i++) amiss(tt, now + (uint64_t)i * 110 * ms, c);   // 9 in the epoch, never 4 in 150 ms
		xeBoostExpire(tt, now + 1020 * ms);
		CHECK(tt.disp.a.tops == 1 && tt.disp.a.step == 2 && tt.disp.a.mhz == 2850 && !tt.disp.a.inconclusive,
			"much missed below the top: the top once, before any hold-off");
	}
	{   // the step-down after the first verdict, the end at the lowest step, a proven lease started again at once
		XeSlpcBoost b = fresh(def);
		const uint64_t x[] = {0, 30, 40, 50};
		for (uint64_t y : x) amiss(b, t + y * ms, c);
		CHECK(amiss(b, t + 60 * ms, c) == kXeDispStepUp && b.disp.a.step == 1 && b.disp.a.downAtNs == t + 1080 * ms,
			"step 1 at 60 ms, step-down at its epoch's end");
		sync(b, def, t + 60 * ms);
		CHECK(xeBoostExpire(b, t + 1080 * ms) && b.disp.a.effective == 1 && b.disp.a.proven && b.disp.a.step == 0 &&
			b.disp.a.stepDowns == 1 && sync(b, def, t + 1080 * ms) == 2000, "proven at 2400 (no miss), then stepped down");
		const uint64_t end = b.disp.a.untilNs;
		CHECK(end == t + 1080 * ms + 500 * ms, "the end sustain_ms after the step-down");
		CHECK(xeBoostExpire(b, end) && !b.disp.a.mhz && b.disp.a.expiries == 1, "ended");
		CHECK(amiss(b, end + 20 * ms, c) == kXeDispGranted && b.disp.a.carried == 1 && b.disp.a.proven &&
			b.disp.a.shift[0] == 1 && b.disp.a.untilNs == end + 20 * ms + 1000 * ms, "started again at once: proven, 1 s");
	}
	{   // mode 2: the top only; floors clamped to slpc_max; gates; the rate limit
		XeSlpcBoost b = fresh(def);
		amiss(b, t, acfg(1));
		CHECK(sync(b, def, t) == 2850 && b.disp.a.step == 0, "one step: the top at once");
		const XeSlpcBounds capped = {400, 2850, 0, 2400};
		XeSlpcBoost k = fresh(capped);
		for (uint64_t y = 0; y <= 300; y += 10) amiss(k, t + y * ms, c);
		CHECK(k.disp.a.step == 2 && xeBoostEffectiveMin(k, capped, t + 300 * ms) == 2400, "never above slpc_max");
		XeSlpcBoost g = fresh(def);
		CHECK(amiss(g, t, c, kXeDispGateManual) == kXeDispIgnored && !g.disp.a.grants && g.disp.manual == 1, "gates as before");
		XeSlpcBoost r = fresh(def);
		XeDispAdaptCfg shortc = acfg();
		shortc.leaseNs = 50 * ms;
		uint64_t now = t;
		for (int i = 0; i < 5; i++) {
			CHECK(amiss(r, now, shortc) == kXeDispGranted, "lease %d", i);
			now += 51 * ms;
			xeBoostExpire(r, now);
			r.disp.a.endNs = 0;   // as if long ago (no carry)
			now += 20 * ms;
		}
		CHECK(now < t + s && amiss(r, now, shortc) == kXeDispRateLimited, "the sixth in a second refused");
	}
	// 10.
	{
		XeSlpcBoost b = fresh(def);
		amiss(b, t, c);
		sync(b, def, t);
		CHECK(xeDispSwitchOff(b.disp, t + 50 * ms) && !b.disp.a.mhz && b.disp.a.knobEnds == 1 && sync(b, def, t + 50 * ms) == 1200,
			"disp_boost 0: the adaptive lease ends");
		XeSlpcBoost o = fresh(def);
		amiss(o, t, c);
		sync(o, def, t);
		o.disp.a.holdUntilNs = t + 9 * s;
		CHECK(xeDispAdaptOff(o.disp, t + 60 * ms) && !o.disp.a.mhz && !o.disp.a.holdUntilNs && sync(o, def, t + 60 * ms) == 1200,
			"adaptive off: lease and hold-off gone");
		XeSlpcBoost z = fresh(def);
		amiss(z, t, c);
		xeBoostSleep(z, t + 70 * ms);
		CHECK(!z.disp.a.mhz && z.disp.a.sleepEnds == 1 && xeDispAdaptBoostedNs(z.disp.a, t + s) == 70 * ms &&
			xeBoostNextNs(z, def, t + 71 * ms) == 0, "sleep ends it");
	}
	// 11. blur like cab12-web; 11b the same with a stray pair at 2400 every 3 s
	{
		XeSlpcBoost b = fresh(def);
		const SimOut o = simulate(b, def, rateBlur, t, 20, c);
		const XeDispAdapt &a = b.disp.a;
		printf("  blur 20 s: %.1f fps, floor ms 1200/2000/2400/2850 %llu/%llu/%llu/%llu, grants %llu stepups %llu stepdowns %llu "
			"downfails %llu shift %u/%u/%u effective %llu partial %llu ineffective %llu\n", o.fpsAfter1s,
			(unsigned long long)o.floorMs[0], (unsigned long long)o.floorMs[1], (unsigned long long)o.floorMs[2],
			(unsigned long long)o.floorMs[3], (unsigned long long)a.grants, (unsigned long long)a.stepUps,
			(unsigned long long)a.stepDowns, (unsigned long long)a.downFails, a.shift[0], a.shift[1], a.shift[2],
			(unsigned long long)a.effective, (unsigned long long)a.partial, (unsigned long long)a.ineffective);
		CHECK(o.fpsAfter1s >= 179.0, "blur: ~180 fps after the first second (%.1f)", o.fpsAfter1s);
		CHECK(o.lowAfter1s == 0, "sustained: the floor never back at 1200 (%llu ms)", (unsigned long long)o.lowAfter1s);
		CHECK(o.floorMs[3] == 0 && o.floorMs[2] > 15000, "2400, never RP0");
		CHECK(!a.ineffective && !a.inconclusive && !a.held && a.effective >= 10, "effective, no hold-off");
		XeSlpcBoost p = fresh(def);
		const SimOut q = simulate(p, def, rateBlur, t, 20, c, 0);
		printf("  blur, plain trigger: %.1f fps, floor ms 1200/2850 %llu/%llu\n", q.fpsAfter1s,
			(unsigned long long)q.floorMs[0], (unsigned long long)q.floorMs[3]);
		CHECK(o.floorMs[3] < q.floorMs[3] && o.fpsAfter1s > q.fpsAfter1s, "better than the plain trigger, at a lower clock");

		XeSlpcBoost s2 = fresh(def);
		const SimOut r = simulate(s2, def, rateBlur, t, 30, c, 1, 0, 3000);
		printf("  blur + a stray pair at 2400 every 3 s, 30 s: %.1f fps, floor ms 1200/2000/2400/2850 %llu/%llu/%llu/%llu\n",
			r.fpsAfter1s, (unsigned long long)r.floorMs[0], (unsigned long long)r.floorMs[1],
			(unsigned long long)r.floorMs[2], (unsigned long long)r.floorMs[3]);
		CHECK(r.floorMs[3] == 0 && r.fpsAfter1s >= 178.5 && !s2.disp.a.ineffective, "stray pairs: stays at 2400 (%.1f fps)",
			r.fpsAfter1s);
	}
	// 11c. the measured v2 case: 2000 halves the misses (80/s -> 40/s; also -> 20/s), 2400 clears them (0.5/s); Poisson
	for (int k = 0; k < 2; k++)
		for (uint64_t seed = 1; seed <= 5; seed++) {
			XeSlpcBoost b = fresh(def);
			const SimOut o = simulate(b, def, k ? rateCab20 : rateCabHalf, t, 30, c, 1, seed);
			const XeDispAdapt &a = b.disp.a;
			printf("  cab12 v2 case (2000: %s/s) seed %llu: %.1f fps, floor ms 1200/2000/2400/2850 %llu/%llu/%llu/%llu, "
				"eff/partial/ineff/inconcl %llu/%llu/%llu/%llu\n", k ? "20" : "40", (unsigned long long)seed, o.fpsAfter1s,
				(unsigned long long)o.floorMs[0], (unsigned long long)o.floorMs[1], (unsigned long long)o.floorMs[2],
				(unsigned long long)o.floorMs[3], (unsigned long long)a.effective, (unsigned long long)a.partial,
				(unsigned long long)a.ineffective, (unsigned long long)a.inconclusive);
			CHECK(o.fpsAfter1s >= 178.0 && o.floorMs[2] > 25000 && o.floorMs[3] * 10 < o.floorMs[2] && !a.ineffective,
				"cab12 v2 case %d/%llu: settles at 2400, >= 178 fps, RP0 rarely (%.1f fps)", k, (unsigned long long)seed,
				o.fpsAfter1s);
		}
	{   // the same without the fast step-up: misses at 2000 spread evenly at 20/s (never four in 150 ms)
		XeSlpcBoost b = fresh(def);
		const SimOut o = simulate(b, def, rateCab20, t, 30, c);
		printf("  cab12 v2 case, even 20/s at 2000: %.1f fps, floor ms 1200/2000/2400/2850 %llu/%llu/%llu/%llu, partial %llu "
			"tops %llu\n", o.fpsAfter1s, (unsigned long long)o.floorMs[0], (unsigned long long)o.floorMs[1],
			(unsigned long long)o.floorMs[2], (unsigned long long)o.floorMs[3], (unsigned long long)b.disp.a.partial,
			(unsigned long long)b.disp.a.tops);
		CHECK(o.fpsAfter1s >= 178.0 && o.floorMs[2] > 25000 && b.disp.a.partial + b.disp.a.tops >= 1 &&
			o.floorMs[3] * 10 < o.floorMs[2], "the verdict steps it up, settles at 2400 (%.1f fps)", o.fpsAfter1s);
	}
	// 12.
	{
		XeSlpcBoost h = fresh(def);
		const SimOut o = simulate(h, def, rateHeavy, t, 20, c);
		printf("  heavy blur 20 s: %.1f fps, floor ms 1200/2000/2400/2850 %llu/%llu/%llu/%llu, ineffective %llu\n",
			o.fpsAfter1s, (unsigned long long)o.floorMs[0], (unsigned long long)o.floorMs[1],
			(unsigned long long)o.floorMs[2], (unsigned long long)o.floorMs[3], (unsigned long long)h.disp.a.ineffective);
		CHECK(o.floorMs[3] > 17000 && !h.disp.a.ineffective && h.disp.a.held < 20 && o.fpsAfter1s >= 176.5,
			"heavy blur: held at RP0 (%.1f fps)", o.fpsAfter1s);
		XeSlpcBoost l = fresh(def);
		const SimOut q = simulate(l, def, rateLight, t, 20, c);
		printf("  light blur 20 s: %.1f fps, floor ms 1200/2000/2400/2850 %llu/%llu/%llu/%llu, grants %llu carried %llu "
			"inconclusive %llu\n", q.fpsAfter1s, (unsigned long long)q.floorMs[0], (unsigned long long)q.floorMs[1],
			(unsigned long long)q.floorMs[2], (unsigned long long)q.floorMs[3], (unsigned long long)l.disp.a.grants,
			(unsigned long long)l.disp.a.carried, (unsigned long long)l.disp.a.inconclusive);
		CHECK(!q.floorMs[2] && !q.floorMs[3] && q.fpsAfter1s >= 179.0 && !l.disp.a.ineffective, "light blur: 2000 only (%.1f fps)",
			q.fpsAfter1s);
	}
	// 12b. Poisson misses (5 seeds): blur with 1.5 stray misses/s at 2400; the measured HEVC10 case
	for (uint64_t seed = 1; seed <= 5; seed++) {
		XeSlpcBoost b = fresh(def);
		const SimOut o = simulate(b, def, rateBlurNoisy, t, 30, c, 1, seed);
		const XeDispAdapt &a = b.disp.a;
		printf("  noisy blur seed %llu: %.1f fps, floor ms 1200/2000/2400/2850 %llu/%llu/%llu/%llu, ineffective %llu "
			"inconclusive %llu held %llu\n", (unsigned long long)seed, o.fpsAfter1s, (unsigned long long)o.floorMs[0],
			(unsigned long long)o.floorMs[1], (unsigned long long)o.floorMs[2], (unsigned long long)o.floorMs[3],
			(unsigned long long)a.ineffective, (unsigned long long)a.inconclusive, (unsigned long long)a.held);
		CHECK(o.fpsAfter1s >= 176.5 && !a.ineffective && a.inconclusive <= 1 && a.held < 20, "noisy blur %llu: sustained, at most one short measuring hold-off (%.1f fps)",
			(unsigned long long)seed, o.fpsAfter1s);
		CHECK(o.floorMs[3] * 10 < o.floorMs[2], "noisy blur %llu: under 10%% of the 2400 time at RP0", (unsigned long long)seed);

		XeSlpcBoost v = fresh(def);
		const SimOut q = simulate(v, def, rateHevc, t, 180, c, 1, seed);
		const uint64_t boosted = q.floorMs[1] + q.floorMs[2] + q.floorMs[3];
		printf("  HEVC10-like seed %llu (4.1 misses/s, 2.8 boosted), 180 s: boosted %llu ms (%.1f%%), misses %llu, "
			"verdicts eff/partial/ineff/inconcl %llu/%llu/%llu/%llu holdfails %u\n", (unsigned long long)seed,
			(unsigned long long)boosted, boosted / 1800.0, (unsigned long long)q.misses,
			(unsigned long long)v.disp.a.effective, (unsigned long long)v.disp.a.partial,
			(unsigned long long)v.disp.a.ineffective, (unsigned long long)v.disp.a.inconclusive, v.disp.a.holdFails);
		CHECK(boosted < 27000 && v.disp.a.ineffective >= 4 && v.disp.a.holdFails >= 4,
			"HEVC10-like %llu: verdicts reached, under 15%% boosted (%llu ms)", (unsigned long long)seed,
			(unsigned long long)boosted);
	}
	{
		XeSlpcBoost p = fresh(def);
		const SimOut q = simulate(p, def, rateHevc, t, 180, c, 0, 1);
		printf("  HEVC10-like, plain trigger: boosted %llu ms of 180000\n",
			(unsigned long long)(q.floorMs[1] + q.floorMs[2] + q.floorMs[3]));
	}
	// 13. video, 58 misses/s whatever the clock (14 Nov)
	{
		XeSlpcBoost v = fresh(def);
		const SimOut o = simulate(v, def, rateVideo, t, 60, c);
		const XeDispAdapt &a = v.disp.a;
		const uint64_t boosted = o.floorMs[1] + o.floorMs[2] + o.floorMs[3];
		printf("  video 58/s 60 s: boosted %llu ms (2000/2400/2850 %llu/%llu/%llu), grants %llu inconclusive %llu "
			"ineffective %llu held %llu holdfails %u hold_total %llu ms\n", (unsigned long long)boosted,
			(unsigned long long)o.floorMs[1], (unsigned long long)o.floorMs[2], (unsigned long long)o.floorMs[3],
			(unsigned long long)a.grants, (unsigned long long)a.inconclusive, (unsigned long long)a.ineffective,
			(unsigned long long)a.held, a.holdFails, (unsigned long long)(a.holdTotalNs / ms));
		CHECK(boosted < 6000 && a.ineffective >= 4 && a.holdFails >= 4 && a.held > o.misses * 8 / 10,
			"video: under 10%% of 60 s boosted (%llu ms), hold-offs grow", (unsigned long long)boosted);
		XeSlpcBoost p = fresh(def);
		const SimOut q = simulate(p, def, rateVideo, t, 60, c, 0);
		CHECK(q.floorMs[3] > 59000, "the plain trigger: boosted all the time (the 14 Nov measurement)");
	}
	// 14. idle desktop
	{
		XeSlpcBoost b = fresh(def);
		const SimOut o = simulate(b, def, rateIdle, t, 10, c);
		CHECK(!o.misses && !b.disp.a.grants && o.floorMs[0] == 10000 && !b.sends, "idle: no misses, no lease, nothing sent");
		XeSlpcBoost r = fresh(def);
		uint64_t now = t;
		uint32_t n = 0;
		for (; now < t + 30 * s; now += 2500 * ms, n++) {   // a stray miss every 2.5 s
			amiss(r, now, c);
			sync(r, def, now);
		}
		xeBoostExpire(r, now);
		CHECK(r.disp.a.grants == n && !r.disp.a.held && !r.disp.a.ineffective && !r.disp.a.effective &&
			xeDispAdaptBoostedNs(r.disp.a, now) == n * 200 * ms, "stray misses: %u leases of 200 ms at 2000, nothing held", n);
	}
	// 15. the idle-exit lease
	{
		XeSlpcBoost b = fresh(def);
		CHECK(xeDispMiss(b.disp, t, 400 * ms, 1, 0, kXeDispGateOk) == kXeDispGranted && sync(b, def, t) == 2850,
			"idle exit: RP0 for 400 ms");
		for (uint64_t i = 1; i < 40; i++)
			CHECK(amiss(b, t + i * 10 * ms, c) == kXeDispIdleLease, "a miss under it (%llu)", (unsigned long long)i);
		CHECK(!b.disp.a.grants && b.disp.a.idleMisses == 39 && !b.disp.renewals && b.disp.untilNs == t + 400 * ms,
			"no adaptive lease, the idle lease not renewed");
		CHECK(xeBoostNextNs(b, def, t + 395 * ms) == t + 400 * ms && xeBoostExpire(b, t + 400 * ms) &&
			sync(b, def, t + 400 * ms) == 1200, "it ends at 400 ms as before");
		CHECK(amiss(b, t + 410 * ms, c) == kXeDispGranted && sync(b, def, t + 410 * ms) == 2000, "then the adaptive trigger");
		XeSlpcBoost h = fresh(def);
		h.disp.a.holdUntilNs = t + 30 * s;
		CHECK(amiss(h, t, c) == kXeDispHeldOff, "held off");
		CHECK(xeDispMiss(h.disp, t + 1 * ms, 400 * ms, 1, 0, kXeDispGateOk) == kXeDispGranted && sync(h, def, t + 1 * ms) == 2850,
			"the idle exit still boosts");
	}
}

int main() {
	const XeSlpcBounds def = {400, 2850, 0, 0};   // the B580: RPn 400, RP0 2850; slpc_min/max at their defaults
	const uint64_t t = 7 * s;

	// 1.
	{
		XeSlpcBoost b = fresh(def);
		CHECK(miss(b, t) == kXeDispStreak && !xeDispActive(b.disp, t) && sync(b, def, t) == 0, "one late frame: nothing");
		CHECK(miss(b, t + 11 * ms) == kXeDispGranted && xeDispActive(b.disp, t + 11 * ms), "the second, 11 ms later: lease");
		CHECK(b.disp.grants == 1 && b.disp.streakMisses == 1 && b.disp.misses == 2, "counted");
		XeSlpcBoost f = fresh(def);
		for (int i = 0; i < 10; i++) CHECK(miss(f, t + (uint64_t)i * 200 * ms) == kXeDispStreak, "misses 200 ms apart (%d)", i);
		CHECK(!f.disp.grants && f.disp.streakMisses == 10, "never a lease");
		CHECK(miss(f, t + 1800 * ms + L - 1) == kXeDispGranted, "but one within a lease length of the last: lease");
		XeSlpcBoost one = fresh(def);
		CHECK(miss(one, t, 1) == kXeDispGranted, "disp_boost_misses 1: the first miss boosts");
		XeSlpcBoost three = fresh(def);
		CHECK(miss(three, t, 3) == kXeDispStreak && miss(three, t + 5 * ms, 3) == kXeDispStreak &&
			miss(three, t + 10 * ms, 3) == kXeDispGranted, "disp_boost_misses 3: the third");
	}
	// 2.
	{
		XeSlpcBoost b = fresh(def);
		miss(b, t);
		miss(b, t + 5 * ms);
		CHECK(xeDispFloor(b.disp, def, t + 5 * ms) == 2850 && xeBoostEffectiveMin(b, def, t + 5 * ms) == 2850, "floor RP0");
		CHECK(sync(b, def, t + 5 * ms) == 2850 && sync(b, def, t + 6 * ms) == 0, "the GuC told once");
		const uint64_t end = t + 5 * ms + L;
		CHECK(xeBoostNextNs(b, def, t + 6 * ms) == end, "the timer at the lease's end");
		CHECK(xeBoostExpire(b, end) && b.disp.expiries == 1 && !b.disp.mhz, "expired");
		CHECK(sync(b, def, end) == 1200 && xeBoostNextNs(b, def, end) == 0, "back to the default floor, nothing more");

		const XeSlpcBounds capped = {400, 2850, 0, 2400};   // slpc_max 2400
		XeSlpcBoost c = fresh(capped);
		miss(c, t, 1);
		CHECK(xeBoostEffectiveMin(c, capped, t) == 2400, "never above slpc_max");
		XeSlpcBoost m = fresh(def);
		miss(m, t, 1, 2000);
		CHECK(xeBoostEffectiveMin(m, def, t) == 2000, "disp_boost_mhz 2000");
		XeSlpcBoost m2 = fresh(capped);
		miss(m2, t, 1, 2600);
		CHECK(xeBoostEffectiveMin(m2, capped, t) == 2400, "disp_boost_mhz above slpc_max: slpc_max");
		const XeSlpcBounds high = {400, 2850, 2600, 0};   // slpc_min 2600
		XeSlpcBoost h = fresh(high);
		miss(h, t, 1, 2000);
		CHECK(xeBoostEffectiveMin(h, high, t) == 2600 && sync(h, high, t) == 0, "never below slpc_min, nothing to send");
		XeSlpcBoost u = fresh(def);   // slpc_boost's lease of 2000 for 10 s and a display lease
		CHECK(xeBoostWrite(u, t, 2000, def, true) == kXeBoostGranted && sync(u, def, t) == 2000, "slpc_boost 2000");
		miss(u, t + 1 * ms, 1);
		CHECK(xeBoostEffectiveMin(u, def, t + 1 * ms) == 2850 && sync(u, def, t + 1 * ms) == 2850, "the higher: display");
		CHECK(xeBoostNextNs(u, def, t + 2 * ms) == t + 1 * ms + L, "the timer at the display lease's end (the earlier)");
		xeBoostExpire(u, t + 1 * ms + L);
		CHECK(sync(u, def, t + 1 * ms + L) == 2000 && xeBoostNextNs(u, def, t + 1 * ms + L) == t + 10 * s,
			"back to slpc_boost's floor, then its end");
		CHECK(u.expiries == 0 && u.disp.expiries == 1, "only the display lease expired");
	}
	// 3.
	{
		XeSlpcBoost b = fresh(def);
		miss(b, t, 1);
		uint64_t last = t;
		for (int i = 1; i <= 20; i++) {   // late frames every 11 ms (90 Hz) for 220 ms
			last = t + (uint64_t)i * 11 * ms;
			CHECK(miss(b, last, 1) == kXeDispRenewed, "renewed (%d)", i);
		}
		CHECK(b.disp.grants == 1 && b.disp.renewals == 20 && sync(b, def, last) == 2850 && b.sends == 1, "one lease, one send");
		CHECK(xeDispActive(b.disp, last + L - 1) && !xeDispActive(b.disp, last + L), "ends a lease length after the last");
		CHECK(xeDispBoostedNs(b.disp, last) == 220 * ms, "boosted 220 ms so far");
		xeBoostExpire(b, last + L + 3 * ms);   // the timer a little late
		CHECK(b.disp.boostedNs == 220 * ms + L, "boosted until its end, not until the timer ran (%llu)",
			(unsigned long long)b.disp.boostedNs);
	}
	// 4.
	{
		XeSlpcBoost b = fresh(def);
		uint64_t now = t;
		for (int i = 0; i < 5; i++) {   // five leases, each ended by its timer before the next miss
			CHECK(miss(b, now, 1) == kXeDispGranted, "lease %d", i);
			CHECK(miss(b, now + 10 * ms, 1) == kXeDispRenewed, "renewal %d (not counted)", i);
			now += 10 * ms + L + 1 * ms;
			xeBoostExpire(b, now);
		}
		CHECK(now < t + s && miss(b, now, 1) == kXeDispRateLimited && b.disp.rateLimited == 1 && !xeDispActive(b.disp, now),
			"the sixth in that second refused");
		CHECK(miss(b, t + s, 1) == kXeDispGranted, "a new second");
	}
	// 5.
	{
		XeSlpcBoost b = fresh(def);
		CHECK(miss(b, t, 1, 0, kXeDispGateOff) == kXeDispIgnored && b.disp.off == 1, "off");
		CHECK(miss(b, t, 1, 0, kXeDispGateManual) == kXeDispIgnored && b.disp.manual == 1, "freq_manual");
		CHECK(miss(b, t, 1, 0, kXeDispGatePowerSaving) == kXeDispIgnored && b.disp.powerSaving == 1, "power saving");
		CHECK(miss(b, t, 1, 0, kXeDispGateNotReady) == kXeDispIgnored && b.disp.notReady == 1, "not ready");
		CHECK(b.disp.misses == 4 && !b.disp.grants && !b.disp.mhz && sync(b, def, t) == 0, "nothing changed");
		CHECK(miss(b, t + 1 * ms, 2) == kXeDispStreak, "a gated miss is no part of a streak");
	}
	// 6.
	{
		XeSlpcBoost b = fresh(def);
		miss(b, t, 1);
		sync(b, def, t);
		xeBoostSleep(b, t + 20 * ms);
		CHECK(b.disp.sleepEnds == 1 && !b.disp.mhz && b.disp.boostedNs == 20 * ms, "sleep ends it, 20 ms boosted");
		CHECK(xeBoostToSend(b, def, t + 21 * ms) == 0 && xeBoostNextNs(b, def, t + 21 * ms) == 0, "nothing to send after sleep");
		XeSlpcBoost o = fresh(def);
		miss(o, t, 1);
		sync(o, def, t);
		CHECK(xeDispSwitchOff(o.disp, t + 30 * ms) && o.disp.knobEnds == 1 && o.disp.boostedNs == 30 * ms, "switched off");
		CHECK(sync(o, def, t + 30 * ms) == 1200, "the floor back at once");
		CHECK(!xeDispSwitchOff(o.disp, t + 31 * ms) && o.disp.knobEnds == 1, "again: nothing");
		XeSlpcBoost z = fresh(def);
		xeBoostSleep(z);
		CHECK(!z.disp.sleepEnds, "sleep without a lease");
	}
	// 7.
	{
		XeSlpcBoost b = fresh(def);
		miss(b, t, 1);
		CHECK(sync(b, def, t) == 2850, "RP0");
		const XeSlpcBounds lowered = {400, 2850, 0, 2000};
		CHECK(xeBoostEffectiveMin(b, lowered, t + 1 * ms) == 2000 && sync(b, lowered, t + 1 * ms) == 2000,
			"slpc_max 2000 during it: 2000 at once");
	}
	// 8.
	{
		XeSlpcBoost b = fresh(def);
		miss(b, t, 1);
		const uint64_t late = t + L + 5 * ms;   // past the end, the timer has not run
		CHECK(xeDispMiss(b.disp, late, L, 2, 0, kXeDispGateOk) == kXeDispStreak && !b.disp.mhz && b.disp.boostedNs == L,
			"a new streak; the old lease counted to its end");
		CHECK(b.disp.expiries == 1, "counted as expired (grants = expiries + sleep ends + switch-offs + the running one)");
		CHECK(xeDispMiss(b.disp, late + 4 * ms, L, 2, 0, kXeDispGateOk) == kXeDispGranted, "and the next starts a lease");
	}

	adaptTests();
	printf("dispboost_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
