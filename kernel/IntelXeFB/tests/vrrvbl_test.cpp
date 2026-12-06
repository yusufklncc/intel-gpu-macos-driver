// SPDX-License-Identifier: MIT
// vrrvbl_test: offline check of IntelXeFBVrrVbl.h (debug.intelxefb_vrr_vbl, the VBL clock under VRR), no GPU needed.
// 1. Modes 0-2 decide exactly as vblFireVrr did before vrrpace (a copy of the old code is the reference).
// 2. A VBL thread model (the vblank interrupt wakes it shortly after each frame start, the timer at the next tick) with
//    content at the panel's top rate at an arbitrary phase to the tick, an idle panel (frames at vmax) and late flips:
//    mode 3 calls the clients at every frame start of flowing content, never twice within half a tick, and keeps the
//    tick on an idle panel; mode 1 calls them up to a tick away from the frame starts (the age counters show it).
// 3. The per-second counters, the display pipe's period and the text debug.intelxefb_pacing carries.
// c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o vrrvbl_test vrrvbl_test.cpp && ./vrrvbl_test
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "IntelXeFBVrrVbl.h"

using namespace intelxevbl;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)
#define EQ(a, b) CHECK((uint64_t)(a) == (uint64_t)(b), "%s = %llu, want %llu", #a, (unsigned long long)(a), (unsigned long long)(b))
#define HAS(text, needle) CHECK(strstr(text, needle) != nullptr, "missing \"%s\" in:\n%s", needle, text)

// The B580's panel: 2560x1440 at 706.25 MHz, htotal 2720, vtotal 1443 (179.95 Hz, 5557 us); 48 Hz floor (21384 us).
static const uint32_t kTickUs = 5557, kVmaxUs = 21384;

static uint32_t rng = 12345;
static uint32_t rnd(uint32_t n) { rng = rng * 1103515245u + 12345u; return (rng >> 8) % n; }

// vblFireVrr until vrrpace (IntelXeFB.cpp 53c03e7): the decision and fLastCbUs
static bool oldDecide(uint32_t vbl, uint32_t &lastCb, uint32_t now, bool hw, uint32_t tick)
{
	const bool due = (int32_t)(now - lastCb) >= (int32_t)tick - 100;
	bool cb = vbl == 0 ? hw : vbl == 1 ? due : (hw || due);
	if (cb) {
		if (vbl == 1) { lastCb += tick; if ((int32_t)(now - lastCb) > (int32_t)tick) lastCb = now; }
		else lastCb = now;
	}
	return cb;
}

static void testSameAsBefore()
{
	for (uint32_t mode : { 0u, 1u, 2u, 7u }) {
		Clock c = {};
		uint32_t start = mode == 7 ? 0xFFF00000u : 1000;   // 7: an unknown value (read as 2), and the counter wrapping
		reset(c, start, kTickUs);
		uint32_t lastCb = start, now = start;
		int diff = 0;
		Stats st = {};
		for (int i = 0; i < 20000; i++) {
			now += 50 + rnd(7000);
			const bool hw = rnd(3) == 0;
			bool fromHw = false;
			const bool a = decide(mode, c, now, hw, now - 40, kTickUs, &fromHw);
			const bool b = oldDecide(mode, lastCb, now, hw, kTickUs);
			if (a != b || c.lastCbUs != lastCb) diff++;
			if (a) called(c, st, now, now - 40, kTickUs, fromHw);
			uint32_t at = 0;
			const bool has = nextTick(mode, c, kTickUs, &at);
			if (has != (mode != 0) || (has && at != lastCb + kTickUs)) diff++;
		}
		CHECK(diff == 0, "mode %u: %d decisions differ from the old vblFireVrr", mode, diff);
	}
}

