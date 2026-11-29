// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// nmx_present_stats_test: offline check of nmx_present_stats.h (debug.nmxaccel_present_us), no GPU.
// c++ -std=c++17 -Wall -Wextra -Werror -I.. -o nmx_present_stats_test nmx_present_stats_test.cpp && ./nmx_present_stats_test
#include <stdio.h>
#include <string.h>
#include "nmx_present_stats.h"

static int fails, checks;
#define EQ(a, b) do { checks++; const unsigned long long x_ = (a), y_ = (b); if (x_ != y_) { fails++; \
	printf("FAIL %s:%d: %s = %llu, want %llu\n", __FILE__, __LINE__, #a, x_, y_); } } while (0)
#define HAS(text, needle) do { checks++; if (!strstr(text, needle)) { fails++; \
	printf("FAIL %s:%d: missing \"%s\" in:\n%s\n", __FILE__, __LINE__, needle, text); } } while (0)

int main()
{
	NmxStat st[kNmxStCount] = {};
	char b[640];
	EQ(nmxStatsFormat(b, sizeof b, st) > 0, 1);
	HAS(b, "gap n 0 avg 0 max 0 | take n 0 avg 0 max 0 | mark n 0");
	HAS(b, "| total n 0 avg 0 max 0");

	// 220 Hz windowed at half rate (#1): presents 9.09 ms apart, the composite still on the GPU for ~5 ms of them, the
	// flip waiting for the vblank after it
	for (int i = 0; i < 4; i++) {
		nmxStatAdd(st[kNmxStGap], 9091);
		nmxStatAdd(st[kNmxStMark], i == 3 ? 52828 : 5000);
		nmxStatAdd(st[kNmxStL2], 30);
		nmxStatAdd(st[kNmxStFlip], 3000);
	}
	EQ(st[kNmxStMark].n, 4); EQ(st[kNmxStMark].max, 52828); EQ(st[kNmxStMark].sum, 67828);
	nmxStatsFormat(b, sizeof b, st);
	HAS(b, "gap n 4 avg 9091 max 9091");
	HAS(b, "mark n 4 avg 16957 max 52828");
	HAS(b, "l2 n 4 avg 30 max 30");
	HAS(b, "flip n 4 avg 3000 max 3000");
	EQ(strcmp(nmxStageName(kNmxStFinish), "finish"), 0);
	EQ(strcmp(nmxStageName(kNmxStCount), "?"), 0);

	// truncation: always terminated, never past the buffer
	char small[24];
	memset(small, 'x', sizeof small);
	const int n = nmxStatsFormat(small, sizeof small, st);
	EQ(n, sizeof small - 1);
	EQ(strlen(small), sizeof small - 1);
	char one[1] = { 'x' };
	EQ(nmxStatsFormat(one, 1, st), 0);
	EQ(one[0], 0);

	printf("nmx_present_stats_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
