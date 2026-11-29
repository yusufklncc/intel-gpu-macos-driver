// SPDX-License-Identifier: MIT
// vrrwindow_test: offline check of IntelXeFBVrrWindow.h (debug.intelxefb_vrr_window), no GPU needed.
// 1. The window each policy programs for a flip, for CoreDisplay requests in and out of range.
// 2. In a Variable mode with policy 0 (the default) no request can hold a ready frame past the panel's shortest frame
//    (Linux: flipline = vmin, intel_vrr.c intel_vrr_compute_vrr_timings; push after every flip, intel_crtc.c
//    intel_pipe_update_end).
// 3. A frame loop: the timing generator (a frame ends at the first decision line past FLIPLINE after a push, or at
//    VMAX) and WindowServer as NMXAccel sees it (a composite on each 180 Hz VBL tick once the previous flip is on the
//    panel, isTransactionComplete). With a request that asks for the longest frame the old policy 2 runs at the
//    panel's 48 Hz floor, policies 0 and 1 at 180 Hz.
// c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -I.. -o vrrwindow_test vrrwindow_test.cpp && ./vrrwindow_test
#include <stdio.h>
#include <stdlib.h>
#include <initializer_list>
#include "IntelXeFBVrrWindow.h"

using namespace intelxevrr;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)
#define EQ(a, b) CHECK((uint64_t)(a) == (uint64_t)(b), "%s = %llu, want %llu", #a, (unsigned long long)(a), (unsigned long long)(b))

// The B580's panel: 2560x1440, 706.25 MHz, htotal 2720, vtotal 1443 (179.95 Hz); 48 Hz floor = 5409 lines.
static const uint32_t kHt = 2720, kVmin = 1443, kVmax = 5409;
static const double kPclk = 706.25e6, kLineUs = kHt * 1e6 / kPclk;

static void testWindows()
{
	const Window cur = { 2000, 3000 };   // whatever the pacer (or an older request) left
	const Request none = { false, 0, 0 }, full = { true, 0, kVmax - kVmin }, hold = { true, kVmax - kVmin, kVmax - kVmin };
	const Request tight = { true, 100, 400 }, wild = { true, 1440, 2560 };   // wild: e.g. another field read as the window
	// policy 0, Variable mode: always the mode's window
	for (const Request &q : { none, full, hold, tight, wild }) {
		Window w = flipWindow(kFixed, true, kVmin, kVmax, q, true, cur);
		EQ(w.fl, kVmin); EQ(w.vm, kVmax);
	}
	// policy 1: FLIPLINE stays vmin, VMAX from the request (clamped)
	Window w = flipWindow(kMaxOnly, true, kVmin, kVmax, tight, true, cur);
	EQ(w.fl, kVmin); EQ(w.vm, kVmin + 400);
	w = flipWindow(kMaxOnly, true, kVmin, kVmax, hold, true, cur);
	EQ(w.fl, kVmin); EQ(w.vm, kVmax);
	w = flipWindow(kMaxOnly, true, kVmin, kVmax, { true, 0, 0xFFFFF }, true, cur);
	EQ(w.fl, kVmin); EQ(w.vm, kVmax);
	w = flipWindow(kMaxOnly, true, kVmin, kVmax, none, true, cur);
	EQ(w.fl, kVmin); EQ(w.vm, kVmax);
	// policy 2 (until 0.1.8): the request into both registers, the pacer's window without one
	w = flipWindow(kLive, true, kVmin, kVmax, tight, true, cur);
	EQ(w.fl, kVmin + 100); EQ(w.vm, kVmin + 400);
	w = flipWindow(kLive, true, kVmin, kVmax, hold, true, cur);
	EQ(w.fl, kVmax); EQ(w.vm, kVmax);
	w = flipWindow(kLive, true, kVmin, kVmax, { true, 5000, 10 }, true, cur);   // min past vmax, max below min
	EQ(w.fl, kVmax); EQ(w.vm, kVmax);
	w = flipWindow(kLive, true, kVmin, kVmax, none, true, cur);
	EQ(w.fl, cur.fl); EQ(w.vm, cur.vm);
	w = flipWindow(kLive, true, kVmin, kVmax, none, false, cur);
	EQ(w.fl, kVmin); EQ(w.vm, kVmax);
	// a fixed mode with VRR forced on: as until 0.1.8 whatever the policy
	for (int p = kFixed; p <= kLive; p++) {
		w = flipWindow(p, false, kVmin, kVmax, tight, true, cur);
		EQ(w.fl, kVmin + 100); EQ(w.vm, kVmin + 400);
		w = flipWindow(p, false, kVmin, kVmax, none, true, cur);
		EQ(w.fl, cur.fl); EQ(w.vm, cur.vm);
	}
	// the pacer: Variable mode only with policy 2, fixed modes always
	CHECK(!pacerRuns(kFixed, true) && !pacerRuns(kMaxOnly, true) && pacerRuns(kLive, true), "pacer in a Variable mode");
	CHECK(pacerRuns(kFixed, false) && pacerRuns(kMaxOnly, false) && pacerRuns(kLive, false), "pacer in a fixed mode");
	// landing
	EQ(flipLandsAt({ kVmin, kVmax }, 100), kVmin);     // armed during the active part: the first decision line past vmin
	EQ(flipLandsAt({ kVmin, kVmax }, 3000), 3000);     // armed while the frame waits past vmin: at once
	EQ(flipLandsAt({ kVmax, kVmax }, 100), kVmax);     // a hold to vmax
	EQ(flipLandsAt({ 2000, 1800 }, 100), 1800);        // never past VMAX
}

