// SPDX-License-Identifier: MIT
// catdiag_test: offline check of the CAT dump timeline's pure parts (xe_catdiag.h), no GPU needed.
//   1. a ring keeps the last 2^k records: older indices are gone, newer ones read back as written, across many wraps
//   2. xeDiagFrom: the first record at or after a time, against a linear search; xeDiagLastN: the n-th newest match
//   3. the merge of four rings yields every record of their ranges once, in time order, against a sorted reference
//   4. xeDiagTlbDoneMark / xeDiagTlbDoneAt: a DONE for s times every seqno since the last one (in order completion),
//      no more than the table holds, and across the 32-bit seqno wrap; an overwritten or never answered seqno reads 0
//   5. the operation dword's names (MAKE_INVAL_OP: type, mode, FLUSH_CACHE) for the dwords the driver sends
//   6. xeDiagRelUs: signed microseconds
//   7. concurrency: two writers and a reader on one ring; every record the reader accepts is one a writer wrote whole,
//      and every record put is either readable once written or counted as dropped (its slot was being written)
// c++ -std=c++17 -O2 -Wall -Wextra -pthread -I.. -o catdiag_test catdiag_test.cpp && ./catdiag_test
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>
#include "xe_catdiag.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

static XeDiagEv mk(uint64_t ns, uint32_t tag, uint16_t kind = 1) {
	XeDiagEv e = {};
	e.ns = ns;
	e.a = tag * 3ull;
	e.b = ~(uint64_t)tag;
	e.x = tag ^ 0x5a5a5a5aull;
	e.c = tag;
	e.d = tag + 1;
	e.e = tag + 2;
	e.pid = (int32_t)tag;
	e.kind = kind;
	e.flags = (uint16_t)tag;
	return e;
}
static bool whole(const XeDiagEv &e) {   // every field derived from c, as mk writes them
	const uint32_t t = e.c;
	return e.a == t * 3ull && e.b == ~(uint64_t)t && e.x == (t ^ 0x5a5a5a5aull) && e.d == t + 1 && e.e == t + 2 &&
		e.pid == (int32_t)t && e.flags == (uint16_t)t;
}

