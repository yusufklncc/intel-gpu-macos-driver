// SPDX-License-Identifier: MIT
// Host unit tests for xe_syspool.h (wired + pre-DMA-mapped system BO pool).
#include "../xe_syspool.h"
#include <cstdio>

using namespace xesyspool;

static int gChecks = 0, gFails = 0;
#define CHECK(cond, msg) do { \
	gChecks++; \
	if (!(cond)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, msg); gFails++; } \
} while (0)

int main()
{
	Table<uint32_t> t;
	init(&t);
	Entry<uint32_t> out, dead[kMaxSlots];
	uint32_t nd = 0;
	const uint64_t t0 = 10000000000ull;
	const uint64_t sz12 = 12480ull << 10;
	const uint64_t sz2 = 2304ull << 10;

	// 1. Size eligibility checks
	CHECK(!eligibleSize(0), "0 ineligible");
	CHECK(!eligibleSize(4096), "4K below min");
	CHECK(!eligibleSize(65537), "unaligned ineligible");
	CHECK(eligibleSize(kMinBytes), "64K eligible");
	CHECK(eligibleSize(sz12), "12480K eligible");
	CHECK(eligibleSize(kMaxOneBytes), "64M eligible");
	CHECK(!eligibleSize(kMaxOneBytes + 4096), ">64M ineligible");

	// 2. LIFO exact-size hit/miss
	CHECK(!take(&t, sz12, t0, &out, dead, &nd, kMaxSlots), "empty miss");
	CHECK(t.misses == 1 && t.missBytes == sz12, "miss accounting");
	nd = 0;
	CHECK(put(&t, sz12, 101u, t0, dead, &nd, kMaxSlots), "put 101");
	CHECK(put(&t, sz12, 102u, t0 + 1000, dead, &nd, kMaxSlots), "put 102");
	CHECK(put(&t, sz2,  201u, t0 + 2000, dead, &nd, kMaxSlots), "put 201");
	CHECK(t.count == 3 && t.bytes == 2 * sz12 + sz2, "count and bytes");

	CHECK(take(&t, sz12, t0 + 3000, &out, dead, &nd, kMaxSlots) && out.payload == 102u, "LIFO returns newest 102");
	CHECK(take(&t, sz12, t0 + 4000, &out, dead, &nd, kMaxSlots) && out.payload == 101u, "LIFO returns older 101");
	CHECK(!take(&t, sz12, t0 + 5000, &out, dead, &nd, kMaxSlots), "sz12 empty miss");
	CHECK(take(&t, sz2, t0 + 6000, &out, dead, &nd, kMaxSlots) && out.payload == 201u, "sz2 hit");
	CHECK(t.count == 0 && t.bytes == 0, "pool empty");
	CHECK(t.hits == 3 && t.hitBytes == 2 * sz12 + sz2, "hit accounting");

	// 3. Idle expiry sweep
	nd = 0;
	CHECK(put(&t, sz12, 301u, t0, dead, &nd, kMaxSlots), "put 301");
	CHECK(put(&t, sz2,  302u, t0 + 5000000000ull, dead, &nd, kMaxSlots), "put 302 at +5s");
	nd = 0;
	sweep(&t, t0 + 9000000000ull, dead, &nd, kMaxSlots);
	CHECK(nd == 1 && dead[0].payload == 301u && t.count == 1 && t.bytes == sz2, "301 expired at +9s, 302 kept");

	// 4. Byte-cap LRU eviction
	init(&t);
	t.maxBytes = 30ull << 20;
	nd = 0;
	CHECK(put(&t, sz12, 401u, t0, dead, &nd, kMaxSlots), "put 401");
	CHECK(put(&t, sz12, 402u, t0 + 1000, dead, &nd, kMaxSlots), "put 402");
	CHECK(nd == 0 && t.count == 2, "two 12.5M fit in 30M");
	nd = 0;
	CHECK(put(&t, sz12, 403u, t0 + 2000, dead, &nd, kMaxSlots), "put 403 evicts oldest");
	CHECK(nd == 1 && dead[0].payload == 401u && t.count == 2 && t.bytes == 2 * sz12, "401 evicted by byte LRU");

	// 5. Slot-cap LRU eviction
	init(&t);
	t.maxSlots = 3;
	nd = 0;
	for (uint32_t i = 0; i < 3; i++)
		CHECK(put(&t, kMinBytes, 500u + i, t0 + i * 1000, dead, &nd, kMaxSlots), "fill slot");
	nd = 0;
	CHECK(put(&t, kMinBytes, 503u, t0 + 4000, dead, &nd, kMaxSlots), "4th evicts slot LRU");
	CHECK(nd == 1 && dead[0].payload == 500u && t.count == 3, "500 evicted by slot LRU");

	// 6. drainAll (suspend / purgeAll)
	nd = 0;
	const uint32_t dr = drainAll(&t, dead, &nd, kMaxSlots);
	CHECK(dr == 3 && nd == 3 && t.count == 0 && t.bytes == 0 && t.drained == 3, "drainAll clears all");

	printf("syspool_test: %d checks, %d failed\n", gChecks, gFails);
	return gFails ? 1 : 0;
}
