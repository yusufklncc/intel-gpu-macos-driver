// SPDX-License-Identifier: MIT
// ggttwa_test: offline check of xe_ggttwa.h (Wa_22019338487), no GPU needed.
//   - xeGgttWaRule: BMG-G21's primary GT (graphics 20.01) every 1100 writes on GMD_ID 0xd8c; LNL's media GT (media
//     20.00) every 63 on 0x380000 + 0xd8c; media 30.00 only at A0..A3 and not as a VF; graphics 20.02 (G31), 20.04,
//     12.xx and media 13.01 nothing; the primary GT first when both apply
//   - xeGgttWaTick: the dummy write after exactly every Nth entry write (1100, 63, 1), the count wraps to 0 there and
//     never reaches N; off (0) leaves the count where it was and makes no dummy write; against a literal model of
//     ggtt_update_access_counter over random runs with the knob toggled
// c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o ggttwa_test ggttwa_test.cpp && ./ggttwa_test
#include <stdio.h>
#include <stdlib.h>
#include "xe_ggttwa.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

// xe_ggtt.c:184-215 as written: the Linux counter (pt_ops without the WA: no counter at all)
struct LinuxModel {
	unsigned int access_count = 0;
	bool tick(unsigned int max) {
		if (!max) return false;
		if ((++access_count % max) == 0) {
			access_count = 0;
			return true;
		}
		return false;
	}
};

