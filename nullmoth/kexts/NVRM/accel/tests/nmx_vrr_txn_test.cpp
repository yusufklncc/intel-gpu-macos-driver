// SPDX-License-Identifier: MIT
// nmx_vrr_txn_test: offline check of nmx_vrr_txn.h (debug.nmxaccel_vrr_txn: the VRR words of a transaction completion
// and IntelXeFB's accelerator-only stamp mark), no GPU.
// c++ -std=c++17 -Wall -Wextra -Wconversion -Wsign-conversion -Werror -I.. -o nmx_vrr_txn_test nmx_vrr_txn_test.cpp && ./nmx_vrr_txn_test
#include <stdio.h>
#include <string.h>
#include "nmx_vrr_txn.h"

using namespace nmxvrr;

static int fails, checks;
#define EQ(a, b) do { checks++; const unsigned long long x_ = (unsigned long long)(a), y_ = (unsigned long long)(b); if (x_ != y_) { \
	fails++; printf("FAIL %s:%d: %s = %llu, want %llu\n", __FILE__, __LINE__, #a, x_, y_); } } while (0)

static uint64_t word(const uint8_t *t, unsigned off) { uint64_t v; memcpy(&v, t + off, 8); return v; }

int main()
{
	// The async words sendNotification sends start at +0x158: word 3 = +0x170, words 4/6/7 = +0x178/+0x188/+0x190,
	// the slots CoreDisplay's TransactionPerformed handler reads as frame start / earliest / latest ([8], [10], [11]).
	EQ((kTxnCompletion - 0x158) / 8, 3);
	EQ((kTxnFrameStart - 0x158) / 8, 4);
	EQ((kTxnEarliest - 0x158) / 8, 6);
	EQ((kTxnLatest - 0x158) / 8, 7);
	EQ(kTxnNeed, 0x158 + 8 * 8);

	const uint64_t maxAge = 50000000;   // 50 ms in mach units (1 ns on the host)
	const Stamp st = { 1000000000ull, 1000000000ull + 5557000, 1000000000ull + 21384000 };
	uint8_t txn[0x200];

	// mode 0 writes nothing
	memset(txn, 0xEE, sizeof txn);
	EQ(fill(txn, st, 0, st.start + 1000, maxAge), 0);
	EQ(word(txn, kTxnFrameStart), 0xEEEEEEEEEEEEEEEEull);

	// mode 1: the three VRR words, the completion time left to the family (0 stays 0, it stores mach_absolute_time)
	memset(txn, 0, sizeof txn);
	EQ(fill(txn, st, 1, st.start + 1000, maxAge), 1);
	EQ(word(txn, kTxnFrameStart), st.start);
	EQ(word(txn, kTxnEarliest), st.earliest);
	EQ(word(txn, kTxnLatest), st.latest);
	EQ(word(txn, kTxnCompletion), 0);
	EQ(word(txn, 0x180), 0);              // word 5: CoreDisplay reads none, left alone
	EQ(word(txn, 0x158), 0);

	// mode 2: and the frame start as the completion time (the family keeps a non-zero one)
	memset(txn, 0, sizeof txn);
	EQ(fill(txn, st, 2, st.start + 1000, maxAge), 1);
	EQ(word(txn, kTxnCompletion), st.start);

	// a frame start just ahead of now (IntelXeFB adds the guardband, ~0.16 ms) is fine
	memset(txn, 0, sizeof txn);
	EQ(fill(txn, st, 1, st.start - 100000, maxAge), 1);

	// stale (the panel idled since), empty, or torn (out of order) stamps write nothing
	memset(txn, 0, sizeof txn);
	EQ(fill(txn, st, 1, st.start + maxAge + 1, maxAge), 0);
	EQ(fill(txn, Stamp{ 0, 0, 0 }, 1, 1000, maxAge), 0);
	EQ(fill(txn, Stamp{ st.start, st.start - 1, st.latest }, 1, st.start, maxAge), 0);
	EQ(fill(txn, Stamp{ st.start, st.latest, st.earliest }, 1, st.start, maxAge), 0);
	EQ(fill(nullptr, st, 1, st.start, maxAge), 0);
	EQ(word(txn, kTxnFrameStart), 0);

	// IntelXeFB's mark: five words (every IntelXeFB so far) or a sixth without bit 0 reach the pipe; bit 0 keeps them here
	const uint64_t five[5] = { 1, 2, 3, 0, 0 }, six0[6] = { 1, 2, 3, 0, 0, 0 }, six1[6] = { 1, 2, 3, 0, 0, kStampRememberOnly };
	EQ(reportToPipe(five, 5), 1);
	EQ(reportToPipe(six0, 6), 1);
	EQ(reportToPipe(six1, 6), 0);
	EQ(reportToPipe(six1, 5), 1);   // the mark needs the sixth word

	printf("nmx_vrr_txn_test: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
