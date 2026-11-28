// SPDX-License-Identifier: MIT
// pacing_test: offline check of IntelXeFBPacing.h (debug.intelxefb_pacing), no GPU needed: the rates, the source names,
// the latency samples and the text a report carries, for a healthy 180 Hz pipe and for the 60 fps report (#1).
// c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o pacing_test pacing_test.cpp && ./pacing_test
#include <stdio.h>
#include <string.h>
#include "IntelXeFBPacing.h"

using namespace intelxepace;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)
#define EQ(a, b) CHECK((uint64_t)(a) == (uint64_t)(b), "%s = %llu, want %llu", #a, (unsigned long long)(a), (unsigned long long)(b))
#define HAS(text, needle) CHECK(strstr(text, needle) != nullptr, "missing \"%s\" in:\n%s", needle, text)

static void testRates()
{
	EQ(rateMilliHz(180, 1000000000ull), 180000);             // 180 events in 1 s
	EQ(rateMilliHz(301, 5000000000ull), 60200);              // the report: +301 frames in 5 s
	EQ(rateMilliHz(0, 1000000000ull), 0);
	EQ(rateMilliHz(5, 0), 0);                                // no time: no rate
	EQ(rateMilliHz(5, 999), 0);                              // under a microsecond
	EQ(rateMilliHz(180ull * 86400 * 30, 86400ull * 30 * 1000000000ull), 180000);   // a month at 180 Hz, no overflow
	EQ(milliHzFromFrameNs(5555555), 180000);
	EQ(milliHzFromFrameNs(16666667), 59999);
	EQ(milliHzFromFrameNs(0), 0);
}

static void testSource()
{
	EQ(source(false, true), kSrcIrq);
	EQ(source(false, false), kSrcPoll);
	EQ(source(true, true), kSrcVrrIrq);
	EQ(source(true, false), kSrcVrrPoll);
	CHECK(!strcmp(sourceName(kSrcIrq), "vblank interrupt"), "%s", sourceName(kSrcIrq));
	CHECK(!strcmp(sourceName(kSrcPoll), "polling timer (frame counter)"), "%s", sourceName(kSrcPoll));
}

static void testLat()
{
	Lat l = {};
	EQ(l.avg(), 0);
	l.add(50); l.add(150); l.add(100);
	EQ(l.n, 3); EQ(l.avg(), 100); EQ(l.max, 150);
}

static Snapshot base180()
{
	Snapshot s = {};
	s.src = kSrcIrq; s.pipe = 0; s.frameNs = 5555555; s.modeMilliHz = 180000; s.flipWaitUs = 6944; s.vblLocked = true; s.usSinceVbl = 1200;
	s.baseWhy = "resume"; s.resumes = 1; s.suspends = 1;
	s.base.ns = 1000000000ull; s.now.ns = 6000000000ull;   // 5 s
	s.base.frame = 1000; s.now.frame = 1900;               // 900 frames: 180 Hz
	s.base.irqVbl[0] = 50; s.now.irqVbl[0] = 950;
	s.base.irqCalls = 60; s.now.irqCalls = 960;
	s.base.runs = 10; s.now.runs = 910; s.base.kicks = 10; s.now.kicks = 905;
	s.slot[0] = { true, true, "IOFramebuffer" };   // IOFramebuffer registers with its own class's name
	s.slot[1] = { true, true, "NMXDisplayPipe" };
	s.base.vblCalls[0] = 7; s.now.vblCalls[0] = 907; s.base.vblCalls[1] = 7; s.now.vblCalls[1] = 907;
	s.base.flips = 100; s.now.flips = 1000;
	s.cbLate.add(40); s.cbLate.add(60);
	s.flipSeen.add(45); s.flipSeen.add(55);
	return s;
}

static void testFormatHealthy()
{
	const Snapshot s = base180();
	char b[2048];
	const int n = format(b, sizeof b, s);
	CHECK(n > 0 && (size_t)n < sizeof b && strlen(b) == (size_t)n, "length %d strlen %zu", n, strlen(b));
	HAS(b, "source: vblank interrupt, pipe A, period 5555555 ns (180.000 Hz), mode 180.000 Hz, flip wait 6944 us, timestamps locked");
	HAS(b, "since resume (5000 ms ago; 1 resumes, 1 suspends): pipe frames 900 (180.000 Hz)");
	HAS(b, "vblank irqs per pipe: A 900 (180.000 Hz) B 0 (0.000 Hz)");
	HAS(b, "display irqs 900; total A 950");
	HAS(b, "vbl thread: 900 runs, 895 from the interrupt, 5 from the timer; interrupt fallbacks to polling 0\n");
	HAS(b, "vbl client 0 IOFramebuffer: on, 900 calls (180.000 Hz)");
	HAS(b, "vbl client 1 NMXDisplayPipe: on, 900 calls (180.000 Hz)");
	CHECK(!strstr(b, "vbl client 2"), "an empty slot is not listed");
	HAS(b, "vbl calls after the start of vblank: 2, avg 50 us, max 60 us");
	HAS(b, "flips 900 (180.000 Hz), late 0; seen after the start of vblank: avg 50 us, max 55 us");
	HAS(b, "VBL multiplier (vblm) writes 0, last 0x0");
}

// What the diagnostics would show for each cause of a 60 fps desktop on a 180 Hz pipe
static void testFormatCauses()
{
	char b[2048];
	{   // the display pipe's VBL client switched off after the wake: IOFramebuffer still at 180 Hz, the pipe gets nothing
		Snapshot s = base180();
		s.slot[1].on = false; s.now.vblCalls[1] = s.base.vblCalls[1];
		s.now.flips = s.base.flips + 301;
		format(b, sizeof b, s);
		HAS(b, "vbl client 1 NMXDisplayPipe: OFF, 0 calls (0.000 Hz)");
		HAS(b, "flips 301 (60.200 Hz)");
	}
	{   // no vblank interrupt after the wake: polling, and when it happened
		Snapshot s = base180();
		s.src = kSrcPoll; s.now.irqVbl[0] = s.base.irqVbl[0]; s.now.kicks = s.base.kicks; s.irqFallbacks = 1; s.irqFallbackAgoMs = 4900;
		format(b, sizeof b, s);
		HAS(b, "source: polling timer (frame counter)");
		HAS(b, "A 0 (0.000 Hz)");
		HAS(b, "900 runs, 0 from the interrupt, 900 from the timer; interrupt fallbacks to polling 1 (last 4900 ms ago)");
	}
	{   // IOGraphics told to report a third of the refresh
		Snapshot s = base180();
		s.vblmWrites = 1; s.vblm = 3u << 16;
		format(b, sizeof b, s);
		HAS(b, "VBL multiplier (vblm) writes 1, last 0x30000");
	}
	{   // the pipe itself at 60 Hz (a restore at the wrong timing): the period and the frame rate disagree
		Snapshot s = base180();
		s.now.frame = s.base.frame + 300;
		format(b, sizeof b, s);
		HAS(b, "period 5555555 ns (180.000 Hz)");
		HAS(b, "pipe frames 300 (60.000 Hz)");
	}
}

static void testTruncation()
{
	const Snapshot s = base180();
	char b[64];
	memset(b, 'x', sizeof b);
	const int n = format(b, sizeof b, s);
	EQ(n, sizeof b - 1);
	EQ(strlen(b), sizeof b - 1);
	char z[1] = { 'x' };
	EQ(format(z, 1, s), 0);
	EQ(z[0], 0);
}

int main()
{
	testRates();
	testSource();
	testLat();
	testFormatHealthy();
	testFormatCauses();
	testTruncation();
	printf("pacing_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