// The VBL thread model. Frame starts come from `frames` (absolute us); the vblank interrupt runs the thread kIrqUs after
// each; the timer runs it at the next tick (nextTick), up to kSlopUs late. Returns the call times and fills the stats.
static const uint32_t kIrqUs = 40, kSlopUs = 80;
struct Run { std::vector<uint32_t> calls; Stats st; };
static Run simulate(uint32_t mode, const std::vector<uint32_t> &frames, uint32_t t0, uint32_t end)
{
	Run r = {};
	Clock c = {};
	reset(c, t0, kTickUs);
	size_t fi = 0;
	uint32_t lastFrame = t0;
	uint32_t now = t0;
	uint32_t timerAt = t0 + kTickUs;
	while ((int32_t)(now - end) < 0) {
		const uint32_t irqAt = fi < frames.size() ? frames[fi] + kIrqUs : end;
		const bool irq = (int32_t)(irqAt - timerAt) <= 0;
		now = irq ? irqAt : timerAt;
		if ((int32_t)(now - end) >= 0) break;
		bool hw = false;
		while (fi < frames.size() && (int32_t)(frames[fi] + kIrqUs - now) <= 0) { lastFrame = frames[fi++]; hw = true; }
		if (hw) r.st.frames.add(now);
		bool fromHw = false;
		const bool cb = decide(mode, c, now, hw, lastFrame, kTickUs, &fromHw);
		if (hw && !(cb && fromHw)) r.st.frameSkipped++;
		if (cb) { called(c, r.st, now, lastFrame, kTickUs, fromHw); r.calls.push_back(now); }
		uint32_t at = 0;
		if (nextTick(mode, c, kTickUs, &at)) {
			if ((int32_t)(at - now) < 50) at = now + 50;   // vblFireVrr's floor
			timerAt = at + rnd(kSlopUs);
		} else timerAt = now + 1500 + kVmaxUs;            // the fallback wake only
	}
	return r;
}

static std::vector<uint32_t> framesEvery(uint32_t first, uint32_t step, uint32_t end, uint32_t jitter = 0)
{
	std::vector<uint32_t> f;
	for (uint32_t t = first; (int32_t)(t - end) < 0; t += step + (jitter ? rnd(jitter) : 0)) f.push_back(t);
	return f;
}

static uint32_t minInterval(const std::vector<uint32_t> &c)
{
	uint32_t m = ~0u;
	for (size_t i = 1; i < c.size(); i++) if (c[i] - c[i - 1] < m) m = c[i] - c[i - 1];
	return m;
}
static uint32_t maxInterval(const std::vector<uint32_t> &c)
{
	uint32_t m = 0;
	for (size_t i = 1; i < c.size(); i++) if (c[i] - c[i - 1] > m) m = c[i] - c[i - 1];
	return m;
}

// Content at the top rate: a flip lands at each decision line, frames every 5557 us (+ a few us), at a phase the free
// tick knows nothing about (the vrrlog of 6 Dec: 355 frames in a row 5.56 ms apart at the end of the smoothness test).
static void testFlowing()
{
	for (uint32_t phase : { 300u, 1700u, 2900u, 4400u, 5300u }) {
		const uint32_t t0 = 1000000, end = t0 + 2000000;
		const std::vector<uint32_t> fr = framesEvery(t0 + phase, kTickUs, end, 6);
		const Run m3 = simulate(kFrameLocked, fr, t0, end);
		const Run m1 = simulate(kTick, fr, t0, end);
		// mode 3: every frame start (but the first, which the start's grid may have just ticked for) gets its own call
		CHECK(m3.st.frameSkipped <= 1, "phase %u: mode 3 left %u of %zu frame starts without a call", phase, m3.st.frameSkipped, fr.size());
		CHECK(m3.st.ageMax <= kIrqUs + 10 || m3.st.ageHalf <= 1, "phase %u: mode 3 call up to %u us after a frame start", phase, m3.st.ageMax);
		CHECK(minInterval(m3.calls) >= kTickUs / 2, "phase %u: mode 3 calls %u us apart", phase, minInterval(m3.calls));
		CHECK(m3.calls.size() >= fr.size() - 2 && m3.calls.size() <= fr.size() + 2, "phase %u: mode 3 %zu calls for %zu frames",
		      phase, m3.calls.size(), fr.size());
		// mode 1: as many calls, but at the free grid's phase: the age of the frame start at a call is the phase offset
		CHECK(m1.calls.size() >= fr.size() - 3 && m1.calls.size() <= fr.size() + 3, "phase %u: mode 1 %zu calls", phase, m1.calls.size());
		EQ(m1.st.fromFrame, 0);
		printf("flowing, frame phase %4u us: mode 1 calls %zu, avg age %4u us (max %4u); mode 3 calls %zu, avg age %3u us, "
		       "intervals %u-%u us\n", phase, m1.calls.size(), m1.st.ageAvg(), m1.st.ageMax, m3.calls.size(), m3.st.ageAvg(),
		       minInterval(m3.calls), maxInterval(m3.calls));
	}
	// with the frames at a phase the free grid misses by more than half a tick, mode 1's calls are that stale
	const uint32_t t0 = 1000000, end = t0 + 1000000;
	const Run m1 = simulate(kTick, framesEvery(t0 + 2000, kTickUs, end, 0), t0, end);
	CHECK(m1.st.ageAvg() > kTickUs / 2, "mode 1 at phase 2000 us: avg age %u us", m1.st.ageAvg());
}

