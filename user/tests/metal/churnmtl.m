// SPDX-License-Identifier: MIT
// churnmtl: the reproducer of the Geekbench OpenCL MEMORY_CAT_ERROR fixed by tlblite (docs/design/DESIGN-cat-fault.md,
// "tlblite"). Every PERIOD_MS it makes a new no-copy MTLBuffer over freshly mmapped memory (the Metal plugin imports it
// as a userptr: VK_EXT_external_memory_host -> DRM_XE_VM_BIND_OP_MAP_USERPTR), fills 4 KB of it with a blit, waits,
// and releases it (the unbind; the deallocator munmaps), for SECS seconds: one userptr bind and unbind in its own VM
// every PERIOD_MS. Run it next to the workload under test (Geekbench 7 OpenCL): before tlblite each unbind's HEAVY TLB
// invalidation stalled every engine and Geekbench's compute context got MEMORY_CAT_ERRORs (type 0x1) in most runs.
//   churnmtl [SECS=600] [PERIOD_MS=16] [KB=4096] [GUARD_MB=0]   (GUARD_MB: reserved first, to move the buffers' addresses)
// Build: xcrun clang -fobjc-arc -O1 -o churnmtl churnmtl.m -framework Foundation -framework Metal
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <sys/mman.h>
int main(int argc, char **argv) { @autoreleasepool {
  int secs = argc > 1 ? atoi(argv[1]) : 600, per = argc > 2 ? atoi(argv[2]) : 16, kb = argc > 3 ? atoi(argv[3]) : 4096;
  size_t guard = argc > 4 ? (size_t)atoll(argv[4]) << 20 : 0;   // MB reserved first, to move where the buffers land
  if (guard) { void *g = mmap(NULL, guard, PROT_NONE, MAP_ANON | MAP_PRIVATE, -1, 0); printf("guard %p +%zu MB\n", g, guard >> 20); }
  id<MTLDevice> d = MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q = [d newCommandQueue];
  printf("%s: a %d KB buffer made, used and released every %d ms for %d s\n", d.name.UTF8String, kb, per, secs); fflush(stdout);
  NSDate *end = [NSDate dateWithTimeIntervalSinceNow:secs]; unsigned n = 0;
  while ([end timeIntervalSinceNow] > 0) { @autoreleasepool {
    size_t len = (size_t)kb * 1024; void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (p == MAP_FAILED) { perror("mmap"); return 1; }
    id<MTLBuffer> b = [d newBufferWithBytesNoCopy:p length:len options:MTLResourceStorageModeShared deallocator:^(void *ptr, NSUInteger l) { munmap(ptr, l); }];
    id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder];
    [e fillBuffer:b range:NSMakeRange(0, 4096) value:(uint8_t)n]; [e endEncoding]; [cb commit]; [cb waitUntilCompleted];
    b = nil; n++; usleep(per * 1000); } }
  printf("%u buffers\n", n);
}}
