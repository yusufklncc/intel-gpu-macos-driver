// SPDX-License-Identifier: MIT
// l2flush_test: offline check of xe_l2flush.h (presentcost: debug.intelxe.l2flush_fw, debug.intelxe.l2flush_us).
// c++ -std=c++17 -Wall -Wextra -Werror -I.. -o l2flush_test l2flush_test.cpp && ./l2flush_test
//   1. the writes of each get and put against the counts, one by one
//   2. a fake GT with a GT and a render domain (wake requests, acks that may fail) driven through random interleavings
//      of full gets/puts (IntelXe::forcewake) and GT-only gets/puts (IntelXe::forcewakeGt), with the same control flow as
//      IntelXe.cpp: the GT domain is requested exactly while a reference of either kind is held, render exactly while a
//      full one is, no domain is woken twice or released while held, and a failed get leaves no reference and no request
//   3. the statistics and their text (debug.intelxe.l2flush_us), truncation
#include <stdio.h>
#include <string.h>
#include "xe_l2flush.h"

static int fails, checks;
#define EQ(a, b) do { checks++; const unsigned long long x_ = (unsigned long long)(a), y_ = (unsigned long long)(b); if (x_ != y_) { \
	fails++; printf("FAIL %s:%d: %s = %llu, want %llu\n", __FILE__, __LINE__, #a, x_, y_); } } while (0)
#define HAS(text, needle) do { checks++; if (!strstr(text, needle)) { fails++; \
	printf("FAIL %s:%d: missing \"%s\" in:\n%s\n", __FILE__, __LINE__, needle, text); } } while (0)

// The fake: what the driver has asked for (FORCEWAKE_GT / FORCEWAKE_RENDER kernel bit), and redundant writes counted.
struct Fake {
	bool gtReq = false, renderReq = false;
	int redundant = 0;
	bool failGt = false, failRender = false;   // the next wake of that domain gets no ack
	bool wake(bool render) {
		bool &r = render ? renderReq : gtReq;
		if (r) redundant++;
		r = true;
		bool &f = render ? failRender : failGt;
		const bool ok = !f; f = false;
		return ok;
	}
	void sleep(bool render) { bool &r = render ? renderReq : gtReq; if (!r) redundant++; r = false; }
};
struct Dev { uint32_t full = 0, gt = 0; Fake hw; };

// IntelXe::forcewake(on) for the primary GT, as IntelXe.cpp writes it
static bool fwFull(Dev &d, bool on)
{
	bool ok = true;
	const XeFwRefs refs = { d.full, d.gt };
	if (on) {
		if (!d.full) {
			const unsigned w = xeFwGetFull(refs);
			if (w & kXeFwWakeGt) ok = d.hw.wake(false);
			if (ok && (w & kXeFwWakeRender)) { ok = d.hw.wake(true); if (!ok) d.hw.sleep(true); }
			if (!ok && (xeFwGetFullUndo(refs) & kXeFwSleepGt)) d.hw.sleep(false);
		}
		if (ok) d.full++;
	} else if (d.full && !--d.full) {
		const unsigned w = xeFwPutFull({ d.full, d.gt });
		if (w & kXeFwSleepRender) d.hw.sleep(true);
		if (w & kXeFwSleepGt) d.hw.sleep(false);
	}
	return ok;
}
// IntelXe::forcewakeGt(on)
static bool fwGt(Dev &d, bool on)
{
	bool ok = true;
	if (on) {
		if (xeFwGetGt({ d.full, d.gt }) & kXeFwWakeGt) { ok = d.hw.wake(false); if (!ok) d.hw.sleep(false); }
		if (ok) d.gt++;
	} else if (d.gt) {
		d.gt--;
		if (xeFwPutGt({ d.full, d.gt }) & kXeFwSleepGt) d.hw.sleep(false);
	}
	return ok;
}
static void invariants(const Dev &d, int line)
{
	checks += 3;
	if (d.hw.gtReq != (d.full + d.gt > 0)) { fails++; printf("FAIL line %d: GT requested %d with full %u gt %u\n", line, d.hw.gtReq, d.full, d.gt); }
	if (d.hw.renderReq != (d.full > 0)) { fails++; printf("FAIL line %d: render requested %d with full %u\n", line, d.hw.renderReq, d.full); }
	if (d.hw.redundant) { fails++; printf("FAIL line %d: %d redundant forcewake writes\n", line, d.hw.redundant); }
}

