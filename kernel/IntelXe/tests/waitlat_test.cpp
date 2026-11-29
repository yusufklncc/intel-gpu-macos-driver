// SPDX-License-Identifier: MIT
// waitlat_test: offline check of xe_waitlat.h (dispatchlat), no GPU needed.
//   - xeSpinUntil: no poll with the knob off, a poll-only wait (timeout 0) or a deadline already past; the poll ends at
//     min(now + knob, the wait's deadline); the knob is capped at kXeSpinMaxUs
//   - xeSpinMet: WAIT_ALL needs every fence, otherwise one; no fence never meets
//   - xeIrqFilterWanted / xeIrqWakeActive: the plain interrupt source unless asked for, -intelxe_noirqfilter wins,
//     irq_wake only with the filter
//   - xeJtIrqFor: a wake between the end-of-job store and the interrupt stamp moves the interrupt to the wake, across the
//     32-bit RING_TIMESTAMP wrap too; any other order is left as it was (jtCollect then skips it as before)
// c++ -std=c++17 -Wall -Wextra -I.. -o waitlat_test waitlat_test.cpp && ./waitlat_test
#include <stdio.h>
#include <stdlib.h>
#include "xe_waitlat.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

int main() {
	const uint64_t now = 5000000000ull;
	CHECK(xeSpinUntil(now, 0, (int64_t)now + 1000000) == 0, "knob 0 polls");
	CHECK(xeSpinUntil(now, -5, (int64_t)now + 1000000) == 0, "negative knob polls");
	CHECK(xeSpinUntil(now, 50, 0) == 0, "a timeout-0 wait polls");
	CHECK(xeSpinUntil(now, 50, (int64_t)now) == 0, "a deadline now polls");
	CHECK(xeSpinUntil(now, 50, (int64_t)now - 1) == 0, "a past deadline polls");
	CHECK(xeSpinUntil(now, 50, INT64_MAX) == now + 50000, "50 us: %llu", (unsigned long long)xeSpinUntil(now, 50, INT64_MAX));
	CHECK(xeSpinUntil(now, 50, (int64_t)now + 20000) == now + 20000, "the wait's own deadline first");
	CHECK(xeSpinUntil(now, 1000000, INT64_MAX) == now + (uint64_t)kXeSpinMaxUs * 1000, "the ceiling");
	srandom(7);
	for (int r = 0; r < 100000; r++) {
		const uint64_t t = (uint64_t)random() * 1000 + 1;
		const int us = (int)(random() % 3000) - 500;
		const int64_t dl = random() % 4 ? (int64_t)(t + (uint64_t)(random() % 2000000)) - 1000000 : INT64_MAX;
		const uint64_t e = xeSpinUntil(t, us, dl);
		if (us <= 0 || dl <= 0 || (uint64_t)dl <= t) { CHECK(e == 0, "r %d: polls", r); continue; }
		CHECK(e > t && e <= (uint64_t)dl && e <= t + (uint64_t)kXeSpinMaxUs * 1000 && e - t <= (uint64_t)us * 1000,
			"r %d: t %llu us %d dl %lld -> %llu", r, (unsigned long long)t, us, (long long)dl, (unsigned long long)e);
	}

	CHECK(!xeSpinMet(0, 0, true) && !xeSpinMet(0, 0, false), "no fence");
	for (uint32_t n = 1; n <= kXeSpinMaxFences; n++)
		for (uint32_t s = 0; s <= n; s++) {
			CHECK(xeSpinMet(s, n, true) == (s == n), "all %u/%u", s, n);
			CHECK(xeSpinMet(s, n, false) == (s > 0), "any %u/%u", s, n);
		}

	// d: the end-of-job store, then the interrupt stamp irq; a poll that saw the seqno wakes in between
	CHECK(xeJtIrqFor(100, 200, 150) == 150, "polled wake");
	CHECK(xeJtIrqFor(100, 200, 100) == 100, "polled wake at the store");
	CHECK(xeJtIrqFor(100, 200, 250) == 200, "woken by the interrupt");
	CHECK(xeJtIrqFor(100, 200, 200) == 200, "woken at the interrupt");
	CHECK(xeJtIrqFor(100, 200, 50) == 200, "wake before the store: left (skipped as out of order)");
	CHECK(xeJtIrqFor(0xfffffff0u, 0x20u, 0x5u) == 0x5u, "polled wake across the wrap");
	CHECK(xeJtIrqFor(0xfffffff0u, 0x20u, 0xfffffff8u) == 0xfffffff8u, "polled wake before the wrap");
	CHECK(xeJtIrqFor(0xfffffff0u, 0x20u, 0x30u) == 0x20u, "interrupt wake across the wrap");
	for (int r = 0; r < 100000; r++) {
		const uint32_t d = (uint32_t)random() ^ (uint32_t)random() << 16, a = (uint32_t)(random() % 100000), b = (uint32_t)(random() % 100000);
		const uint32_t irq = d + a, wake = d + b, got = xeJtIrqFor(d, irq, wake);
		CHECK(got == (b < a ? wake : irq), "r %d: d %u a %u b %u -> %u", r, d, a, b, got);
		// the bins jtCollect makes from it stay non-negative
		CHECK((int32_t)(got - d) >= 0 && (int32_t)(wake - got) >= 0, "r %d: negative bin", r);
	}
	// the interrupt source: plain by default, the filter on request (boot-arg or NVRAM '1'), -intelxe_noirqfilter wins
	CHECK(!xeIrqFilterWanted(false, false, nullptr), "default: the plain source");
	CHECK(xeIrqFilterWanted(true, false, nullptr), "-intelxe_irqfilter: the filter source");
	CHECK(xeIrqFilterWanted(false, false, "1"), "NVRAM intelxe-irqfilter=1: the filter source");
	CHECK(!xeIrqFilterWanted(false, false, "0") && !xeIrqFilterWanted(false, false, ""), "NVRAM 0 or empty: plain");
	CHECK(!xeIrqFilterWanted(true, true, "1") && !xeIrqFilterWanted(false, true, nullptr), "-intelxe_noirqfilter wins");
	CHECK(!xeIrqWakeActive(1, false) && !xeIrqWakeActive(0, false), "irq_wake without the filter source: no effect");
	CHECK(xeIrqWakeActive(1, true) && !xeIrqWakeActive(0, true), "irq_wake with the filter source");
	printf("waitlat_test: %d checks, %d failures\n", checks, fails);
	return fails != 0;
}