// An idle panel: no flips, frames at vmax. Mode 3 keeps a steady tick from each frame start; mode 0 calls 47 times a
// second only; no interval in mode 3 goes past a tick plus the grace and the timer's slop.
static void testIdle()
{
	const uint32_t t0 = 5000000, end = t0 + 3000000;
	const std::vector<uint32_t> fr = framesEvery(t0 + 1234, kVmaxUs, end, 0);
	const Run m3 = simulate(kFrameLocked, fr, t0, end);
	const Run m0 = simulate(kPerFrame, fr, t0, end);
	CHECK(maxInterval(m3.calls) <= kTickUs + kGraceUs + kSlopUs + kIrqUs + 10, "idle: mode 3 interval up to %u us", maxInterval(m3.calls));
	CHECK(minInterval(m3.calls) >= kTickUs / 2, "idle: mode 3 calls %u us apart", minInterval(m3.calls));
	const double rate = (double)m3.calls.size() / 3.0;
	CHECK(rate > 170 && rate < 195, "idle: mode 3 %.1f calls/s", rate);
	CHECK(m0.calls.size() == fr.size(), "idle: mode 0 %zu calls for %zu frames", m0.calls.size(), fr.size());
	printf("idle (frames every %u us): mode 0 %.1f calls/s, mode 3 %.1f calls/s, intervals %u-%u us, %u at frame starts\n",
	       kVmaxUs, (double)m0.calls.size() / 3.0, rate, minInterval(m3.calls), maxInterval(m3.calls), m3.st.fromFrame);
}

// Flips that come late: frames at a random length between vmin and vmax (a stuttering presenter). Mode 3 never calls
// twice within half a tick. A frame start that comes less than half a tick after a tick gets no call of its own and the
// grid moves to it: that one gap can reach half a tick more than a tick plus the grace (8.6 ms), never more.
static void testRagged()
{
	const uint32_t t0 = 9000000, end = t0 + 4000000;
	std::vector<uint32_t> fr;
	for (uint32_t t = t0 + 500; (int32_t)(t - end) < 0; t += kTickUs + rnd(kVmaxUs - kTickUs)) fr.push_back(t);
	const Run m3 = simulate(kFrameLocked, fr, t0, end);
	CHECK(minInterval(m3.calls) >= kTickUs / 2, "ragged: mode 3 calls %u us apart", minInterval(m3.calls));
	CHECK(maxInterval(m3.calls) <= kTickUs / 2 + kTickUs + kGraceUs + kSlopUs + kIrqUs + 10, "ragged: interval up to %u us", maxInterval(m3.calls));
	CHECK(m3.st.fromFrame + m3.st.frameSkipped == fr.size(), "ragged: %u + %u != %zu frames", m3.st.fromFrame, m3.st.frameSkipped, fr.size());
	printf("ragged (%zu frames 5.6-21.4 ms): mode 3 %zu calls, %u at frame starts, %u frames within half a tick of a tick, "
	       "intervals %u-%u us\n", fr.size(), m3.calls.size(), m3.st.fromFrame, m3.st.frameSkipped, minInterval(m3.calls), maxInterval(m3.calls));
}

