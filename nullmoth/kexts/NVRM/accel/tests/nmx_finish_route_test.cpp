// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// nmx_finish_route_test: offline check of nmx_finish_route.h (debug.nmxaccel_finish_direct, presentcost), no GPU.
// c++ -std=c++17 -Wall -Wextra -Werror -I.. -o nmx_finish_route_test nmx_finish_route_test.cpp && ./nmx_finish_route_test
//   1. a stale completion is ignored whatever the knob
//   2. knob 0 (default) and any value but 1: every completion goes to the worker, as before presentcost
//   3. knob 1: only a flip to a slot (kind 2) on the panel (status 0) with nothing queued is finished directly; late (-1),
//      aborted (-2), stopped (-3), homes (kind 3) and a queued frame go to the worker
//   4. a model of the worker's state (busy, next) through a frame stream with presents that queue: a direct finish never
//      happens with a frame queued, always leaves the worker free, and every presented frame is finished exactly once
#include <stdio.h>
#include "nmx_finish_route.h"

static int fails, checks;
#define EQ(a, b) do { checks++; const long long x_ = (long long)(a), y_ = (long long)(b); if (x_ != y_) { fails++; \
	printf("FAIL %s:%d: %s = %lld, want %lld\n", __FILE__, __LINE__, #a, x_, y_); } } while (0)

int main()
{
	const int statuses[] = { 0, -1, -2, -3 }, kinds[] = { 2, 3 }, knobs[] = { 0, 1, 2, -1 };
	// 1-3: every input
	for (int mine = 0; mine < 2; mine++)
		for (int st : statuses)
			for (int kind : kinds)
				for (int q = 0; q < 2; q++)
					for (int knob : knobs) {
						const NmxFinishRoute r = nmxFinishRoute(mine, st, kind, q, knob);
						const bool direct = mine && knob == 1 && st == 0 && kind == 2 && !q;
						EQ(r, !mine ? kNmxFinIgnore : direct ? kNmxFinDirect : kNmxFinWorker);
						if (q) EQ(r == kNmxFinDirect, 0);
						if (knob != 1) EQ(r == kNmxFinDirect, 0);
					}
	EQ(nmxFinishRoute(true, 0, 2, false, 1), kNmxFinDirect);
	EQ(nmxFinishRoute(true, 0, 2, false, 0), kNmxFinWorker);
	EQ(nmxFinishRoute(false, 0, 2, false, 1), kNmxFinIgnore);

	// 4: the worker's state as nvrm-accel.cpp keeps it under gNmxAsLock. Each step either presents (WindowServer; the
	// present queues when the worker is busy, replacing an older queued frame, which is then dropped) or completes the flip
	// in flight (IntelXeFB). Finishing takes the queued frame over (busy stays) or frees the worker.
	for (int knob = 0; knob < 2; knob++) {
		bool busy = false, inflight = false;
		int next = 0, cur = 0, seq = 0, finished = 0, dropped = 0, presented = 0, directs = 0, worker = 0;
		unsigned lcg = 12345;
		for (int step = 0; step < 20000; step++) {
			lcg = lcg * 1103515245u + 12345u;
			const unsigned roll = (lcg >> 16) % 10;
			if (roll < 4) {   // present
				presented++; seq++;
				if (!busy) { busy = true; cur = seq; inflight = true; }
				else { if (next) dropped++; next = seq; }
			} else if (inflight) {   // the flip of cur lands; status 0 mostly, sometimes late
				const int st = roll == 9 ? -1 : 0;
				const NmxFinishRoute r = nmxFinishRoute(true, st, 2, next != 0, knob);
				EQ(r == kNmxFinIgnore, 0);
				if (r == kNmxFinDirect) { EQ(next, 0); directs++; }
				else worker++;
				finished++; cur = 0;
				if (next) { cur = next; next = 0; inflight = true; }   // the worker presents the queued frame
				else { busy = false; inflight = false; }
				if (r == kNmxFinDirect) EQ(busy, 0);
			}
		}
		const int pending = (cur ? 1 : 0) + (next ? 1 : 0);
		EQ(finished + dropped + pending, presented);   // every frame finished once, dropped or still pending
		if (knob == 0) EQ(directs, 0);
		else { EQ(directs > 0, 1); EQ(worker > 0, 1); }
	}

	printf("nmx_finish_route_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
