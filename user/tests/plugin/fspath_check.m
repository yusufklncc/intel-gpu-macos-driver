// SPDX-License-Identifier: MIT
// fspath_check: the plugin's non-throwing path conversion (nullmoth/plugin/nvmtl_fspath.h), off the GPU.
// -[NSString fileSystemRepresentation] raises for an empty string, an embedded NUL and an unpaired surrogate; on 0.1.7 that
// raise inside nvmtl_store_file crossed the plugin's C frames and Spotlight died in the unwinder (XR-164F1A39). Each such
// string must come back NULL here, without an exception, and an ordinary path (ASCII, non-ASCII) as its real form.
//
//   clang -fobjc-arc -O1 -g -Wall -I nullmoth/plugin -o fspath_check user/tests/plugin/fspath_check.m -framework Foundation
//   ./fspath_check
// Exit: 0 every case as expected, 1 a case differs.
#import <Foundation/Foundation.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int gLogged;
void nvlog(const char *fmt, ...) { va_list a; va_start(a, fmt); gLogged++; va_end(a); }

#include "nvmtl_fspath.h"

static int fails;
static void expect(const char *name, NSString *s, const char *want) {
    nvmtl_fspath_buf b; const char *got = NULL; BOOL raised = NO;
    @try { got = nvmtl_fspath(s, &b); } @catch (id e) { raised = YES; }
    const BOOL ok = !raised && (want ? (got && !strcmp(got, want)) : got == NULL);
    if (!ok) fails++;
    printf("%-10s %s%s\n", name, ok ? "ok" : "FAILED", raised ? " (raised)" : "");
}

int main(void) {
    @autoreleasepool {
        expect("nil", nil, NULL);
        expect("empty", @"", NULL);
        const unichar nul[] = { '/', 't', 'm', 'p', '/', 'a', 0, 'b' };
        expect("nul", [NSString stringWithCharacters:nul length:8], NULL);
        const unichar sur[] = { '/', 't', 'm', 'p', '/', 0xD800, 'x' };
        expect("surrogate", [NSString stringWithCharacters:sur length:7], NULL);
        NSMutableString *lng = [NSMutableString stringWithString:@"/tmp/"];
        while (lng.length < PATH_MAX + 8) [lng appendString:@"a"];
        expect("too long", lng, NULL);
        expect("ascii", @"/Library/GPUBundles/nvmtl/aircache/00ff.ll", "/Library/GPUBundles/nvmtl/aircache/00ff.ll");
        // the file-system form is decomposed UTF-8 (a dotless i has no decomposition; S-cedilla is S + U+0327)
        expect("non-ascii", @"/Users/ı/Ş", "/Users/\xc4\xb1/S\xcc\xa7");
        const int wantLogs = 4;   // empty, nul, surrogate, too long (nil is the caller's own check, not logged)
        if (gLogged != wantLogs) { fails++; printf("logged     FAILED (%d refusals logged, %d expected)\n", gLogged, wantLogs); }
        printf("fspath_check: %d FAILED\n", fails);
    }
    return fails ? 1 : 0;
}