// One late flip in flowing content: the tick goes out first, the late frame start right after it gets none, and the
// calls are back on the frame starts from the next frame on (no lock-in at the tick's phase).
static void testLateThenFlowing()
{
	const uint32_t t0 = 20000000, end = t0 + 1000000;
	std::vector<uint32_t> fr = framesEvery(t0 + 1000, kTickUs, t0 + 200000, 0);
	const uint32_t late = fr.back() + kTickUs + kGraceUs + 1200;   // 1.2 ms after the tick it outran
	for (uint32_t t = late; (int32_t)(t - end) < 0; t += kTickUs) fr.push_back(t);
	const Run m3 = simulate(kFrameLocked, fr, t0, end);
	EQ(m3.st.frameSkipped, 1);
	CHECK(m3.st.fromFrame == fr.size() - 1, "%u of %zu frame starts called", m3.st.fromFrame, fr.size());
	CHECK(minInterval(m3.calls) >= kTickUs / 2, "calls %u us apart", minInterval(m3.calls));
}

// A long stall of the VBL thread (or a mode switch onto a stale clock) starts the grid over instead of a burst of calls.
static void testStall()
{
	Clock c = {};
	reset(c, 100, kTickUs);
	bool f = false;
	CHECK(decide(kFrameLocked, c, 100 + 500000, false, 0, kTickUs, &f), "a stale tick goes out once");
	CHECK(!decide(kFrameLocked, c, 100 + 500100, false, 0, kTickUs, &f), "and not again at once");
	EQ(c.nextUs, 100 + 500000 + kTickUs);
}

static void testPerSecond()
{
	PerSecond p = {};
	for (uint32_t i = 0; i < 180; i++) p.add(1000 + i * 5555);   // 180 in the first second
	p.add(1000 + 1000000);                                       // the next second starts
	EQ(p.last, 180); EQ(p.best, 180); EQ(p.cur, 1);
	for (uint32_t i = 1; i < 47; i++) p.add(1000 + 1000000 + i * 21000);
	p.add(1000 + 2000000);
	EQ(p.last, 47); EQ(p.best, 180);
	p.add(1000 + 5000000);                                       // two empty seconds in between
	EQ(p.last, 0); EQ(p.best, 180);
	PerSecond w = {};                                            // across the counter's wrap
	w.add(0xFFFFFF00u); w.add(0xFFFFFF10u); w.add(0xFFFFFF00u + 1000000u);
	EQ(w.last, 2);
}