int main() {
	srand(12345);
	// 1. ring contents across wraps
	{
		static XeDiagEv ev[64];
		XeDiagRing r = {0, 63, ev, 0};
		for (uint32_t n = 0; n < 1000; n++) {
			xeDiagPut(r, mk(1000 + n * 10, n));
			const uint32_t h = xeDiagHead(r), old = xeDiagOldest(r, h);
			CHECK(h == n + 1, "head %u after %u puts", h, n + 1);
			CHECK(old == (h > 64 ? h - 64 : 0), "oldest %u head %u", old, h);
			XeDiagEv e;
			if (n % 97 == 0)
				for (uint32_t i = 0; i < h; i++) {
					const bool got = xeDiagGet(r, i, &e);
					CHECK(got == (i >= old), "index %u (oldest %u) readable %d", i, old, got);
					if (got) CHECK(e.c == i && e.ns == 1000 + i * 10ull && whole(e) && e.seq == i + 1, "index %u content", i);
				}
		}
	}
	// 2. xeDiagFrom and xeDiagLastN
	{
		static XeDiagEv ev[128];
		XeDiagRing r = {0, 127, ev, 0};
		std::vector<uint64_t> t;
		uint64_t now = 5000;
		for (uint32_t n = 0; n < 300; n++) {
			now += (uint64_t)(rand() % 50);   // equal times too
			t.push_back(now);
			xeDiagPut(r, mk(now, n, (uint16_t)(1 + n % 3)));
		}
		const uint32_t h = xeDiagHead(r), old = xeDiagOldest(r, h);
		for (int k = 0; k < 2000; k++) {
			const uint64_t lo = 4000 + (uint64_t)(rand() % 9000);
			uint32_t want = h;
			for (uint32_t i = old; i < h; i++)
				if (t[i] >= lo) {
					want = i;
					break;
				}
			const uint32_t got = xeDiagFrom(r, h, lo);
			CHECK(got == want, "from(%llu) = %u, want %u", (unsigned long long)lo, got, want);
		}
		for (uint32_t n = 1; n <= 200; n += 7)
			for (uint16_t kind = 1; kind <= 3; kind++) {
				uint32_t want = h, found = 0;
				for (uint32_t i = h; i > old && found < n; i--)
					if (1 + (i - 1) % 3 == kind) {
						want = i - 1;
						found++;
					}
				const uint32_t got = xeDiagLastN(r, h, n, [&](const XeDiagEv &e) { return e.kind == kind; });
				CHECK(got == want, "lastN(%u, kind %u) = %u, want %u", n, kind, got, want);
			}
		CHECK(xeDiagLastN(r, h, 4, [](const XeDiagEv &) { return false; }) == h, "lastN without a match: head");
		CHECK(xeDiagFrom(r, h, ~0ull) == h, "from after the newest: head");
	}
	// 3. merge of four rings
	for (int round = 0; round < 50; round++) {
		static XeDiagEv e0[64], e1[32], e2[128], e3[16];
		XeDiagRing r[4] = {{0, 63, e0, 0}, {0, 31, e1, 0}, {0, 127, e2, 0}, {0, 15, e3, 0}};
		memset(e0, 0, sizeof(e0));
		memset(e1, 0, sizeof(e1));
		memset(e2, 0, sizeof(e2));
		memset(e3, 0, sizeof(e3));
		uint64_t now = 100;
		uint32_t tag = 0;
		for (int n = 0; n < 400; n++) {
			now += (uint64_t)(rand() % 20);
			xeDiagPut(r[rand() % 4], mk(now, tag++));
		}
		const uint64_t lo = 100 + (uint64_t)(rand() % (int)(now - 100 + 1));
		const XeDiagRing *rp[4] = {&r[0], &r[1], &r[2], &r[3]};
		uint32_t from[4], to[4];
		std::vector<std::pair<uint64_t, uint32_t>> ref;   // (ns, ring << 24 | index): every record in range
		for (uint32_t k = 0; k < 4; k++) {
			to[k] = xeDiagHead(r[k]);
			from[k] = xeDiagFrom(r[k], to[k], lo);
			XeDiagEv e;
			for (uint32_t i = from[k]; i < to[k]; i++)
				if (xeDiagGet(r[k], i, &e)) ref.push_back({e.ns, k << 24 | i});
		}
		std::stable_sort(ref.begin(), ref.end(), [](const auto &x, const auto &y) {
			return x.first != y.first ? x.first < y.first : (x.second >> 24) < (y.second >> 24);
		});
		XeDiagMerge m;
		xeDiagMergeInit(m, rp, from, to, 4);
		XeDiagEv e;
		uint32_t k, n = 0;
		uint64_t last = 0;
		bool ok = true;
		while (xeDiagMergeNext(m, &e, &k)) {
			if (n >= ref.size() || e.ns != ref[n].first || k != ref[n].second >> 24 || e.seq - 1 != (ref[n].second & 0xffffff))
				ok = false;
			if (e.ns < last || e.ns < lo) ok = false;
			last = e.ns;
			n++;
		}
		CHECK(ok && n == ref.size(), "round %d: merge gave %u records in order %d, want %zu", round, n, ok, ref.size());
	}
	// 4. TLB done times
	{
		static XeDiagTlbDone t[16];
		memset(t, 0, sizeof(t));
		xeDiagTlbDoneMark(t, 16, 0, 1, 100);
		xeDiagTlbDoneMark(t, 16, 1, 4, 200);   // 2..4 complete with 4's DONE
		CHECK(xeDiagTlbDoneAt(t, 16, 1) == 100, "seq 1");
		for (uint32_t s = 2; s <= 4; s++) CHECK(xeDiagTlbDoneAt(t, 16, s) == 200, "seq %u", s);
		CHECK(xeDiagTlbDoneAt(t, 16, 5) == 0, "seq 5 not answered");
		xeDiagTlbDoneMark(t, 16, 4, 4, 300);   // no progress: nothing changes
		CHECK(xeDiagTlbDoneAt(t, 16, 4) == 200, "seq 4 kept");
		xeDiagTlbDoneMark(t, 16, 4, 3, 300);   // behind: nothing changes
		CHECK(xeDiagTlbDoneAt(t, 16, 3) == 200, "seq 3 kept");
		xeDiagTlbDoneMark(t, 16, 4, 100, 400);   // 96 at once: the last 16 only
		for (uint32_t s = 85; s <= 100; s++) CHECK(xeDiagTlbDoneAt(t, 16, s) == 400, "seq %u of a jump", s);
		CHECK(xeDiagTlbDoneAt(t, 16, 84) == 0 && xeDiagTlbDoneAt(t, 16, 4) == 0, "overwritten seqnos read 0");
		memset(t, 0, sizeof(t));
		xeDiagTlbDoneMark(t, 16, 0xfffffffdu, 2, 500);   // across the wrap: fffffffe, ffffffff, 0, 1, 2
		const uint32_t w[5] = {0xfffffffeu, 0xffffffffu, 0, 1, 2};
		for (uint32_t s : w) CHECK(xeDiagTlbDoneAt(t, 16, s) == 500, "seq 0x%x across the wrap", s);
		CHECK(xeDiagTlbDoneAt(t, 16, 0xfffffffdu) == 0, "seq before the wrap's start not marked");
	}
	// 5. operation names (xe_tlbinval.h xeTlbInvalOp, xe_core.cpp tlbOpBits: FLUSH bit 31, LITE 1 << 8)
	{
		CHECK(!strcmp(xeDiagTlbType(0u | 1u << 31), "PPGTT-FULL") && !strcmp(xeDiagTlbMode(0u | 1u << 31), "HEAVY+FLUSH"), "full heavy");
		CHECK(!strcmp(xeDiagTlbType(1u | 1u << 8 | 1u << 31), "PPGTT") && !strcmp(xeDiagTlbMode(1u | 1u << 8 | 1u << 31), "LITE+FLUSH"),
			"range lite");
		CHECK(!strcmp(xeDiagTlbMode(1u | 1u << 8), "LITE") && !strcmp(xeDiagTlbMode(1u), "HEAVY"), "no flush");
		CHECK(!strcmp(xeDiagTlbType(3u | 1u << 31), "GGTT") && !strcmp(xeDiagTlbMode(3u | 1u << 31), "HEAVY+FLUSH"), "ggtt");
		CHECK(!strcmp(xeDiagTlbType(2u), "type?") && !strcmp(xeDiagTlbMode(2u << 8), "mode?"), "unknown");
	}
	// 6. relative times
	CHECK(xeDiagRelUs(1000000, 1000000) == 0 && xeDiagRelUs(1027999, 1000000) == 27 && xeDiagRelUs(973000, 1000000) == -27 &&
		xeDiagRelUs(0, 641000000) == -641000, "relative us");
	// 7. two writers, one reader
	{
		static XeDiagEv ev[64];
		static XeDiagRing r = {0, 63, ev, 0};
		std::atomic<bool> stop{false};
		std::atomic<uint32_t> torn{0}, seen{0};
		auto writer = [&](uint32_t base) {
			for (uint32_t n = 0; n < 400000; n++) xeDiagPut(r, mk(n, base + n));
		};
		std::thread rd([&] {
			XeDiagEv e;
			while (!stop.load()) {
				const uint32_t h = xeDiagHead(r), old = xeDiagOldest(r, h);
				for (uint32_t i = old; i < h; i++)
					if (xeDiagGet(r, i, &e)) {
						seen++;
						if (!whole(e) || e.seq != i + 1) torn++;
					}
			}
		});
		std::thread w1(writer, 0), w2(writer, 1u << 30);
		w1.join();
		w2.join();
		stop = true;
		rd.join();
		CHECK(xeDiagHead(r) == 800000, "head %u after two writers", xeDiagHead(r));
		uint32_t present = 0;
		XeDiagEv e;
		for (uint32_t i = 800000 - 64; i < 800000; i++) present += xeDiagGet(r, i, &e) ? 1 : 0;
		printf("  two writers: %u records dropped (slot busy), %u of the last 64 readable\n", r.dropped, present);
		CHECK(present + r.dropped >= 64, "the last 64: %u readable, %u dropped in all", present, r.dropped);
		CHECK(torn == 0 && seen > 0, "reader accepted %u torn records of %u", torn.load(), seen.load());
	}
	printf("catdiag_test: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