int main()
{
	// 1. one by one
	EQ(xeFwGetFull({ 0, 0 }), kXeFwWakeGt | kXeFwWakeRender);
	EQ(xeFwGetFull({ 0, 1 }), kXeFwWakeRender);       // the flush holds GT: only render
	EQ(xeFwGetFull({ 2, 0 }), 0);
	EQ(xeFwGetGt({ 0, 0 }), kXeFwWakeGt);
	EQ(xeFwGetGt({ 1, 0 }), 0);                       // a full reference holds GT already
	EQ(xeFwGetGt({ 0, 3 }), 0);
	EQ(xeFwGetFullUndo({ 0, 0 }), kXeFwSleepRender | kXeFwSleepGt);
	EQ(xeFwGetFullUndo({ 0, 1 }), kXeFwSleepRender);  // GT stays for the flush
	EQ(xeFwPutFull({ 0, 0 }), kXeFwSleepRender | kXeFwSleepGt);
	EQ(xeFwPutFull({ 0, 1 }), kXeFwSleepRender);
	EQ(xeFwPutFull({ 1, 0 }), 0);
	EQ(xeFwPutGt({ 0, 0 }), kXeFwSleepGt);
	EQ(xeFwPutGt({ 1, 0 }), 0);                       // render users keep GT
	EQ(xeFwPutGt({ 0, 2 }), 0);

	// the flush alone, as l2flush_fw 1 on an idle device: one GT wake, one GT release, render never touched
	{
		Dev d;
		EQ(fwGt(d, true), 1); EQ(d.hw.gtReq, 1); EQ(d.hw.renderReq, 0);
		EQ(fwGt(d, false), 1); EQ(d.hw.gtReq, 0);
		invariants(d, __LINE__);
	}
	// a flush during an ioctl's full reference: nothing written by the flush; the ioctl's put then releases both
	{
		Dev d;
		fwFull(d, true); fwGt(d, true); fwGt(d, false);
		EQ(d.hw.gtReq, 1); EQ(d.hw.renderReq, 1);
		fwFull(d, false);
		invariants(d, __LINE__);
	}
	// a full get during a flush: render only; the full put leaves GT to the flush, whose put releases it
	{
		Dev d;
		fwGt(d, true); fwFull(d, true);
		EQ(d.hw.renderReq, 1);
		fwFull(d, false); EQ(d.hw.gtReq, 1); EQ(d.hw.renderReq, 0);
		fwGt(d, false);
		invariants(d, __LINE__);
	}
	// failures: a render wake without ack during a flush keeps the flush's GT; a GT wake without ack leaves nothing
	{
		Dev d;
		fwGt(d, true);
		d.hw.failRender = true;
		EQ(fwFull(d, true), 0); EQ(d.full, 0); EQ(d.hw.gtReq, 1); EQ(d.hw.renderReq, 0);
		fwGt(d, false);
		invariants(d, __LINE__);
		d.hw.failGt = true;
		EQ(fwGt(d, true), 0); EQ(d.gt, 0);
		invariants(d, __LINE__);
		d.hw.failGt = true;
		EQ(fwFull(d, true), 0); EQ(d.full, 0);
		invariants(d, __LINE__);
	}

	// 2. random interleavings (puts only of what is held, as the callers pair them), with occasional missing acks
	for (unsigned seed = 1; seed <= 20; seed++) {
		Dev d;
		unsigned lcg = seed * 2654435761u;
		for (int step = 0; step < 5000; step++) {
			lcg = lcg * 1103515245u + 12345u;
			const unsigned r = (lcg >> 16) % 100;
			if (r < 3) d.hw.failGt = true;
			else if (r < 6) d.hw.failRender = true;
			else if (r < 30) fwFull(d, true);
			else if (r < 55) fwFull(d, false);
			else if (r < 80) fwGt(d, true);
			else fwGt(d, false);
			invariants(d, __LINE__);
			if (fails > 20) break;
		}
		while (d.full) fwFull(d, false);
		while (d.gt) fwGt(d, false);
		invariants(d, __LINE__);
		EQ(d.hw.gtReq, 0); EQ(d.hw.renderReq, 0);
	}

	// 3. statistics and text
	XeL2Stat s = {};
	char b[320];
	EQ(xeL2StatFormat(b, sizeof b, s) > 0, 1);
	HAS(b, "n 0 fail 0 gt_only 0 | wake avg 0 max 0 | inval avg 0 max 0 | release avg 0 max 0 | total avg 0 max 0");
	const uint64_t a[4] = { 40, 200, 20, 260 }, c[4] = { 0, 100, 0, 100 }, f[4] = { 50000, 0, 0, 50000 };
	xeL2StatAdd(s, a, true, false);
	xeL2StatAdd(s, c, true, true);
	xeL2StatAdd(s, f, false, true);
	EQ(s.n, 3); EQ(s.fail, 1); EQ(s.gtOnly, 2);
	xeL2StatFormat(b, sizeof b, s);
	HAS(b, "n 3 fail 1 gt_only 2");
	HAS(b, "wake avg 16680 max 50000");
	HAS(b, "inval avg 100 max 200");
	HAS(b, "release avg 6 max 20");
	HAS(b, "total avg 16786 max 50000");
	char small[16];
	memset(small, 'x', sizeof small);
	EQ(xeL2StatFormat(small, sizeof small, s), sizeof small - 1);
	EQ(strlen(small), sizeof small - 1);
	char one[1] = { 'x' };
	EQ(xeL2StatFormat(one, 1, s), 0);
	EQ(one[0], 0);

	printf("l2flush_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