// debug.intelxefb_vrr_stamp: which frame starts get a stamp, and when. Mode 1 with stamp_late 0 is what every build
// before vrrpace did (a stamp at each frame start, before the flip completion); 0 sends none; 2 one per landed flip.
static void testStampPolicy()
{
	for (int late = 0; late <= 1; late++)
		for (int hw = 0; hw <= 1; hw++)
			for (int landed = 0; landed <= 1; landed++) {
				const bool h = hw != 0, l = landed != 0;
				// mode 0: never
				CHECK(!stampEarly(kStampNone, late, h) && !stampAfter(kStampNone, late, h, l), "mode 0 late %d hw %d landed %d", late, hw, landed);
				// mode 1: exactly one per frame start, early unless stamp_late, whether or not a flip landed
				const int n1 = (int)stampEarly(kStampFrame, late, h) + (int)stampAfter(kStampFrame, late, h, l);
				EQ(n1, hw);
				EQ(stampEarly(kStampFrame, late, h), h && !late);
				// mode 2: only after a landed flip, never early, stamp_late does not matter
				CHECK(!stampEarly(kStampFlip, late, h), "mode 2 early");
				EQ(stampAfter(kStampFlip, late, h, l), h && l);
			}
	// mode 3 times its stamps as mode 1 and keeps them from the display pipe; the others reach it
	for (int late = 0; late <= 1; late++)
		for (int hw = 0; hw <= 1; hw++)
			for (int landed = 0; landed <= 1; landed++) {
				EQ(stampEarly(kStampAccelOnly, late, hw != 0), stampEarly(kStampFrame, late, hw != 0));
				EQ(stampAfter(kStampAccelOnly, late, hw != 0, landed != 0), stampAfter(kStampFrame, late, hw != 0, landed != 0));
			}
	CHECK(!stampToPipe(kStampAccelOnly) && stampToPipe(kStampFrame) && stampToPipe(kStampFlip) && stampToPipe(kStampNone), "stampToPipe");
	// an unknown value sends nothing
	CHECK(!stampEarly(7, 0, true) && !stampAfter(7, 0, true, true), "mode 7");
}

// Ages: a call with no frame start in the last second (VRR just switched on: the 7 Dec capture's max read 70 s) is
// counted apart and kept out of the average.
static void testAgeClamp()
{
	Stats s = {};
	Clock c = {};
	reset(c, 0, kTickUs);
	called(c, s, 100000000, 30000000, kTickUs, false);   // 70 s old
	called(c, s, 100005557, 100005500, kTickUs, true);
	EQ(s.ageStale, 1); EQ(s.ageN, 1); EQ(s.ageMax, 57); EQ(s.ageHalf, 0);
}

static void testReport()
{
	EQ(pipePeriodUs(2720ull * 1443, 706250000ull), 5557);          // the 180 Hz mode
	EQ(pipePeriodUs(2720ull * 1443 * 3, 706250000ull), 16672);     // IOFBCurrentPixelCount scaled by a VBL multiplier of 3.0
	EQ(pipePeriodUs(0, 706250000ull), 0);
	Stats s = {};
	Clock c = {};
	reset(c, 0, kTickUs);
	called(c, s, 6000, 5960, kTickUs, true);
	called(c, s, 11600, 11550, kTickUs, true);
	called(c, s, 17500, 11550, kTickUs, false);
	EQ(s.fromFrame, 2); EQ(s.fromTick, 1); EQ(s.ivN, 2); EQ(s.ivMin, 5600); EQ(s.ivMax, 5900); EQ(s.ageHalf, 1); EQ(s.ageMax, 5950);
	Report r = { kFrameLocked, kTickUs, 5557, 21384, 5557, 1200, 0, 0, kStampFlip, 37, &s };
	char b[2048];
	const int n = format(b, sizeof b, r);
	CHECK(n > 0 && (size_t)n < sizeof b && strlen(b) == (size_t)n, "format length %d", n);
	HAS(b, "vrr vbl: mode 3 (frame-locked tick), tick 5557 us");
	HAS(b, "calls 2 at a frame start, 1 at a tick");
	HAS(b, "5-6 ms 2");
	HAS(b, "1 calls more than half a tick after it");
	HAS(b, "per second (last / busiest)");
	HAS(b, "IOFBCurrentPixelClock): 5557 us");
	HAS(b, "vrr stamps 1200 (0 after the flip's completion, stamp_late 0), stamp mode 2, frame starts without a stamp 37");
	HAS(b, "0 with none in the last second");
	char small[40];
	const int m = format(small, sizeof small, r);
	CHECK(m == (int)sizeof small - 1 && strlen(small) == sizeof small - 1, "truncated format %d", m);
	printf("%s\n", b);
}

int main()
{
	testSameAsBefore();
	testFlowing();
	testIdle();
	testRagged();
	testLateThenFlowing();
	testStall();
	testPerSecond();
	testStampPolicy();
	testAgeClamp();
	testReport();
	printf("%d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