int main() {
	// the rule
	XeGgttWaRule r = xeGgttWaRule(2001, 1301, 0, true, false);
	CHECK(r.every == 1100 && r.gtBase == 0, "BMG-G21: %u at 0x%x", r.every, r.gtBase);
	CHECK(r.gtBase + kXeGgttWaGmdId == 0xd8c, "the primary GT's GMD_ID");
	r = xeGgttWaRule(2001, 1301, 0, true, true);
	CHECK(r.every == 0, "BMG as a VF: off");
	r = xeGgttWaRule(2002, 1301, 0, true, false);
	CHECK(r.every == 0, "graphics 20.02 (G31): off");
	r = xeGgttWaRule(2004, 2000, 0, true, false);
	CHECK(r.every == 63 && r.gtBase == 0x380000, "LNL: %u at 0x%x", r.every, r.gtBase);
	CHECK(r.gtBase + kXeGgttWaGmdId == 0x380d8c, "the media GT's GMD_ID");
	r = xeGgttWaRule(2004, 2000, 0, true, true);
	CHECK(r.every == 63, "LNL's rule has no VF exclusion");
	r = xeGgttWaRule(2004, 2000, 0, false, false);
	CHECK(r.every == 0, "no media GT: off");
	for (uint32_t rev = 0; rev < 12; rev++) {
		r = xeGgttWaRule(3000, 3000, rev, true, false);
		CHECK(r.every == (rev < 4 ? 63u : 0u), "media 30.00 revid %u: %u", rev, r.every);
		CHECK(xeGgttWaRule(3000, 3000, rev, true, true).every == 0, "media 30.00 revid %u as a VF", rev);
	}
	CHECK(xeGgttWaRule(3000, 3002, 0, true, false).every == 0, "media 30.02: off");
	CHECK(xeGgttWaRule(1255, 1255, 0, false, false).every == 0, "DG2: off");
	CHECK(xeGgttWaRule(1270, 1300, 0, true, false).every == 0, "MTL: off");
	CHECK(xeGgttWaRule(0, 0, 0, false, false).every == 0, "GMD_ID unread: off");
	CHECK(xeGgttWaRule(102555, 102555, 63, true, false).every == 0, "GMD_ID all ones (card gone): off");
	r = xeGgttWaRule(2001, 2000, 0, true, false);
	CHECK(r.every == 1100 && r.gtBase == 0, "both: the primary GT first");

	// every Nth write, the wrap
	static const uint32_t kEvery[] = { 1100u, 63u, 1u, 2u };
	for (uint32_t every : kEvery) {
		XeGgttWaCount c = {};
		uint64_t lastDummy = 0;
		bool ok = true;
		for (uint64_t w = 1; w <= 5 * (uint64_t)every + 7; w++) {
			const bool d = xeGgttWaTick(&c, every);
			if (d != (w % every == 0)) ok = false;
			if (d) {
				if (lastDummy && w - lastDummy != every) ok = false;
				lastDummy = w;
				if (c.count != 0) ok = false;   // wrapped to 0 at the dummy write
			}
			if (c.count >= every) ok = false;   // never reaches N
		}
		CHECK(ok, "every %u: the dummy write at exactly every Nth write", every);
		const uint64_t n = 5ull * every + 7;
		CHECK(c.writes == n && c.dummies == n / every && c.count == 7 % every, "every %u: writes %llu dummies %llu count %u",
			every, (unsigned long long)c.writes, (unsigned long long)c.dummies, c.count);
	}
	{   // 1100: the 1100th write is the first dummy, the 1099th is not
		XeGgttWaCount c = {};
		for (int i = 0; i < 1099; i++) CHECK(!xeGgttWaTick(&c, 1100), "write %d", i + 1);
		CHECK(c.count == 1099, "count %u", c.count);
		CHECK(xeGgttWaTick(&c, 1100), "write 1100");
		CHECK(c.count == 0 && c.dummies == 1, "wrapped: count %u", c.count);
		CHECK(!xeGgttWaTick(&c, 1100) && c.count == 1, "write 1101");
	}
	{   // off: counted as writes, no dummy, count kept; on again continues the same cycle
		XeGgttWaCount c = {};
		for (int i = 0; i < 1000; i++) xeGgttWaTick(&c, 1100);
		for (int i = 0; i < 5000; i++) CHECK(!xeGgttWaTick(&c, 0), "off: write %d", i);
		CHECK(c.count == 1000 && c.writes == 6000 && c.dummies == 0, "off: count %u writes %llu", c.count,
			(unsigned long long)c.writes);
		for (int i = 0; i < 99; i++) CHECK(!xeGgttWaTick(&c, 1100), "on again: write %d", i);
		CHECK(xeGgttWaTick(&c, 1100) && c.count == 0, "on again: the 1100th counted write");
	}

	// against Linux's counter, random runs and knob flips
	srandom(22019338);
	for (int run = 0; run < 200; run++) {
		XeGgttWaCount c = {};
		LinuxModel l;
		uint64_t dummies = 0, writes = 0;
		bool on = true, same = true;
		const uint32_t every = run % 2 ? 1100 : 63;
		for (int seg = 0; seg < 50; seg++) {
			const int n = (int)(random() % 5000);
			for (int i = 0; i < n; i++) {
				const bool a = xeGgttWaTick(&c, on ? every : 0), b = l.tick(on ? every : 0);
				writes++;
				dummies += b;
				if (a != b || c.count != l.access_count) same = false;
			}
			if (random() % 4 == 0) on = !on;
		}
		CHECK(same, "run %d: differs from ggtt_update_access_counter", run);
		CHECK(c.writes == writes && c.dummies == dummies, "run %d: writes %llu/%llu dummies %llu/%llu", run,
			(unsigned long long)c.writes, (unsigned long long)writes, (unsigned long long)c.dummies,
			(unsigned long long)dummies);
	}
	{   // a long run: the count wraps at N every time, dummies = writes / N
		XeGgttWaCount c = {};
		const uint64_t n = 50000000ull;
		for (uint64_t w = 0; w < n; w++) if (xeGgttWaTick(&c, 1100) && c.count) break;
		CHECK(c.writes == n && c.dummies == n / 1100 && c.count == n % 1100, "long run: writes %llu dummies %llu count %u",
			(unsigned long long)c.writes, (unsigned long long)c.dummies, c.count);
	}

	printf("ggttwa_test: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