// No request, armed anywhere in the frame: with policies 0 and 1 the flip is on the panel no later than vmin or at once.
static void testNoHold()
{
	srand(1);
	for (int i = 0; i < 200000; i++) {
		const Request q = { (rand() & 3) != 0, (uint32_t)rand() % 0x100000u, (uint32_t)rand() % 0x100000u };
		const uint32_t arm = (uint32_t)rand() % kVmax;
		for (int p = kFixed; p <= kMaxOnly; p++) {
			const Window w = flipWindow(p, true, kVmin, kVmax, q, true, { kVmin + 7, kVmax - 7 });
			const uint32_t at = flipLandsAt(w, arm);
			CHECK(at == (arm > kVmin ? (arm < w.vm ? arm : w.vm) : kVmin) && w.fl == kVmin && w.vm >= kVmin && w.vm <= kVmax,
			      "policy %d request %u..%u armed at %u: lands at %u (window %u-%u)", p, q.minExt, q.maxExt, arm, at, w.fl, w.vm);
			if (fails > 20) return;
		}
	}
}

// The frame loop. Times in lines from t = 0; a VBL tick every vmin lines (debug.intelxefb_vrr_vbl 1, tick = the
// panel's shortest frame); WindowServer composites for `composeUs` after the first tick that finds the last flip on the
// panel, then arms the flip (the push right behind it). Frames with no flip end at VMAX (a repeat). Returns the frames
// that reached the panel per second over `seconds`.
static double loop(int policy, Request q, double composeUs, double seconds)
{
	const double compose = composeUs / kLineUs, end = seconds * 1e6 / kLineUs;
	double frameStart = 0, nextTick = 0, armAt = -1, readyAt = -1;
	bool inFlight = false;
	uint32_t shown = 0;
	Window w = { kVmin, kVmax };
	while (frameStart < end) {
		// the frame that started at frameStart ends at a push past FLIPLINE or at VMAX
		const double fEnd = armAt >= 0 ? frameStart + flipLandsAt(w, (uint32_t)(armAt > frameStart ? armAt - frameStart : 0))
		                               : frameStart + w.vm;
		if (readyAt < 0 && !inFlight && nextTick <= fEnd) {   // a tick before the frame ends: WindowServer composes
			while (nextTick < frameStart) nextTick += kVmin;
			readyAt = nextTick + compose; nextTick += kVmin;
		}
		if (readyAt >= 0 && armAt < 0 && readyAt <= fEnd) {   // the flip is armed inside this frame
			armAt = readyAt; readyAt = -1; inFlight = true;
			w = flipWindow(policy, true, kVmin, kVmax, q, false, w);
			continue;   // the push may end this frame earlier
		}
		frameStart = fEnd;
		if (armAt >= 0) { shown++; armAt = -1; inFlight = false; }   // the flip latched at this start of vblank
		while (nextTick < frameStart) nextTick += kVmin;              // ticks spent waiting were skipped
	}
	return shown / seconds;
}

static void testLoop()
{
	const Request full = { true, 0, kVmax - kVmin }, hold = { true, kVmax - kVmin, kVmax - kVmin };
	const Request wild = { true, 1440, 2560 }, tight = { true, 0, 0 };
	struct { const char *name; Request q; } reqs[] = { { "none", { false, 0, 0 } }, { "0..max", full }, { "hold max", hold },
	                                                  { "1440..2560", wild }, { "0..0", tight } };
	for (auto &r : reqs)
		for (int p = kFixed; p <= kLive; p++) {
			const double fps = loop(p, r.q, 1500, 5);
			printf("  request %-11s policy %d: %6.1f fps\n", r.name, p, fps);
			if (p != kLive) CHECK(fps > 175, "request %s policy %d: %.1f fps, want the panel's 180", r.name, p, fps);
		}
	// the old policy with a request for the longest frame: every frame waits for vmax (48 Hz)
	const double old = loop(kLive, hold, 1500, 5);
	CHECK(old > 46 && old < 50, "policy 2 with a hold to vmax: %.1f fps, want the 48 Hz floor", old);
}

int main()
{
	testWindows();
	testNoHold();
	testLoop();
	printf("vrrwindow_test: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
