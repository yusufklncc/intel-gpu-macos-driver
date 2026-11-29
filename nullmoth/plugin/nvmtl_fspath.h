#ifndef NVMTL_FSPATH_H
#define NVMTL_FSPATH_H
// A path for the C file calls that never throws. -[NSString fileSystemRepresentation] raises NSInvalidArgumentException
// for an empty string and for one it cannot convert (an embedded NUL, an unpaired UTF-16 surrogate). The plugin's callers
// are C, C++ (MPS, Espresso) and Rust frames that catch nothing, and on 0.1.7 such a raise inside nvmtl_store_file took
// Spotlight down (XR-164F1A39: SIGSEGV in _Unwind_RaiseException under objc_exception_throw). Every path the plugin hands
// to open, stat, rename, unlink, utimes, access, realpath or dlopen goes through nvmtl_fspath() instead: NULL means the
// path has no file-system form (or is longer than PATH_MAX - 1 bytes, which no file call would take either), and the
// caller fails that one store, read or lookup the way it fails any other refused file call.
#import <Foundation/Foundation.h>
#include <limits.h>
#include <stdatomic.h>
#include <sys/time.h>
#include <unistd.h>

void nvlog(const char *fmt, ...);

typedef struct { char p[PATH_MAX]; } nvmtl_fspath_buf;

static _Atomic unsigned long gFsPathRefused;   // paths that had no file-system form in this process

// The refused path is logged with every character outside printable ASCII as \uXXXX, so the log shows which character
// (a NUL, a lone surrogate) had no file-system form: the first few, then at powers of two.
static void nvmtl_fspath_refused(NSString *s) {
    const unsigned long k = atomic_fetch_add_explicit(&gFsPathRefused, 1, memory_order_relaxed) + 1;
    if (k > 3 && (k & (k - 1))) return;
    NSMutableString *shown = [NSMutableString string];
    const NSUInteger n = s.length, cap = 600;
    for (NSUInteger i = 0; i < n && i < cap; i++) {
        const unichar c = [s characterAtIndex:i];
        if (c >= 0x20 && c < 0x7f && c != '\\') [shown appendFormat:@"%C", c]; else [shown appendFormat:@"\\u%04x", c];
    }
    nvlog("path: no file-system form for \"%s\"%s (%lu characters) - the file call is refused [%lu so far]",
          shown.UTF8String ?: "?", n > cap ? "..." : "", (unsigned long)n, k);
}

static inline const char *nvmtl_fspath(NSString *s, nvmtl_fspath_buf *b) {
    b->p[0] = 0;
    if (!s) return NULL;   // no path at all: the caller's own nil check, not a refusal
    if (!s.length) { nvmtl_fspath_refused(s); return NULL; }
    BOOL ok = NO;
    // -getFileSystemRepresentation:maxLength: answers NO rather than raising; the @try only keeps a future Foundation that
    // does raise from crossing into frames that cannot unwind it
    @try { ok = [s getFileSystemRepresentation:b->p maxLength:sizeof b->p]; } @catch (id e) { ok = NO; }
    if (!ok || !b->p[0]) { b->p[0] = 0; nvmtl_fspath_refused(s); return NULL; }
    return b->p;
}
// the cache's age mark (the trimmers drop the oldest entries first); a path with no file-system form is not touched
static inline void nvmtl_fspath_touch(NSString *s) {
    nvmtl_fspath_buf b; const char *c = nvmtl_fspath(s, &b);
    if (c) utimes(c, NULL);
}
// access(F_OK): a path with no file-system form does not exist
static inline BOOL nvmtl_fspath_exists(NSString *s) {
    nvmtl_fspath_buf b; const char *c = nvmtl_fspath(s, &b);
    return c && access(c, F_OK) == 0;
}
#endif
