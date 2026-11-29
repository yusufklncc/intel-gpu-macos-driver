// NVMTLMetal4.m - the Metal 4 command model, built on this driver's Metal 3 objects.
//
// Metal 4 changes how work is recorded (command allocators, command buffers committed to a queue, argument tables that
// carry GPU addresses and resource IDs, a separate compiler object), not what the GPU does. Every Metal 4 object here is
// therefore a thin adapter over the Metal 3 object that already runs the work:
//   - a Metal 4 command buffer owns one Metal 3 command buffer (made from a private queue, so MetalFX/DLSS encodes recorded
//     into a Metal 4 command buffer land in the same Vulkan command buffer as everything else);
//   - a Metal 4 compute encoder opens a Metal 3 compute, blit or acceleration encoder as the call needs and ends it when the
//     kind changes (Metal 4 has one encoder for all three);
//   - a Metal 4 render encoder wraps one Metal 3 render encoder; calls with the same signature are forwarded unchanged,
//     calls that take GPU addresses resolve the address to its buffer first;
//   - an argument table is a plain record of addresses/resource IDs, pushed onto the Metal 3 encoder when it changes;
//   - the compiler converts the Metal 4 descriptors to Metal 3 ones and uses the device's existing pipeline path.
// Commits go to one private serial Metal 3 queue, so every Metal 4 queue is ordered by commit order.
// NVMTL_METAL4=1 turns the layer on (IntelXe: off by default; upstream on). Off, supportsFamily:Metal4 answers NO and no
// Metal 4 object is made.

#import <Metal/MTL4CommandQueue.h>

static BOOL nvmtl_m4_enabled(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("NVMTL_METAL4");
        // IntelXe (nm29): off unless NVMTL_METAL4=1 - this layer has not run on the B580 yet (on by default upstream)
        BOOL knob = e && e[0] == '1';
        // The Metal 4 protocols and descriptor classes ship in the OS from macOS 26.
        on = knob && NSClassFromString(@"MTL4ComputePipelineDescriptor") != nil && NSClassFromString(@"MTL4CommandBufferOptions") != nil;
        nvlog("Metal 4: %s (NVMTL_METAL4=%s, MTL4 descriptor classes %s)", on ? "ON" : "off", e ? e : "unset",
              NSClassFromString(@"MTL4ComputePipelineDescriptor") ? "present" : "absent");
    }
    return on == 1;
}

// ---- GPU address -> buffer ----------------------------------------------------------------------------------------------
// An argument table holds addresses, the Metal 3 encoders want buffers. A buffer enters this table the first time the app
// asks for its gpuAddress (it cannot form an address before that), and the entry holds the buffer weakly.
// Boxes in an array sorted by base address (weak pointers cannot live in memmoved C structs under ARC).
@interface NVMTL4Range : NSObject { @public uint64_t base, end; __weak id buf; } @end
@implementation NVMTL4Range @end
static NSMutableArray<NVMTL4Range *> *nvmtl_m4_ranges;
static os_unfair_lock nvmtl_m4_lock = OS_UNFAIR_LOCK_INIT;

// First index whose base is >= `base`.
static NSUInteger nvmtl_m4_lower(uint64_t base)
{
    NSUInteger lo = 0, hi = nvmtl_m4_ranges.count;
    while (lo < hi) { NSUInteger m = (lo + hi) / 2; if (nvmtl_m4_ranges[m]->base < base) lo = m + 1; else hi = m; }
    return lo;
}
// Bumped whenever an existing entry changes owner or length. A buffer whose cached note carries the current epoch
// and the same base and end is still exactly what the table holds for it, so asking again changes nothing.
// Measured on Cyberpunk: every -gpuAddress took this lock, did a binary search through NSArray (a retain and
// release per probe) and re-stored the weak pointer. With nine render threads asking for the same buffers'
// addresses, that was 1,266 of 22,300 busy render-thread samples, half of it spinning on this one lock.
// NVMTL_M4_NOTE_FAST=0 puts every call back through the table.
static _Atomic uint64_t nvmtl_m4_epoch = 1;
static int nvmtl_m4_note_fast(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("NVMTL_M4_NOTE_FAST"); on = !(e && e[0] == '0');
        nvlog("Metal 4: gpuAddress table %s (NVMTL_M4_NOTE_FAST=%s)", on ? "skipped for a buffer already noted at the same range" : "updated on every call", e ? e : "unset"); }
    return on;
}
int nvmtl_m4_note_current(_Atomic uint64_t note[3], uint64_t addr, uint64_t length)
{
    if (!addr || !length) return 1;   // never entered in the table either
    if (!nvmtl_m4_note_fast()) return 0;
    const uint64_t epoch = atomic_load_explicit(&note[2], memory_order_acquire);
    return epoch && epoch == atomic_load_explicit(&nvmtl_m4_epoch, memory_order_acquire) &&
           atomic_load_explicit(&note[0], memory_order_relaxed) == addr &&
           atomic_load_explicit(&note[1], memory_order_relaxed) == addr + length;
}
static void nvmtl_m4_note_locked(id buf, uint64_t addr, uint64_t length);
void nvmtl_m4_note_buffer(id buf, uint64_t addr, uint64_t length)
{
    if (!addr || !length) return;
    os_unfair_lock_lock(&nvmtl_m4_lock);
    nvmtl_m4_note_locked(buf, addr, length);
    os_unfair_lock_unlock(&nvmtl_m4_lock);
}
void nvmtl_m4_note_buffer_cached(id buf, uint64_t addr, uint64_t length, _Atomic uint64_t note[3])
{
    if (!addr || !length) return;
    os_unfair_lock_lock(&nvmtl_m4_lock);
    nvmtl_m4_note_locked(buf, addr, length);
    // Read under the lock, after this call's own bump: a later owner change bumps again and invalidates the note.
    atomic_store_explicit(&note[0], addr, memory_order_relaxed);
    atomic_store_explicit(&note[1], addr + length, memory_order_relaxed);
    atomic_store_explicit(&note[2], atomic_load_explicit(&nvmtl_m4_epoch, memory_order_relaxed), memory_order_release);
    os_unfair_lock_unlock(&nvmtl_m4_lock);
}
static void nvmtl_m4_note_locked(id buf, uint64_t addr, uint64_t length)
{
    if (!nvmtl_m4_ranges) nvmtl_m4_ranges = [NSMutableArray new];
    NSUInteger i = nvmtl_m4_lower(addr);
    if (i < nvmtl_m4_ranges.count && nvmtl_m4_ranges[i]->base == addr) {      // the same base again: the newer buffer owns it
        NVMTL4Range *r = nvmtl_m4_ranges[i];
        id prev = r->buf;
        if (prev != buf || r->end != addr + length) atomic_fetch_add_explicit(&nvmtl_m4_epoch, 1, memory_order_release);
        r->end = addr + length; r->buf = buf;
    } else {
        NVMTL4Range *r = [NVMTL4Range new]; r->base = addr; r->end = addr + length; r->buf = buf;
        [nvmtl_m4_ranges insertObject:r atIndex:i];
        // Drop entries whose buffer is gone when the table has doubled since the last sweep.
        static NSUInteger sweepAt = 1024;
        if (nvmtl_m4_ranges.count >= sweepAt) {
            NSMutableArray *live = [NSMutableArray arrayWithCapacity:nvmtl_m4_ranges.count];
            for (NVMTL4Range *x in nvmtl_m4_ranges) if (x->buf) [live addObject:x];
            nvmtl_m4_ranges = live; sweepAt = MAX((NSUInteger)1024, live.count * 2);
        }
    }
}
// The live buffer whose range holds `addr`, and the offset of `addr` in it. NO when none does (logged by the caller).
static BOOL nvmtl_m4_resolve(uint64_t addr, id<MTLBuffer> *out, NSUInteger *off)
{
    if (!addr) return NO;
    BOOL ok = NO;
    os_unfair_lock_lock(&nvmtl_m4_lock);
    NSUInteger i = nvmtl_m4_ranges ? nvmtl_m4_lower(addr + 1) : 0;   // first range with base > addr; the ones before it may hold addr
    while (i > 0) {
        NVMTL4Range *r = nvmtl_m4_ranges[i - 1];
        id b = r->buf;
        if (b && r->base <= addr && addr < r->end) { *out = b; *off = (NSUInteger)(addr - r->base); ok = YES; break; }
        if (r->base + (1ull << 32) < addr) break;       // far below: nothing earlier can span this
        i--;
    }
    os_unfair_lock_unlock(&nvmtl_m4_lock);
    return ok;
}
static void nvmtl_m4_unresolved(const char *what, uint64_t addr)
{
    static _Atomic int said;
    if (atomic_fetch_add(&said, 1) < 24)
        nvlog("Metal 4: %s: GPU address 0x%llx belongs to no buffer this app asked gpuAddress of - binding left empty", what, (unsigned long long)addr);
}
// YES the first time it is asked for `k` (0..7) in this process: one log line per kind of event.
static BOOL nvmtl_m4_said_once(int k) { static _Atomic int said[8]; return atomic_exchange(&said[k & 7], 1) == 0; }

// ---- acceleration structure descriptors ---------------------------------------------------------------------------------
// The MTL4 acceleration structure descriptors name their buffers by GPU address range (MTL4BufferRange); the Metal 3 ones,
// which the driver builds from (NVMTLObjects.m nvmtl_geoms_from_descriptor), by buffer and offset. Each range is resolved
// to its buffer; an unset one (address 0) stays nil, an address no noted buffer holds refuses the conversion. Motion
// geometry is refused, as the Metal 3 path refuses it (supportsPrimitiveMotionBlur NO). A Metal 4 instance descriptor has no
// instancedAccelerationStructures list: its instances name their structures by resource ID (instance descriptor types
// Indirect / IndirectMotion), which the Metal 3 path reads the same way.
API_AVAILABLE(macos(26.0))
static BOOL nvmtl_m4_as_range(MTL4BufferRange r, id<MTLBuffer> *b, NSUInteger *off, const char *what, const char **why)
{
    *b = nil; *off = 0;
    if (!r.bufferAddress) return YES;
    if (nvmtl_m4_resolve(r.bufferAddress, b, off)) return YES;
    nvmtl_m4_unresolved(what, r.bufferAddress);
    *why = "a buffer range's GPU address belongs to no buffer this app asked gpuAddress of";
    return NO;
}
API_AVAILABLE(macos(26.0))
static MTLAccelerationStructureGeometryDescriptor *nvmtl_m4_as_geometry(MTL4AccelerationStructureGeometryDescriptor *g, const char **why)
{
    MTLAccelerationStructureGeometryDescriptor *o = nil;
    id<MTLBuffer> b; NSUInteger off;
    if ([g isKindOfClass:[MTL4AccelerationStructureTriangleGeometryDescriptor class]]) {
        MTL4AccelerationStructureTriangleGeometryDescriptor *s = (MTL4AccelerationStructureTriangleGeometryDescriptor *)g;
        MTLAccelerationStructureTriangleGeometryDescriptor *d = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        if (!nvmtl_m4_as_range(s.vertexBuffer, &b, &off, "triangle geometry vertexBuffer", why)) return nil;
        d.vertexBuffer = b; d.vertexBufferOffset = off; d.vertexFormat = s.vertexFormat; d.vertexStride = s.vertexStride;
        if (!nvmtl_m4_as_range(s.indexBuffer, &b, &off, "triangle geometry indexBuffer", why)) return nil;
        d.indexBuffer = b; d.indexBufferOffset = off; d.indexType = s.indexType; d.triangleCount = s.triangleCount;
        if (!nvmtl_m4_as_range(s.transformationMatrixBuffer, &b, &off, "triangle geometry transformationMatrixBuffer", why)) return nil;
        d.transformationMatrixBuffer = b; d.transformationMatrixBufferOffset = off; d.transformationMatrixLayout = s.transformationMatrixLayout;
        o = d;
    } else if ([g isKindOfClass:[MTL4AccelerationStructureBoundingBoxGeometryDescriptor class]]) {
        MTL4AccelerationStructureBoundingBoxGeometryDescriptor *s = (MTL4AccelerationStructureBoundingBoxGeometryDescriptor *)g;
        MTLAccelerationStructureBoundingBoxGeometryDescriptor *d = [MTLAccelerationStructureBoundingBoxGeometryDescriptor descriptor];
        if (!nvmtl_m4_as_range(s.boundingBoxBuffer, &b, &off, "bounding box geometry boundingBoxBuffer", why)) return nil;
        d.boundingBoxBuffer = b; d.boundingBoxBufferOffset = off; d.boundingBoxStride = s.boundingBoxStride; d.boundingBoxCount = s.boundingBoxCount;
        o = d;
    } else if ([g isKindOfClass:[MTL4AccelerationStructureCurveGeometryDescriptor class]]) {
        MTL4AccelerationStructureCurveGeometryDescriptor *s = (MTL4AccelerationStructureCurveGeometryDescriptor *)g;
        MTLAccelerationStructureCurveGeometryDescriptor *d = [MTLAccelerationStructureCurveGeometryDescriptor descriptor];
        if (!nvmtl_m4_as_range(s.controlPointBuffer, &b, &off, "curve geometry controlPointBuffer", why)) return nil;
        d.controlPointBuffer = b; d.controlPointBufferOffset = off;
        d.controlPointCount = s.controlPointCount; d.controlPointStride = s.controlPointStride; d.controlPointFormat = s.controlPointFormat;
        if (!nvmtl_m4_as_range(s.radiusBuffer, &b, &off, "curve geometry radiusBuffer", why)) return nil;
        d.radiusBuffer = b; d.radiusBufferOffset = off; d.radiusFormat = s.radiusFormat; d.radiusStride = s.radiusStride;
        if (!nvmtl_m4_as_range(s.indexBuffer, &b, &off, "curve geometry indexBuffer", why)) return nil;
        d.indexBuffer = b; d.indexBufferOffset = off; d.indexType = s.indexType;
        d.segmentCount = s.segmentCount; d.segmentControlPointCount = s.segmentControlPointCount;
        d.curveType = s.curveType; d.curveBasis = s.curveBasis; d.curveEndCaps = s.curveEndCaps;
        o = d;
    } else {
        const BOOL motion = [g isKindOfClass:[MTL4AccelerationStructureMotionTriangleGeometryDescriptor class]] ||
                            [g isKindOfClass:[MTL4AccelerationStructureMotionBoundingBoxGeometryDescriptor class]] ||
                            [g isKindOfClass:[MTL4AccelerationStructureMotionCurveGeometryDescriptor class]];
        *why = motion ? "Acceleration descriptor is using primitive motion blur which is not supported by the device"
                      : "acceleration structure geometry class not carried";
        return nil;
    }
    o.intersectionFunctionTableOffset = g.intersectionFunctionTableOffset; o.opaque = g.opaque;
    o.allowDuplicateIntersectionFunctionInvocation = g.allowDuplicateIntersectionFunctionInvocation;
    if (g.label) o.label = g.label;
    if (!nvmtl_m4_as_range(g.primitiveDataBuffer, &b, &off, "geometry primitiveDataBuffer", why)) return nil;
    o.primitiveDataBuffer = b; o.primitiveDataBufferOffset = off; o.primitiveDataStride = g.primitiveDataStride; o.primitiveDataElementSize = g.primitiveDataElementSize;
    return o;
}
// The Metal 3 descriptor for `d`: `d` itself when it is not a Metal 4 one, nil with *why set when it does not convert.
API_AVAILABLE(macos(26.0))
static MTLAccelerationStructureDescriptor *nvmtl_m4_as_descriptor(MTLAccelerationStructureDescriptor *d, const char **why)
{
    const char *dummy = NULL; if (!why) why = &dummy; *why = NULL;
    if (!d) { *why = "nil descriptor"; return nil; }
    if (![d isKindOfClass:[MTL4AccelerationStructureDescriptor class]]) return d;
    id<MTLBuffer> b; NSUInteger off;
    if ([d isKindOfClass:[MTL4PrimitiveAccelerationStructureDescriptor class]]) {
        MTL4PrimitiveAccelerationStructureDescriptor *s = (MTL4PrimitiveAccelerationStructureDescriptor *)d;
        MTLPrimitiveAccelerationStructureDescriptor *o = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        NSMutableArray *gs = [NSMutableArray arrayWithCapacity:s.geometryDescriptors.count];
        for (MTL4AccelerationStructureGeometryDescriptor *g in s.geometryDescriptors) {
            MTLAccelerationStructureGeometryDescriptor *x = nvmtl_m4_as_geometry(g, why);
            if (!x) return nil;
            [gs addObject:x];
        }
        o.geometryDescriptors = gs;
        o.motionStartBorderMode = s.motionStartBorderMode; o.motionEndBorderMode = s.motionEndBorderMode;
        o.motionStartTime = s.motionStartTime; o.motionEndTime = s.motionEndTime; o.motionKeyframeCount = s.motionKeyframeCount;
        o.usage = s.usage;
        return o;
    }
    if ([d isKindOfClass:[MTL4InstanceAccelerationStructureDescriptor class]]) {
        MTL4InstanceAccelerationStructureDescriptor *s = (MTL4InstanceAccelerationStructureDescriptor *)d;
        MTLInstanceAccelerationStructureDescriptor *o = [MTLInstanceAccelerationStructureDescriptor descriptor];
        if (!nvmtl_m4_as_range(s.instanceDescriptorBuffer, &b, &off, "instanceDescriptorBuffer", why)) return nil;
        o.instanceDescriptorBuffer = b; o.instanceDescriptorBufferOffset = off; o.instanceDescriptorStride = s.instanceDescriptorStride;
        o.instanceCount = s.instanceCount; o.instanceDescriptorType = s.instanceDescriptorType;
        if (!nvmtl_m4_as_range(s.motionTransformBuffer, &b, &off, "motionTransformBuffer", why)) return nil;
        o.motionTransformBuffer = b; o.motionTransformBufferOffset = off; o.motionTransformCount = s.motionTransformCount;
        o.instanceTransformationMatrixLayout = s.instanceTransformationMatrixLayout;
        o.motionTransformType = s.motionTransformType; o.motionTransformStride = s.motionTransformStride;
        o.usage = s.usage;
        return o;
    }
    if ([d isKindOfClass:[MTL4IndirectInstanceAccelerationStructureDescriptor class]]) {
        MTL4IndirectInstanceAccelerationStructureDescriptor *s = (MTL4IndirectInstanceAccelerationStructureDescriptor *)d;
        MTLIndirectInstanceAccelerationStructureDescriptor *o = [MTLIndirectInstanceAccelerationStructureDescriptor descriptor];
        if (!nvmtl_m4_as_range(s.instanceDescriptorBuffer, &b, &off, "instanceDescriptorBuffer", why)) return nil;
        o.instanceDescriptorBuffer = b; o.instanceDescriptorBufferOffset = off; o.instanceDescriptorStride = s.instanceDescriptorStride;
        o.maxInstanceCount = s.maxInstanceCount; o.instanceDescriptorType = s.instanceDescriptorType;
        if (!nvmtl_m4_as_range(s.instanceCountBuffer, &b, &off, "instanceCountBuffer", why)) return nil;
        o.instanceCountBuffer = b; o.instanceCountBufferOffset = off;
        if (!nvmtl_m4_as_range(s.motionTransformBuffer, &b, &off, "motionTransformBuffer", why)) return nil;
        o.motionTransformBuffer = b; o.motionTransformBufferOffset = off; o.maxMotionTransformCount = s.maxMotionTransformCount;
        if (!nvmtl_m4_as_range(s.motionTransformCountBuffer, &b, &off, "motionTransformCountBuffer", why)) return nil;
        o.motionTransformCountBuffer = b; o.motionTransformCountBufferOffset = off;
        o.instanceTransformationMatrixLayout = s.instanceTransformationMatrixLayout;
        o.motionTransformType = s.motionTransformType; o.motionTransformStride = s.motionTransformStride;
        o.usage = s.usage;
        return o;
    }
    *why = "acceleration structure descriptor class not carried";
    return nil;
}
// The device's acceleration structure entry points (sizes, newAccelerationStructureWithDescriptor:, heap sizes): a Metal 4
// descriptor is converted with the layer on; off (no addresses are noted then), every descriptor goes on as it is.
static MTLAccelerationStructureDescriptor *nvmtl_m4_as_for_device(MTLAccelerationStructureDescriptor *d, const char **why)
{
    if (@available(macOS 26.0, *)) if (nvmtl_m4_enabled()) return nvmtl_m4_as_descriptor(d, why);
    return d;
}

// Every method below belongs to a Metal 4 class; the plugin is built for macOS 15, where those types do not exist, so each is
// marked as introduced in macOS 26 (callers outside this file are guarded by nvmtl_m4_enabled()).
#pragma clang attribute push (__attribute__((availability(macos, introduced=26.0))), apply_to = objc_method)

// ---- allocator, argument table ------------------------------------------------------------------------------------------
API_AVAILABLE(macos(26.0))
// A counter heap is a timestamp sample buffer (the Vulkan query pool behind the Metal 3 counters). Timestamps are recorded through
// the underlying Metal 3 encoders; a heap resolve into a buffer happens when the command buffer completes, into CPU-visible memory.
@interface NVMTL4CounterHeap : NSObject <MTL4CounterHeap> { @public id<MTLCounterSampleBuffer> _sb; NSUInteger _count; NSString *_label; } @end
@implementation NVMTL4CounterHeap
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)l { _label = [l copy]; }
- (NSUInteger)count { return _count; }
- (MTL4CounterHeapType)type { return MTL4CounterHeapTypeTimestamp; }
- (NSData *)resolveCounterRange:(NSRange)r { return [_sb resolveCounterRange:r]; }
- (void)invalidateCounterRange:(NSRange)r {}   // entries are overwritten by the next write; there is nothing to clear
@end
// The commands recorded with an allocator live in the Metal 3 (Vulkan) command buffers, which free themselves on
// completion; there is no allocator memory to measure. allocatedSize is therefore an estimate of the command memory recorded
// with the allocator since its last reset (per command buffer, encoder and command, the NVMTL4_REC_* sizes below): it grows
// while an app records and drops to 0 on reset, which is what apps that watch it (memory budgets, allocator pools) need.
// Updated by the one thread recording with the allocator (Metal 4: one command buffer at a time per allocator).
enum { NVMTL4_REC_CB = 1024, NVMTL4_REC_ENCODER = 256, NVMTL4_REC_CMD = 64 };
@interface NVMTL4Allocator : NSObject <MTL4CommandAllocator> { @public id<MTLDevice> _dev; NSString *_label; uint64_t _bytes; } @end
@implementation NVMTL4Allocator
- (id<MTLDevice>)device { return _dev; }
- (NSString *)label { return _label; }
- (uint64_t)allocatedSize { return _bytes; }
- (void)reset { _bytes = 0; }
@end

enum { NVMTL4_KIND_NONE = 0, NVMTL4_KIND_ADDR = 1, NVMTL4_KIND_HANDLE = 2 };
API_AVAILABLE(macos(26.0))
@interface NVMTL4ArgumentTable : NSObject <MTL4ArgumentTable> {
    @public id<MTLDevice> _dev; NSString *_label; NSUInteger _nb, _nt, _ns;
    uint8_t *_bk, *_tk, *_sk; uint64_t *_b, *_t, *_s; NSUInteger *_stride; BOOL *_hasStride; uint64_t _ver;
}
@end
@implementation NVMTL4ArgumentTable
- (instancetype)initWithDescriptor:(MTL4ArgumentTableDescriptor *)d device:(id<MTLDevice>)dev {
    if (!(self = [super init])) return nil;
    _dev = dev; _label = [d.label copy];
    _nb = MIN(d.maxBufferBindCount, (NSUInteger)64); _nt = MIN(d.maxTextureBindCount, (NSUInteger)256); _ns = MIN(d.maxSamplerStateBindCount, (NSUInteger)64);
    _bk = calloc(_nb + 1, 1); _tk = calloc(_nt + 1, 1); _sk = calloc(_ns + 1, 1);
    _b = calloc(_nb + 1, 8); _t = calloc(_nt + 1, 8); _s = calloc(_ns + 1, 8);
    _stride = calloc(_nb + 1, sizeof(NSUInteger)); _hasStride = calloc(_nb + 1, sizeof(BOOL));
    _ver = 1;
    return self;
}
- (void)dealloc { free(_bk); free(_tk); free(_sk); free(_b); free(_t); free(_s); free(_stride); free(_hasStride); }
- (id<MTLDevice>)device { return _dev; }
- (NSString *)label { return _label; }
- (void)setAddress:(MTLGPUAddress)a atIndex:(NSUInteger)i {
    if (i >= _nb) { nvlog("Metal 4: argument table: buffer index %lu is past maxBufferBindCount %lu - ignored", (unsigned long)i, (unsigned long)_nb); return; }
    _bk[i] = a ? NVMTL4_KIND_ADDR : NVMTL4_KIND_NONE; _b[i] = a; _hasStride[i] = NO; _ver++;
}
- (void)setAddress:(MTLGPUAddress)a attributeStride:(NSUInteger)st atIndex:(NSUInteger)i {
    if (i >= _nb) { nvlog("Metal 4: argument table: buffer index %lu is past maxBufferBindCount %lu - ignored", (unsigned long)i, (unsigned long)_nb); return; }
    _bk[i] = a ? NVMTL4_KIND_ADDR : NVMTL4_KIND_NONE; _b[i] = a; _stride[i] = st; _hasStride[i] = YES; _ver++;
}
- (void)setResource:(MTLResourceID)r atBufferIndex:(NSUInteger)i {
    if (i >= _nb) { nvlog("Metal 4: argument table: buffer index %lu is past maxBufferBindCount %lu - ignored", (unsigned long)i, (unsigned long)_nb); return; }
    _bk[i] = r._impl ? NVMTL4_KIND_HANDLE : NVMTL4_KIND_NONE; _b[i] = r._impl; _hasStride[i] = NO; _ver++;
}
- (void)setTexture:(MTLResourceID)r atIndex:(NSUInteger)i {
    if (i >= _nt) { nvlog("Metal 4: argument table: texture index %lu is past maxTextureBindCount %lu - ignored", (unsigned long)i, (unsigned long)_nt); return; }
    _tk[i] = r._impl ? NVMTL4_KIND_HANDLE : NVMTL4_KIND_NONE; _t[i] = r._impl; _ver++;
}
- (void)setSamplerState:(MTLResourceID)r atIndex:(NSUInteger)i {
    if (i >= _ns) { nvlog("Metal 4: argument table: sampler index %lu is past maxSamplerStateBindCount %lu - ignored", (unsigned long)i, (unsigned long)_ns); return; }
    _sk[i] = r._impl ? NVMTL4_KIND_HANDLE : NVMTL4_KIND_NONE; _s[i] = r._impl; _ver++;
}
@end

// Stage selector for pushing a table: the Metal 3 encoder method family differs per stage only by name.
typedef NS_ENUM(int, NVMTL4Stage) { NVMTL4_ST_COMPUTE, NVMTL4_ST_VERTEX, NVMTL4_ST_FRAGMENT, NVMTL4_ST_TILE, NVMTL4_ST_OBJECT, NVMTL4_ST_MESH };

API_AVAILABLE(macos(26.0))
static void nvmtl_m4_push_table(NVMTL4ArgumentTable *t, id enc, NVMTL4Stage st)
{
    if (!t || !enc) return;
    for (NSUInteger i = 0; i < t->_nb; i++) {
        if (t->_bk[i] == NVMTL4_KIND_NONE) continue;
        if (t->_bk[i] == NVMTL4_KIND_HANDLE) {
            uint64_t h = t->_b[i];
            // setResource:atBufferIndex: names an acceleration structure, a visible or intersection function table by its
            // resource ID. A structure (noted in the address table at creation) is bound as the Metal 3 encoder binds one
            // (its header, the instance user-ID side table); a function table's resource ID is its buffer's address, and
            // the table is that buffer at offset 0. Any other ID: the shader reads the 8-byte handle.
            id<MTLBuffer> hb = nil; NSUInteger hoff = 0;
            if (nvmtl_m4_resolve(h, &hb, &hoff) && hoff == 0) {
                if ([(id)hb isKindOfClass:[NVMTLAccelerationStructure class]]) {
                    id<MTLAccelerationStructure> a = (id<MTLAccelerationStructure>)hb;
                    switch (st) {
                        case NVMTL4_ST_COMPUTE: [(id<MTLComputeCommandEncoder>)enc setAccelerationStructure:a atBufferIndex:i]; break;
                        case NVMTL4_ST_VERTEX: [(id<MTLRenderCommandEncoder>)enc setVertexAccelerationStructure:a atBufferIndex:i]; break;
                        case NVMTL4_ST_FRAGMENT: [(id<MTLRenderCommandEncoder>)enc setFragmentAccelerationStructure:a atBufferIndex:i]; break;
                        case NVMTL4_ST_TILE: [(id<MTLRenderCommandEncoder>)enc setTileAccelerationStructure:a atBufferIndex:i]; break;
                        case NVMTL4_ST_OBJECT: [(id<MTLRenderCommandEncoder>)enc setObjectBuffer:(id<MTLBuffer>)a offset:0 atIndex:i]; break;
                        case NVMTL4_ST_MESH: [(id<MTLRenderCommandEncoder>)enc setMeshBuffer:(id<MTLBuffer>)a offset:0 atIndex:i]; break;
                    }
                    continue;
                }
                switch (st) {
                    case NVMTL4_ST_COMPUTE: [(id<MTLComputeCommandEncoder>)enc setBuffer:hb offset:0 atIndex:i]; break;
                    case NVMTL4_ST_VERTEX: [(id<MTLRenderCommandEncoder>)enc setVertexBuffer:hb offset:0 atIndex:i]; break;
                    case NVMTL4_ST_FRAGMENT: [(id<MTLRenderCommandEncoder>)enc setFragmentBuffer:hb offset:0 atIndex:i]; break;
                    case NVMTL4_ST_OBJECT: [(id<MTLRenderCommandEncoder>)enc setObjectBuffer:hb offset:0 atIndex:i]; break;
                    case NVMTL4_ST_MESH: [(id<MTLRenderCommandEncoder>)enc setMeshBuffer:hb offset:0 atIndex:i]; break;
                    case NVMTL4_ST_TILE: [(id<MTLRenderCommandEncoder>)enc setTileBuffer:hb offset:0 atIndex:i]; break;
                }
                continue;
            }
            switch (st) {
                case NVMTL4_ST_COMPUTE: [(id<MTLComputeCommandEncoder>)enc setBytes:&h length:8 atIndex:i]; break;
                case NVMTL4_ST_VERTEX: [(id<MTLRenderCommandEncoder>)enc setVertexBytes:&h length:8 atIndex:i]; break;
                case NVMTL4_ST_FRAGMENT: [(id<MTLRenderCommandEncoder>)enc setFragmentBytes:&h length:8 atIndex:i]; break;
                case NVMTL4_ST_OBJECT: [(id<MTLRenderCommandEncoder>)enc setObjectBytes:&h length:8 atIndex:i]; break;
                case NVMTL4_ST_MESH: [(id<MTLRenderCommandEncoder>)enc setMeshBytes:&h length:8 atIndex:i]; break;
                case NVMTL4_ST_TILE: [(id<MTLRenderCommandEncoder>)enc setTileBytes:&h length:8 atIndex:i]; break;
            }
            continue;
        }
        id<MTLBuffer> b = nil; NSUInteger off = 0;
        if (!nvmtl_m4_resolve(t->_b[i], &b, &off)) { nvmtl_m4_unresolved("argument table", t->_b[i]); b = nil; off = 0; }
        switch (st) {
            case NVMTL4_ST_COMPUTE: [(id<MTLComputeCommandEncoder>)enc setBuffer:b offset:off atIndex:i]; break;
            case NVMTL4_ST_VERTEX:
                if (t->_hasStride[i]) [(id<MTLRenderCommandEncoder>)enc setVertexBuffer:b offset:off attributeStride:t->_stride[i] atIndex:i];
                else [(id<MTLRenderCommandEncoder>)enc setVertexBuffer:b offset:off atIndex:i];
                break;
            case NVMTL4_ST_FRAGMENT: [(id<MTLRenderCommandEncoder>)enc setFragmentBuffer:b offset:off atIndex:i]; break;
            case NVMTL4_ST_OBJECT: [(id<MTLRenderCommandEncoder>)enc setObjectBuffer:b offset:off atIndex:i]; break;
            case NVMTL4_ST_MESH: [(id<MTLRenderCommandEncoder>)enc setMeshBuffer:b offset:off atIndex:i]; break;
            case NVMTL4_ST_TILE: [(id<MTLRenderCommandEncoder>)enc setTileBuffer:b offset:off atIndex:i]; break;
        }
    }
    for (NSUInteger i = 0; i < t->_nt; i++) {
        if (t->_tk[i] == NVMTL4_KIND_NONE) continue;
        id<MTLTexture> x = (id<MTLTexture>)nvmtl_resid_lookup(t->_t[i]);
        if (!x) { nvlog("Metal 4: argument table: texture index %lu holds resource ID 0x%llx that is no live texture of this driver", (unsigned long)i, (unsigned long long)t->_t[i]); continue; }
        switch (st) {
            case NVMTL4_ST_COMPUTE: [(id<MTLComputeCommandEncoder>)enc setTexture:x atIndex:i]; break;
            case NVMTL4_ST_VERTEX: [(id<MTLRenderCommandEncoder>)enc setVertexTexture:x atIndex:i]; break;
            case NVMTL4_ST_FRAGMENT: [(id<MTLRenderCommandEncoder>)enc setFragmentTexture:x atIndex:i]; break;
            case NVMTL4_ST_OBJECT: [(id<MTLRenderCommandEncoder>)enc setObjectTexture:x atIndex:i]; break;
            case NVMTL4_ST_MESH: [(id<MTLRenderCommandEncoder>)enc setMeshTexture:x atIndex:i]; break;
            case NVMTL4_ST_TILE: [(id<MTLRenderCommandEncoder>)enc setTileTexture:x atIndex:i]; break;
        }
    }
    for (NSUInteger i = 0; i < t->_ns; i++) {
        if (t->_sk[i] == NVMTL4_KIND_NONE) continue;
        id<MTLSamplerState> x = (id<MTLSamplerState>)nvmtl_resid_lookup(t->_s[i]);
        if (!x) { nvlog("Metal 4: argument table: sampler index %lu holds resource ID 0x%llx that is no live sampler of this driver", (unsigned long)i, (unsigned long long)t->_s[i]); continue; }
        switch (st) {
            case NVMTL4_ST_COMPUTE: [(id<MTLComputeCommandEncoder>)enc setSamplerState:x atIndex:i]; break;
            case NVMTL4_ST_VERTEX: [(id<MTLRenderCommandEncoder>)enc setVertexSamplerState:x atIndex:i]; break;
            case NVMTL4_ST_FRAGMENT: [(id<MTLRenderCommandEncoder>)enc setFragmentSamplerState:x atIndex:i]; break;
            case NVMTL4_ST_OBJECT: [(id<MTLRenderCommandEncoder>)enc setObjectSamplerState:x atIndex:i]; break;
            case NVMTL4_ST_MESH: [(id<MTLRenderCommandEncoder>)enc setMeshSamplerState:x atIndex:i]; break;
            case NVMTL4_ST_TILE: [(id<MTLRenderCommandEncoder>)enc setTileSamplerState:x atIndex:i]; break;
        }
    }
}

// ---- command buffer -----------------------------------------------------------------------------------------------------
// One private serial queue per device carries every Metal 4 command buffer.
static id<MTLCommandQueue> nvmtl_m4_hidden_queue(id<MTLDevice> dev)
{
    static id<MTLCommandQueue> q; static dispatch_once_t once;
    dispatch_once(&once, ^{ q = [dev newCommandQueue]; if (q) q.label = @"Metal 4 commit queue"; });
    return q;
}

@class NVMTL4CommandBuffer;
API_AVAILABLE(macos(26.0))
@interface NVMTL4CommandBuffer : NSObject <MTL4CommandBuffer> {
    @public id<MTLDevice> _dev; NSString *_label; id<MTLCommandBuffer> _u; BOOL _begun, _ended, _committed;
    __weak id _openEnc; NSMutableArray *_sets; NSMutableArray *_groups; NVMTL4Allocator *_alloc;
}
- (id<MTLCommandBuffer>)nvmtlUnderlying;
@end
// Recording accounted to the command buffer's allocator (NVMTL4Allocator allocatedSize).
API_AVAILABLE(macos(26.0))
static inline void nvmtl_m4_rec(NVMTL4CommandBuffer *cb, uint64_t bytes) { NVMTL4Allocator *a = cb ? cb->_alloc : nil; if (a) a->_bytes += bytes; }

// The driver's command buffer under a Metal 4 one (or under a Metal 3 one, unchanged) - what MetalFX/DLSS record into.
static id<MTLCommandBuffer> nvmtl_m4_underlying(id cb)
{
    if (!cb) return nil;
    if (@available(macOS 26.0, *)) if ([cb isKindOfClass:[NVMTL4CommandBuffer class]]) return [(NVMTL4CommandBuffer *)cb nvmtlUnderlying];
    return cb;
}

// ---- compute / copy encoder ---------------------------------------------------------------------------------------------
API_AVAILABLE(macos(26.0))
@interface NVMTL4ComputeEncoder : NSObject <MTL4ComputeCommandEncoder> {
    @public NVMTL4CommandBuffer *_cb; int _kind; id _enc; NSString *_label; BOOL _ended;
    id<MTLComputePipelineState> _ps; NVMTL4ArgumentTable *_table; uint64_t _pushedVer; __weak NVMTL4ArgumentTable *_pushedTable; BOOL _needPush;
    NSMutableDictionary<NSNumber *, NSNumber *> *_tg;
}
@end

static NSSet<NSString *> *nvmtl_m4_blit_selectors(void)
{
    static NSSet *s; static dispatch_once_t once;
    dispatch_once(&once, ^{
        s = [NSSet setWithArray:@[
            @"copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:",
            @"copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:",
            @"copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:options:",
            @"copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:",
            @"copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:options:",
            @"copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toTexture:destinationSlice:destinationLevel:destinationOrigin:",
            @"copyFromTexture:sourceSlice:sourceLevel:toTexture:destinationSlice:destinationLevel:sliceCount:levelCount:",
            @"copyFromTexture:toTexture:", @"fillBuffer:range:value:", @"generateMipmapsForTexture:",
            @"optimizeContentsForCPUAccess:", @"optimizeContentsForCPUAccess:slice:level:",
            @"optimizeContentsForGPUAccess:", @"optimizeContentsForGPUAccess:slice:level:",
            @"copyIndirectCommandBuffer:sourceRange:destination:destinationIndex:",
            @"resetCommandsInBuffer:withRange:", @"optimizeIndirectCommandBuffer:withRange:",
        ]];
    });
    return s;
}

@implementation NVMTL4ComputeEncoder
- (instancetype)initWithCommandBuffer:(NVMTL4CommandBuffer *)cb { if ((self = [super init])) { _cb = cb; _tg = [NSMutableDictionary new]; } return self; }
- (id<MTL4CommandBuffer>)commandBuffer { return _cb; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)l { _label = [l copy]; if (_enc) [(id)_enc setLabel:l]; }
- (MTLStages)stages { return MTLStageDispatch | MTLStageBlit; }
- (void)nvmtlCloseUnderlying { if (_enc) { [(id)_enc endEncoding]; _enc = nil; _kind = 0; } }
// Open (or keep) the Metal 3 compute encoder, with the state set so far.
- (id<MTLComputeCommandEncoder>)nvmtlCompute {
    if (_kind == 1) return _enc;
    [self nvmtlCloseUnderlying];
    id<MTLComputeCommandEncoder> e = [_cb->_u computeCommandEncoder];
    _enc = e; _kind = 1; if (_label) e.label = _label;
    if (_ps) [e setComputePipelineState:_ps];
    [_tg enumerateKeysAndObjectsUsingBlock:^(NSNumber *k, NSNumber *v, BOOL *stop) { [e setThreadgroupMemoryLength:v.unsignedIntegerValue atIndex:k.unsignedIntegerValue]; }];
    _needPush = YES; nvmtl_m4_rec(_cb, NVMTL4_REC_ENCODER);
    return e;
}
- (id<MTLBlitCommandEncoder>)nvmtlBlit {
    if (_kind == 2) return _enc;
    [self nvmtlCloseUnderlying];
    id<MTLBlitCommandEncoder> e = [_cb->_u blitCommandEncoder];
    _enc = e; _kind = 2; if (_label) e.label = _label; nvmtl_m4_rec(_cb, NVMTL4_REC_ENCODER);
    return e;
}
// Acceleration structure builds, refits, copies and compacted-size queries: the Metal 3 acceleration structure encoder.
- (id<MTLAccelerationStructureCommandEncoder>)nvmtlAccel {
    if (_kind == 3) return _enc;
    [self nvmtlCloseUnderlying];
    id<MTLAccelerationStructureCommandEncoder> e = [_cb->_u accelerationStructureCommandEncoder];
    _enc = e; _kind = 3; if (_label) e.label = _label; nvmtl_m4_rec(_cb, NVMTL4_REC_ENCODER);
    return e;
}
- (void)nvmtlPush {
    nvmtl_m4_rec(_cb, NVMTL4_REC_CMD);
    id<MTLComputeCommandEncoder> e = [self nvmtlCompute];
    if (_needPush || _pushedTable != _table || (_table && _pushedVer != _table->_ver)) {
        if (_table) nvmtl_m4_push_table(_table, e, NVMTL4_ST_COMPUTE);
        _pushedTable = _table; _pushedVer = _table ? _table->_ver : 0; _needPush = NO;
    }
}
- (id)forwardingTargetForSelector:(SEL)sel {
    if ([nvmtl_m4_blit_selectors() containsObject:NSStringFromSelector(sel)]) { nvmtl_m4_rec(_cb, NVMTL4_REC_CMD); return [self nvmtlBlit]; }
    return nil;
}
- (void)setComputePipelineState:(id<MTLComputePipelineState>)ps { _ps = ps; if (_kind == 1) [(id<MTLComputeCommandEncoder>)_enc setComputePipelineState:ps]; }
- (void)setArgumentTable:(id<MTL4ArgumentTable>)t { _table = (NVMTL4ArgumentTable *)t; _needPush = YES; }
- (void)setThreadgroupMemoryLength:(NSUInteger)len atIndex:(NSUInteger)i { _tg[@(i)] = @(len); if (_kind == 1) [(id<MTLComputeCommandEncoder>)_enc setThreadgroupMemoryLength:len atIndex:i]; }
- (void)setImageblockWidth:(NSUInteger)w height:(NSUInteger)h { nvlog("Metal 4: compute setImageblockWidth:height: (tile shading) is not implemented"); }
- (void)dispatchThreadgroups:(MTLSize)g threadsPerThreadgroup:(MTLSize)t { [self nvmtlPush]; [(id<MTLComputeCommandEncoder>)_enc dispatchThreadgroups:g threadsPerThreadgroup:t]; }
- (void)dispatchThreads:(MTLSize)g threadsPerThreadgroup:(MTLSize)t { [self nvmtlPush]; [(id<MTLComputeCommandEncoder>)_enc dispatchThreads:g threadsPerThreadgroup:t]; }
- (void)dispatchThreadgroupsWithIndirectBuffer:(MTLGPUAddress)a threadsPerThreadgroup:(MTLSize)t {
    id<MTLBuffer> b = nil; NSUInteger off = 0;
    if (!nvmtl_m4_resolve(a, &b, &off)) { nvmtl_m4_unresolved("dispatchThreadgroupsWithIndirectBuffer", a); return; }
    [self nvmtlPush]; [(id<MTLComputeCommandEncoder>)_enc dispatchThreadgroupsWithIndirectBuffer:b indirectBufferOffset:off threadsPerThreadgroup:t];
}
- (void)dispatchThreadsWithIndirectBuffer:(MTLGPUAddress)a { nvlog("Metal 4: dispatchThreadsWithIndirectBuffer: (threads, not threadgroups, from a buffer) is not implemented - dispatch dropped"); }
- (void)executeCommandsInBuffer:(id<MTLIndirectCommandBuffer>)icb withRange:(NSRange)r { [self nvmtlPush]; [(id<MTLComputeCommandEncoder>)_enc executeCommandsInBuffer:icb withRange:r]; }
- (void)executeCommandsInBuffer:(id<MTLIndirectCommandBuffer>)icb indirectBuffer:(MTLGPUAddress)a {
    id<MTLBuffer> b = nil; NSUInteger off = 0;
    if (!nvmtl_m4_resolve(a, &b, &off)) { nvmtl_m4_unresolved("executeCommandsInBuffer", a); return; }
    [self nvmtlPush]; [(id<MTLComputeCommandEncoder>)_enc executeCommandsInBuffer:icb indirectBuffer:b indirectBufferOffset:off];
}
// Serial dispatch already orders everything the encoder records; a barrier needs no further command.
- (void)barrierAfterQueueStages:(MTLStages)a beforeStages:(MTLStages)b visibilityOptions:(MTL4VisibilityOptions)v {}
- (void)barrierAfterStages:(MTLStages)a beforeQueueStages:(MTLStages)b visibilityOptions:(MTL4VisibilityOptions)v {}
- (void)barrierAfterEncoderStages:(MTLStages)a beforeEncoderStages:(MTLStages)b visibilityOptions:(MTL4VisibilityOptions)v {}
- (void)updateFence:(id<MTLFence>)f afterEncoderStages:(MTLStages)s { if (!_enc) [self nvmtlCompute]; [(id)_enc updateFence:f]; }
- (void)waitForFence:(id<MTLFence>)f beforeEncoderStages:(MTLStages)s { if (!_enc) [self nvmtlCompute]; [(id)_enc waitForFence:f]; }
- (void)insertDebugSignpost:(NSString *)s {}
- (void)pushDebugGroup:(NSString *)s {}
- (void)popDebugGroup {}
- (void)writeTimestampWithGranularity:(MTL4TimestampGranularity)g intoHeap:(id<MTL4CounterHeap>)h atIndex:(NSUInteger)i {
    if (![(id)h isKindOfClass:[NVMTL4CounterHeap class]]) { nvlog("Metal 4: writeTimestamp into a heap this device did not make - dropped"); return; }
    [self nvmtlPush]; [(id<MTLComputeCommandEncoder>)_enc sampleCountersInBuffer:((NVMTL4CounterHeap *)h)->_sb atSampleIndex:i withBarrier:g == MTL4TimestampGranularityPrecise];
}
// Builds and refits take MTL4 descriptors (buffer ranges by GPU address): converted to the Metal 3 descriptors the Metal 3
// encoder builds from (nvmtl_m4_as_descriptor); a descriptor that does not convert is dropped with its reason logged.
- (BOOL)nvmtlAS:(MTL4AccelerationStructureDescriptor *)d scratch:(MTL4BufferRange)s what:(const char *)what
             m3:(MTLAccelerationStructureDescriptor **)m3 buffer:(id<MTLBuffer> *)sb offset:(NSUInteger *)so {
    const char *why = NULL;
    *m3 = nvmtl_m4_as_descriptor(d, &why); *sb = nil; *so = 0;
    if (!*m3) { nvlog("Metal 4: %s: %s - dropped", what, why ?: "descriptor not converted"); return NO; }
    if (s.bufferAddress && !nvmtl_m4_resolve(s.bufferAddress, sb, so)) { nvmtl_m4_unresolved(what, s.bufferAddress); return NO; }
    nvmtl_m4_rec(_cb, NVMTL4_REC_CMD);
    return YES;
}
- (void)buildAccelerationStructure:(id<MTLAccelerationStructure>)a descriptor:(MTL4AccelerationStructureDescriptor *)d scratchBuffer:(MTL4BufferRange)s {
    MTLAccelerationStructureDescriptor *m3; id<MTLBuffer> sb; NSUInteger so;
    if (![self nvmtlAS:d scratch:s what:"buildAccelerationStructure" m3:&m3 buffer:&sb offset:&so]) return;
    [[self nvmtlAccel] buildAccelerationStructure:a descriptor:m3 scratchBuffer:sb scratchBufferOffset:so];
}
- (void)refitAccelerationStructure:(id<MTLAccelerationStructure>)src descriptor:(MTL4AccelerationStructureDescriptor *)d
                       destination:(id<MTLAccelerationStructure>)dst scratchBuffer:(MTL4BufferRange)s {
    MTLAccelerationStructureDescriptor *m3; id<MTLBuffer> sb; NSUInteger so;
    if (![self nvmtlAS:d scratch:s what:"refitAccelerationStructure" m3:&m3 buffer:&sb offset:&so]) return;
    [[self nvmtlAccel] refitAccelerationStructure:src descriptor:m3 destination:dst scratchBuffer:sb scratchBufferOffset:so];
}
- (void)refitAccelerationStructure:(id<MTLAccelerationStructure>)src descriptor:(MTL4AccelerationStructureDescriptor *)d
                       destination:(id<MTLAccelerationStructure>)dst scratchBuffer:(MTL4BufferRange)s options:(MTLAccelerationStructureRefitOptions)o {
    MTLAccelerationStructureDescriptor *m3; id<MTLBuffer> sb; NSUInteger so;
    if (![self nvmtlAS:d scratch:s what:"refitAccelerationStructure" m3:&m3 buffer:&sb offset:&so]) return;
    [[self nvmtlAccel] refitAccelerationStructure:src descriptor:m3 destination:dst scratchBuffer:sb scratchBufferOffset:so options:o];
}
- (void)copyAccelerationStructure:(id<MTLAccelerationStructure>)src toAccelerationStructure:(id<MTLAccelerationStructure>)dst {
    nvmtl_m4_rec(_cb, NVMTL4_REC_CMD); [[self nvmtlAccel] copyAccelerationStructure:src toAccelerationStructure:dst];
}
- (void)copyAndCompactAccelerationStructure:(id<MTLAccelerationStructure>)src toAccelerationStructure:(id<MTLAccelerationStructure>)dst {
    nvmtl_m4_rec(_cb, NVMTL4_REC_CMD); [[self nvmtlAccel] copyAndCompactAccelerationStructure:src toAccelerationStructure:dst];
}
// Metal 4 writes the compacted size as a 64-bit value (Metal 3's form without a data type writes 32 bits).
- (void)writeCompactedAccelerationStructureSize:(id<MTLAccelerationStructure>)a toBuffer:(MTL4BufferRange)r {
    id<MTLBuffer> b = nil; NSUInteger off = 0;
    if (!nvmtl_m4_resolve(r.bufferAddress, &b, &off)) { nvmtl_m4_unresolved("writeCompactedAccelerationStructureSize", r.bufferAddress); return; }
    nvmtl_m4_rec(_cb, NVMTL4_REC_CMD);
    [[self nvmtlAccel] writeCompactedAccelerationStructureSize:a toBuffer:b offset:off sizeDataType:MTLDataTypeULong];
}
// MTLTensor copies: this device makes no tensors (machine learning), so there is nothing such a copy could name. Answered
// (an unanswered selector here aborted the app) and dropped.
- (void)copyFromTensor:(id<MTLTensor>)s sourceOrigin:(MTLTensorExtents *)so sourceDimensions:(MTLTensorExtents *)sd
              toTensor:(id<MTLTensor>)d destinationOrigin:(MTLTensorExtents *)dor destinationDimensions:(MTLTensorExtents *)dd {
    nvlog("Metal 4: copyFromTensor: tensors are not supported by this device - dropped");
}
- (void)copyFromTensor:(id<MTLTensor>)s sourceOrigin:(MTLTensorExtents *)so sourceDimensions:(MTLTensorExtents *)sd sourcePlane:(NSInteger)sp
              toTensor:(id<MTLTensor>)d destinationOrigin:(MTLTensorExtents *)dor destinationDimensions:(MTLTensorExtents *)dd destinationPlane:(NSInteger)dp {
    nvlog("Metal 4: copyFromTensor: tensors are not supported by this device - dropped");
}
- (void)endEncoding { if (_ended) return; _ended = YES; [self nvmtlCloseUnderlying]; _cb->_openEnc = nil; }
- (void)dealloc { if (!_ended) [self nvmtlCloseUnderlying]; }
@end

// ---- depth and stencil formats of Metal 4 render pipelines --------------------------------------------------------------
// A Metal 4 render (or mesh) pipeline descriptor has no depth or stencil pixel format: Metal 4 takes them from the render
// pass. This driver's pipelines carry the formats of their attachments (the Vulkan render pass is built from the pipeline,
// nvmtl_vk.c), so a pipeline made without them drew into a pass with a depth attachment as if it had none: no depth test,
// no depth writes. The compiler keeps the Metal 3 descriptor it built a pipeline from (nvmtl_m4_keep_base); a Metal 4 render
// encoder whose pass has a depth or stencil texture binds a variant of the pipeline built from that descriptor with the
// pass's formats, made once per pipeline and pair of formats (the first bind compiles it, later ones find it). A variant
// that cannot be built leaves the pipeline as it is (logged once per pipeline and formats). NVMTL_M4_DEPTH_VARIANT=0 binds
// the pipelines as they are (the behaviour before).
API_AVAILABLE(macos(26.0))
@interface NVMTL4PipelineBase : NSObject {
    @public id _desc; int _mesh; id<MTLDevice> _dev; NSMutableDictionary<NSNumber *, id> *_variants;
}
@end
@implementation NVMTL4PipelineBase @end
static char kNVMTL4Base;
static int nvmtl_m4_depth_variants_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("NVMTL_M4_DEPTH_VARIANT"); on = !(e && e[0] == '0');
        if (!on) nvlog("Metal 4: render pipelines bound without the pass's depth/stencil formats (NVMTL_M4_DEPTH_VARIANT=0)"); }
    return on;
}
// `desc` is the Metal 3 descriptor (MTLRenderPipelineDescriptor, or MTLMeshRenderPipelineDescriptor when `mesh`) `ps` was built from.
API_AVAILABLE(macos(26.0))
static void nvmtl_m4_keep_base(id ps, id desc, int mesh, id<MTLDevice> dev)
{
    if (!ps || !desc || !dev) return;
    NVMTL4PipelineBase *b = [NVMTL4PipelineBase new]; b->_desc = [desc copy]; b->_mesh = mesh; b->_dev = dev;
    objc_setAssociatedObject(ps, &kNVMTL4Base, b, OBJC_ASSOCIATION_RETAIN);
}
// The pipeline to bind for `ps` in a pass whose depth and stencil textures have formats `df` and `sf` (Invalid: none).
API_AVAILABLE(macos(26.0))
static id nvmtl_m4_depth_variant(id ps, MTLPixelFormat df, MTLPixelFormat sf)
{
    if (!ps || (df == MTLPixelFormatInvalid && sf == MTLPixelFormatInvalid) || !nvmtl_m4_depth_variants_on()) return ps;
    NVMTL4PipelineBase *b = objc_getAssociatedObject(ps, &kNVMTL4Base);
    if (!b) return ps;   // not built by a Metal 4 compiler (a Metal 3 pipeline, a tile pipeline): it carries what it was made with
    MTLRenderPipelineDescriptor *rd = b->_mesh ? nil : b->_desc; MTLMeshRenderPipelineDescriptor *md = b->_mesh ? b->_desc : nil;
    if ((rd ? rd.depthAttachmentPixelFormat : md.depthAttachmentPixelFormat) == df && (rd ? rd.stencilAttachmentPixelFormat : md.stencilAttachmentPixelFormat) == sf) return ps;
    NSNumber *key = @((uint64_t)df << 32 | (uint64_t)sf);
    @synchronized (b) {
        id v = b->_variants[key];
        if (v) return v == (id)kCFNull ? ps : v;
        id d = [b->_desc copy];
        [d setDepthAttachmentPixelFormat:df]; [d setStencilAttachmentPixelFormat:sf];
        NSError *e = nil;
        v = b->_mesh ? [b->_dev newRenderPipelineStateWithMeshDescriptor:d options:MTLPipelineOptionNone reflection:NULL error:&e]
                     : [b->_dev newRenderPipelineStateWithDescriptor:d error:&e];
        if (!b->_variants) b->_variants = [NSMutableDictionary new];
        b->_variants[key] = v ?: (id)kCFNull;
        if (!v) nvlog("Metal 4: render pipeline %p: no variant for depth format %lu / stencil format %lu (%s) - bound without them",
                      (__bridge void *)ps, (unsigned long)df, (unsigned long)sf, e.localizedDescription.UTF8String ?: "no error");
        else nvlog("Metal 4: render pipeline %p: variant %p for the pass's depth format %lu / stencil format %lu", (__bridge void *)ps, (__bridge void *)v,
                   (unsigned long)df, (unsigned long)sf);
        return v ?: ps;
    }
}

// ---- render encoder -----------------------------------------------------------------------------------------------------
API_AVAILABLE(macos(26.0))
@interface NVMTL4RenderEncoder : NSObject <MTL4RenderCommandEncoder> {
    @public NVMTL4CommandBuffer *_cb; id<MTLRenderCommandEncoder> _enc; NSString *_label; BOOL _ended;
    NVMTL4ArgumentTable *_tab[6]; __weak NVMTL4ArgumentTable *_pushedTab[6]; uint64_t _pushedVer[6];
    MTLPixelFormat _df, _sf; id _lastPs, _lastBound;   // the pass's depth / stencil formats; the last pipeline set and what was bound for it
}
@end
@implementation NVMTL4RenderEncoder
@dynamic tileHeight, tileWidth;   // nullmoth eb09012
- (id<MTL4CommandBuffer>)commandBuffer { return _cb; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)l { _label = [l copy]; _enc.label = l; }
- (id)forwardingTargetForSelector:(SEL)sel { return _enc; }   // every call whose signature Metal 3 shares: viewport, scissor, cull, depth bias, stencil, ...
- (void)nvmtlFlushStage:(NVMTL4Stage)st {
    NVMTL4ArgumentTable *t = _tab[st];
    if (!t) return;
    if (_pushedTab[st] == t && _pushedVer[st] == t->_ver) return;
    nvmtl_m4_push_table(t, _enc, st);
    _pushedTab[st] = t; _pushedVer[st] = t->_ver;
}
// The tile stage is pushed only by a tile dispatch (draws read none of it).
- (void)nvmtlFlush {
    nvmtl_m4_rec(_cb, NVMTL4_REC_CMD);
    for (int s = NVMTL4_ST_VERTEX; s <= NVMTL4_ST_MESH; s++) if (s != NVMTL4_ST_TILE) [self nvmtlFlushStage:(NVMTL4Stage)s];
}
// With a depth or stencil attachment, the pipeline's variant for the pass's formats (nvmtl_m4_depth_variant).
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)ps {
    if (_df != MTLPixelFormatInvalid || _sf != MTLPixelFormatInvalid) {
        if (ps != _lastPs) { _lastPs = ps; _lastBound = nvmtl_m4_depth_variant(ps, _df, _sf); }
        ps = _lastBound;
    }
    [_enc setRenderPipelineState:ps];
}
- (void)setArgumentTable:(id<MTL4ArgumentTable>)t atStages:(MTLRenderStages)stages {
    NVMTL4ArgumentTable *tab = (NVMTL4ArgumentTable *)t;
    struct { MTLRenderStages bit; NVMTL4Stage st; } m[] = { { MTLRenderStageVertex, NVMTL4_ST_VERTEX }, { MTLRenderStageFragment, NVMTL4_ST_FRAGMENT },
        { MTLRenderStageTile, NVMTL4_ST_TILE }, { MTLRenderStageObject, NVMTL4_ST_OBJECT }, { MTLRenderStageMesh, NVMTL4_ST_MESH } };
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) if (stages & m[i].bit) { _tab[m[i].st] = tab; _pushedTab[m[i].st] = nil; }
}
- (void)setColorAttachmentMap:(MTLLogicalToPhysicalColorAttachmentMap *)map { nvlog("Metal 4: setColorAttachmentMap: (logical-to-physical colour attachment mapping) is not implemented - identity kept"); }
- (void)drawPrimitives:(MTLPrimitiveType)p vertexStart:(NSUInteger)s vertexCount:(NSUInteger)c { [self nvmtlFlush]; [_enc drawPrimitives:p vertexStart:s vertexCount:c]; }
- (void)drawPrimitives:(MTLPrimitiveType)p vertexStart:(NSUInteger)s vertexCount:(NSUInteger)c instanceCount:(NSUInteger)n { [self nvmtlFlush]; [_enc drawPrimitives:p vertexStart:s vertexCount:c instanceCount:n]; }
- (void)drawPrimitives:(MTLPrimitiveType)p vertexStart:(NSUInteger)s vertexCount:(NSUInteger)c instanceCount:(NSUInteger)n baseInstance:(NSUInteger)bi { [self nvmtlFlush]; [_enc drawPrimitives:p vertexStart:s vertexCount:c instanceCount:n baseInstance:bi]; }
- (BOOL)nvmtlIndex:(MTLGPUAddress)a buffer:(id<MTLBuffer> *)b offset:(NSUInteger *)o what:(const char *)w {
    if (nvmtl_m4_resolve(a, b, o)) return YES;
    nvmtl_m4_unresolved(w, a); return NO;
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)p indexCount:(NSUInteger)n indexType:(MTLIndexType)t indexBuffer:(MTLGPUAddress)a indexBufferLength:(NSUInteger)len {
    id<MTLBuffer> b; NSUInteger o; if (![self nvmtlIndex:a buffer:&b offset:&o what:"drawIndexedPrimitives"]) return;
    [self nvmtlFlush]; [_enc drawIndexedPrimitives:p indexCount:n indexType:t indexBuffer:b indexBufferOffset:o];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)p indexCount:(NSUInteger)n indexType:(MTLIndexType)t indexBuffer:(MTLGPUAddress)a indexBufferLength:(NSUInteger)len instanceCount:(NSUInteger)ic {
    id<MTLBuffer> b; NSUInteger o; if (![self nvmtlIndex:a buffer:&b offset:&o what:"drawIndexedPrimitives"]) return;
    [self nvmtlFlush]; [_enc drawIndexedPrimitives:p indexCount:n indexType:t indexBuffer:b indexBufferOffset:o instanceCount:ic];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)p indexCount:(NSUInteger)n indexType:(MTLIndexType)t indexBuffer:(MTLGPUAddress)a indexBufferLength:(NSUInteger)len
                instanceCount:(NSUInteger)ic baseVertex:(NSInteger)bv baseInstance:(NSUInteger)bi {
    id<MTLBuffer> b; NSUInteger o; if (![self nvmtlIndex:a buffer:&b offset:&o what:"drawIndexedPrimitives"]) return;
    [self nvmtlFlush]; [_enc drawIndexedPrimitives:p indexCount:n indexType:t indexBuffer:b indexBufferOffset:o instanceCount:ic baseVertex:bv baseInstance:bi];
}
- (void)drawPrimitives:(MTLPrimitiveType)p indirectBuffer:(MTLGPUAddress)a {
    id<MTLBuffer> b; NSUInteger o; if (![self nvmtlIndex:a buffer:&b offset:&o what:"drawPrimitives indirect"]) return;
    [self nvmtlFlush]; [_enc drawPrimitives:p indirectBuffer:b indirectBufferOffset:o];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)p indexType:(MTLIndexType)t indexBuffer:(MTLGPUAddress)a indexBufferLength:(NSUInteger)len indirectBuffer:(MTLGPUAddress)ia {
    id<MTLBuffer> b, ib; NSUInteger o, io;
    if (![self nvmtlIndex:a buffer:&b offset:&o what:"drawIndexedPrimitives indirect index"] || ![self nvmtlIndex:ia buffer:&ib offset:&io what:"drawIndexedPrimitives indirect args"]) return;
    [self nvmtlFlush]; [_enc drawIndexedPrimitives:p indexType:t indexBuffer:b indexBufferOffset:o indirectBuffer:ib indirectBufferOffset:io];
}
- (void)executeCommandsInBuffer:(id<MTLIndirectCommandBuffer>)icb withRange:(NSRange)r { [self nvmtlFlush]; [_enc executeCommandsInBuffer:icb withRange:r]; }
- (void)executeCommandsInBuffer:(id<MTLIndirectCommandBuffer>)icb indirectBuffer:(MTLGPUAddress)a {
    id<MTLBuffer> b; NSUInteger o; if (![self nvmtlIndex:a buffer:&b offset:&o what:"executeCommandsInBuffer"]) return;
    [self nvmtlFlush]; [_enc executeCommandsInBuffer:icb indirectBuffer:b indirectBufferOffset:o];
}
- (void)setObjectThreadgroupMemoryLength:(NSUInteger)len atIndex:(NSUInteger)i { [_enc setObjectThreadgroupMemoryLength:len atIndex:i]; }
- (void)drawMeshThreadgroups:(MTLSize)g threadsPerObjectThreadgroup:(MTLSize)o threadsPerMeshThreadgroup:(MTLSize)m { [self nvmtlFlush]; [_enc drawMeshThreadgroups:g threadsPerObjectThreadgroup:o threadsPerMeshThreadgroup:m]; }
- (void)drawMeshThreads:(MTLSize)g threadsPerObjectThreadgroup:(MTLSize)o threadsPerMeshThreadgroup:(MTLSize)m { [self nvmtlFlush]; [_enc drawMeshThreads:g threadsPerObjectThreadgroup:o threadsPerMeshThreadgroup:m]; }
- (void)drawMeshThreadgroupsWithIndirectBuffer:(MTLGPUAddress)a threadsPerObjectThreadgroup:(MTLSize)o threadsPerMeshThreadgroup:(MTLSize)m {
    id<MTLBuffer> b; NSUInteger off; if (![self nvmtlIndex:a buffer:&b offset:&off what:"drawMeshThreadgroupsWithIndirectBuffer"]) return;
    [self nvmtlFlush]; [_enc drawMeshThreadgroupsWithIndirectBuffer:b indirectBufferOffset:off threadsPerObjectThreadgroup:o threadsPerMeshThreadgroup:m];
}
// A tile dispatch: the tile stage's argument table, then the Metal 3 encoder's render-pass splitting (NVMTLTile.m).
- (void)dispatchThreadsPerTile:(MTLSize)s { [self nvmtlFlushStage:NVMTL4_ST_TILE]; [_enc dispatchThreadsPerTile:s]; }
- (void)barrierAfterQueueStages:(MTLStages)a beforeStages:(MTLStages)b visibilityOptions:(MTL4VisibilityOptions)v {}
- (void)barrierAfterStages:(MTLStages)a beforeQueueStages:(MTLStages)b visibilityOptions:(MTL4VisibilityOptions)v {}
// A barrier between draws of one render pass: the Metal 3 encoder orders its draws; texture self-dependencies go through
// the encoder's own barrier when the app marks them.
- (void)barrierAfterEncoderStages:(MTLStages)a beforeEncoderStages:(MTLStages)b visibilityOptions:(MTL4VisibilityOptions)v {
    if ([_enc respondsToSelector:@selector(memoryBarrierWithScope:afterStages:beforeStages:)])
        [_enc memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures | MTLBarrierScopeRenderTargets afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b];
}
- (void)updateFence:(id<MTLFence>)f afterEncoderStages:(MTLStages)s { [_enc updateFence:f afterStages:(MTLRenderStages)s]; }
- (void)waitForFence:(id<MTLFence>)f beforeEncoderStages:(MTLStages)s { [_enc waitForFence:f beforeStages:(MTLRenderStages)s]; }
- (void)insertDebugSignpost:(NSString *)s {}
- (void)pushDebugGroup:(NSString *)s {}
- (void)popDebugGroup {}
- (void)writeTimestampWithGranularity:(MTL4TimestampGranularity)g afterStage:(MTLRenderStages)st intoHeap:(id<MTL4CounterHeap>)h atIndex:(NSUInteger)i {
    if (![(id)h isKindOfClass:[NVMTL4CounterHeap class]]) { nvlog("Metal 4: writeTimestamp into a heap this device did not make - dropped"); return; }
    [self nvmtlFlush]; [(id<MTLRenderCommandEncoder>)_enc sampleCountersInBuffer:((NVMTL4CounterHeap *)h)->_sb atSampleIndex:i withBarrier:st != MTLRenderStageVertex];
}
- (void)endEncoding { if (_ended) return; _ended = YES; [_enc endEncoding]; _cb->_openEnc = nil; }
- (void)dealloc { if (!_ended) [_enc endEncoding]; }
@end

// ---- command buffer methods ---------------------------------------------------------------------------------------------
@implementation NVMTL4CommandBuffer
- (id<MTLDevice>)device { return _dev; }
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)l { _label = [l copy]; _u.label = l; }
- (id<MTLCommandBuffer>)nvmtlUnderlying {
    if (!_u) { _u = [nvmtl_m4_hidden_queue(_dev) commandBuffer]; if (_label) _u.label = _label; }
    return _u;
}
// Contract with the MetalFX side: the Metal 3 recording object between begin and end, nil outside that window.
- (NVMTLCommandBuffer *)nvmtl_recordingCommandBuffer { return (_begun && !_ended && [_u isKindOfClass:[NVMTLCommandBuffer class]]) ? (NVMTLCommandBuffer *)_u : nil; }
- (void)beginCommandBufferWithAllocator:(id<MTL4CommandAllocator>)a {
    if (_committed) { nvlog("Metal 4: beginCommandBufferWithAllocator: on a command buffer that was committed - a new recording starts"); _u = nil; _committed = NO; }
    _u = nil; [self nvmtlUnderlying]; _begun = YES; _ended = NO; [_sets removeAllObjects];
    _alloc = [(id)a isKindOfClass:[NVMTL4Allocator class]] ? (NVMTL4Allocator *)a : nil;
    nvmtl_m4_rec(self, NVMTL4_REC_CB);
}
- (void)beginCommandBufferWithAllocator:(id<MTL4CommandAllocator>)a options:(MTL4CommandBufferOptions *)o { [self beginCommandBufferWithAllocator:a]; }
- (void)endCommandBuffer {
    if (_openEnc) { nvlog("Metal 4: endCommandBuffer with an open encoder - ended for the app"); [(id)_openEnc endEncoding]; }
    _ended = YES;
}
- (id<MTL4ComputeCommandEncoder>)computeCommandEncoder {
    if (!_begun) { nvlog("Metal 4: computeCommandEncoder before beginCommandBufferWithAllocator:"); return nil; }
    NVMTL4ComputeEncoder *e = [[NVMTL4ComputeEncoder alloc] initWithCommandBuffer:self];
    [self nvmtlUnderlying]; _openEnc = e; return e;
}
- (id<MTL4RenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTL4RenderPassDescriptor *)d {
    return [self renderCommandEncoderWithDescriptor:d options:MTL4RenderEncoderOptionNone];
}
// A pass suspended in one encoder and resumed in the next (possibly in a later command buffer of the same commit: Metal 4's
// way of encoding one pass from several threads) is one pass on Apple GPUs. Here each encoder is a Metal 3 pass of its own,
// in commit order on the one queue, so the attachments are carried between the parts: a suspending part stores every
// attachment (its store actions, resolves included, belong to the part that finishes the pass), a resuming part loads
// every attachment (its load actions belong to the part that began it) and accumulates the visibility results.
- (id<MTL4RenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTL4RenderPassDescriptor *)d options:(MTL4RenderEncoderOptions)o {
    if (!_begun) { nvlog("Metal 4: renderCommandEncoderWithDescriptor: before beginCommandBufferWithAllocator:"); return nil; }
    const BOOL suspend = (o & MTL4RenderEncoderOptionSuspending) != 0, resume = (o & MTL4RenderEncoderOptionResuming) != 0;
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    for (NSUInteger i = 0; i < 8; i++) {
        MTLRenderPassColorAttachmentDescriptor *c = d.colorAttachments[i];
        if (!c.texture) continue;
        if (suspend || resume) { c = [c copy]; if (resume) c.loadAction = MTLLoadActionLoad; if (suspend) c.storeAction = MTLStoreActionStore; }
        p.colorAttachments[i] = c;
    }
    MTLRenderPassDepthAttachmentDescriptor *z = d.depthAttachment;
    if (z.texture) {
        if (suspend || resume) { z = [z copy]; if (resume) z.loadAction = MTLLoadActionLoad; if (suspend) z.storeAction = MTLStoreActionStore; }
        p.depthAttachment = z;
    }
    MTLRenderPassStencilAttachmentDescriptor *s = d.stencilAttachment;
    if (s.texture) {
        if (suspend || resume) { s = [s copy]; if (resume) s.loadAction = MTLLoadActionLoad; if (suspend) s.storeAction = MTLStoreActionStore; }
        p.stencilAttachment = s;
    }
    if ((suspend || resume) && nvmtl_m4_said_once(1))
        nvlog("Metal 4: suspending/resuming render encoders: each part is a pass of its own, the attachments stored and loaded between them");
    p.renderTargetArrayLength = d.renderTargetArrayLength; p.imageblockSampleLength = d.imageblockSampleLength;
    p.threadgroupMemoryLength = d.threadgroupMemoryLength; p.tileWidth = d.tileWidth; p.tileHeight = d.tileHeight;
    p.defaultRasterSampleCount = d.defaultRasterSampleCount; p.renderTargetWidth = d.renderTargetWidth; p.renderTargetHeight = d.renderTargetHeight;
    p.rasterizationRateMap = d.rasterizationRateMap; p.visibilityResultBuffer = d.visibilityResultBuffer;
    p.visibilityResultType = resume ? MTLVisibilityResultTypeAccumulate : d.visibilityResultType;
    MTLSamplePosition sp[16]; const NSUInteger nsp = [d getSamplePositions:NULL count:0];
    if (nsp && nsp <= 16) { [d getSamplePositions:sp count:nsp]; [p setSamplePositions:sp count:nsp]; }
    id<MTLRenderCommandEncoder> r = [[self nvmtlUnderlying] renderCommandEncoderWithDescriptor:p];
    if (!r) return nil;
    NVMTL4RenderEncoder *e = [NVMTL4RenderEncoder new]; e->_cb = self; e->_enc = r; _openEnc = e;
    e->_df = z.texture ? z.texture.pixelFormat : MTLPixelFormatInvalid; e->_sf = s.texture ? s.texture.pixelFormat : MTLPixelFormatInvalid;
    nvmtl_m4_rec(self, NVMTL4_REC_ENCODER);
    return e;
}
- (id<MTL4MachineLearningCommandEncoder>)machineLearningCommandEncoder { nvlog("Metal 4: machine learning encoders are not supported by this device (no machine learning pipelines) -> nil"); return nil; }
- (void)useResidencySet:(id<MTLResidencySet>)s { if (!_sets) _sets = [NSMutableArray new]; if (s) [_sets addObject:s]; }   // held until commit; residency is implicit here
- (void)useResidencySets:(const id<MTLResidencySet> __unsafe_unretained [])s count:(NSUInteger)n { for (NSUInteger i = 0; i < n; i++) [self useResidencySet:s[i]]; }
- (void)pushDebugGroup:(NSString *)s { [[self nvmtlUnderlying] pushDebugGroup:s]; }
- (void)popDebugGroup { [[self nvmtlUnderlying] popDebugGroup]; }
- (void)writeTimestampIntoHeap:(id<MTL4CounterHeap>)h atIndex:(NSUInteger)i {
    if (![(id)h isKindOfClass:[NVMTL4CounterHeap class]]) { nvlog("Metal 4: writeTimestamp into a heap this device did not make - dropped"); return; }
    id<MTLBlitCommandEncoder> e = [[self nvmtlUnderlying] blitCommandEncoder];   // a command buffer level timestamp sits between encoders
    [e sampleCountersInBuffer:((NVMTL4CounterHeap *)h)->_sb atSampleIndex:i withBarrier:YES]; [e endEncoding];
}
// The resolve is done on the CPU when this command buffer has completed (the timestamps are read back then, as the Metal 3 counters
// are), so the destination must be CPU-visible; the fences are not needed for that order and are ignored.
- (void)resolveCounterHeap:(id<MTL4CounterHeap>)h withRange:(NSRange)r intoBuffer:(MTL4BufferRange)b waitFence:(id<MTLFence>)w updateFence:(id<MTLFence>)u {
    id<MTLBuffer> dst = nil; NSUInteger off = 0;
    if (![(id)h isKindOfClass:[NVMTL4CounterHeap class]] || !nvmtl_m4_resolve(b.bufferAddress, &dst, &off) || !dst.contents || !nvmtl_heap_resolve_fits(r.length, off, dst.length)) {
        nvlog("Metal 4: resolveCounterHeap: unusable heap, range or destination (it must be CPU-visible and hold %lu entries) - dropped", (unsigned long)r.length); return; }
    id<MTL4CounterHeap> heap = h;
    [[self nvmtlUnderlying] addCompletedHandler:^(id<MTLCommandBuffer> cb) {
        NSData *d = [heap resolveCounterRange:r];
        if (d.length == r.length * 8u) memcpy((uint8_t *)dst.contents + off, d.bytes, d.length); else nvlog("Metal 4: resolveCounterHeap: the timestamps could not be read back");
    }];
}
@end

// ---- commit feedback ----------------------------------------------------------------------------------------------------
API_AVAILABLE(macos(26.0))
@interface NVMTL4Feedback : NSObject <MTL4CommitFeedback> { @public NSError *_err; CFTimeInterval _t0, _t1; } @end
@implementation NVMTL4Feedback
- (NSError *)error { return _err; }
- (CFTimeInterval)GPUStartTime { return _t0; }
- (CFTimeInterval)GPUEndTime { return _t1; }
@end

// MTL4CommitOptions keeps its feedback handlers in a private object: on macOS 26 and 27 an _MTL4CommitFeedbackDispatch
// (ivar _commitFeedbackDispatch, nil until a handler is added) that holds the blocks in a C++ vector and runs them with
// -executeBlocksWithCommitFeedback:. Before, that object was taken for an NSArray of blocks (wrapped as @[object]) and called
// as a block: every commit with a feedback handler crashed the app on the feedback queue. The sink is the object as found
// (the dispatch object, or an NSArray of blocks / one block should a later macOS keep them that way); nil: no handlers.
API_AVAILABLE(macos(26.0))
static id nvmtl_m4_feedback_sink(MTL4CommitOptions *o)
{
    if (!o) return nil;
    static Ivar iv; static dispatch_once_t once;
    dispatch_once(&once, ^{
        if ([MTL4CommitOptions instancesRespondToSelector:@selector(commitFeedbackDispatch)]) return;   // the getter, below
        unsigned n = 0; Ivar *l = class_copyIvarList([MTL4CommitOptions class], &n);
        for (unsigned i = 0; i < n; i++) { const char *nm = ivar_getName(l[i]); if (nm && (strstr(nm, "andler") || strstr(nm, "eedback"))) { iv = l[i]; break; } }
        free(l);
        if (!iv) nvlog("Metal 4: MTL4CommitOptions has no feedback handler store this driver recognises - commit feedback handlers will not run");
    });
    if ([o respondsToSelector:@selector(commitFeedbackDispatch)]) return [(id)o performSelector:@selector(commitFeedbackDispatch)];
    return iv ? object_getIvar(o, iv) : nil;
}
static BOOL nvmtl_m4_is_block(id v)
{
    static Class blk; static dispatch_once_t once;
    dispatch_once(&once, ^{ blk = NSClassFromString(@"NSBlock"); });
    return v && blk && [v isKindOfClass:blk];
}
// Runs the sink's handlers with `fb`.
API_AVAILABLE(macos(26.0))
static void nvmtl_m4_feedback_run(id sink, id<MTL4CommitFeedback> fb)
{
    if ([sink respondsToSelector:@selector(executeBlocksWithCommitFeedback:)]) { [sink performSelector:@selector(executeBlocksWithCommitFeedback:) withObject:fb]; return; }
    if ([sink isKindOfClass:[NSArray class]]) { for (id h in (NSArray *)sink) if (nvmtl_m4_is_block(h)) ((MTL4CommitFeedbackHandler)h)(fb); return; }
    if (nvmtl_m4_is_block(sink)) { ((MTL4CommitFeedbackHandler)sink)(fb); return; }
    if (nvmtl_m4_said_once(2)) nvlog("Metal 4: commit feedback handlers are kept in a %s this driver cannot run - not called", object_getClassName(sink));
}
// One commit's feedback: delivered once, when the last of its command buffers has completed, with the first command
// buffer's GPU start, the last one's GPU end and the first error any of them reported.
API_AVAILABLE(macos(26.0))
@interface NVMTL4CommitBox : NSObject { @public os_unfair_lock _lock; NSUInteger _left; CFTimeInterval _t0, _t1; NSError *_err; id _sink; dispatch_queue_t _q; } @end
@implementation NVMTL4CommitBox @end
API_AVAILABLE(macos(26.0))
static void nvmtl_m4_commit_done(NVMTL4CommitBox *b, id<MTLCommandBuffer> done)
{
    BOOL fire = NO;
    os_unfair_lock_lock(&b->_lock);
    if (done) {
        const CFTimeInterval t0 = done.GPUStartTime, t1 = done.GPUEndTime;
        if (t0 > 0 && (b->_t0 <= 0 || t0 < b->_t0)) b->_t0 = t0;
        if (t1 > b->_t1) b->_t1 = t1;
        if (!b->_err && done.error) b->_err = done.error;
    }
    if (b->_left && --b->_left == 0) fire = YES;
    os_unfair_lock_unlock(&b->_lock);
    if (!fire) return;
    NVMTL4Feedback *fb = [NVMTL4Feedback new]; fb->_err = b->_err; fb->_t0 = b->_t0; fb->_t1 = b->_t1 >= b->_t0 ? b->_t1 : b->_t0;
    id sink = b->_sink;
    dispatch_async(b->_q, ^{ nvmtl_m4_feedback_run(sink, fb); });
}

// ---- queue --------------------------------------------------------------------------------------------------------------
API_AVAILABLE(macos(26.0))
@interface NVMTL4Queue : NSObject <MTL4CommandQueue> { @public id<MTLDevice> _dev; NSString *_label; dispatch_queue_t _fb; NSMutableArray *_sets; } @end
@implementation NVMTL4Queue
- (id<MTLDevice>)device { return _dev; }
- (NSString *)label { return _label; }
- (void)commit:(const id<MTL4CommandBuffer> __unsafe_unretained [])cbs count:(NSUInteger)n { [self commit:cbs count:n options:[MTL4CommitOptions new]]; }
- (void)commit:(const id<MTL4CommandBuffer> __unsafe_unretained [])cbs count:(NSUInteger)n options:(MTL4CommitOptions *)options {
    id sink = nvmtl_m4_feedback_sink(options);
    NVMTL4CommitBox *box = nil;
    if (sink) {
        box = [NVMTL4CommitBox new]; box->_lock = OS_UNFAIR_LOCK_INIT; box->_sink = sink;
        box->_q = _fb ?: dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0);
        box->_left = 1;   // this call's own share, released after the loop: the feedback cannot fire before every command buffer is counted
    }
    for (NSUInteger i = 0; i < n; i++) {
        NVMTL4CommandBuffer *c = (NVMTL4CommandBuffer *)cbs[i];
        if (![c isKindOfClass:[NVMTL4CommandBuffer class]]) { nvlog("Metal 4: commit: a command buffer that is not this driver's - skipped"); continue; }
        if (!c->_ended) { nvlog("Metal 4: commit: a command buffer that was not ended (endCommandBuffer) - ended for the app"); [c endCommandBuffer]; }
        id<MTLCommandBuffer> u = c->_u;
        if (!u) { nvlog("Metal 4: commit: an empty command buffer"); continue; }
        NSArray *sets = [c->_sets copy];                                    // keep the sets alive until the GPU is done
        if (box) { os_unfair_lock_lock(&box->_lock); box->_left++; os_unfair_lock_unlock(&box->_lock); }
        [u addCompletedHandler:^(id<MTLCommandBuffer> done) {
            (void)sets;
            if (box) nvmtl_m4_commit_done(box, done);
        }];
        c->_committed = YES; c->_u = nil; c->_begun = NO;                   // a later begin starts a fresh recording
        [u commit];
    }
    if (box) nvmtl_m4_commit_done(box, nil);
}
// Queue-level waits and signals ride a command buffer of their own on the private queue, so they order against commits.
- (void)signalEvent:(id<MTLEvent>)e value:(uint64_t)v {
    id<MTLCommandBuffer> c = [nvmtl_m4_hidden_queue(_dev) commandBuffer]; [c encodeSignalEvent:e value:v]; [c commit];
}
- (void)waitForEvent:(id<MTLEvent>)e value:(uint64_t)v {
    id<MTLCommandBuffer> c = [nvmtl_m4_hidden_queue(_dev) commandBuffer]; [c encodeWaitForEvent:e value:v]; [c commit];
}
// The app presents the drawable itself after signalDrawable:. The drawable's contents are flushed by a command buffer that
// presents nothing, so the later -present finds the frame complete.
- (void)signalDrawable:(id<MTLDrawable>)d {
    id<MTLCommandBuffer> c = [nvmtl_m4_hidden_queue(_dev) commandBuffer];
    if ([c isKindOfClass:[NVMTLCommandBuffer class]]) [(NVMTLCommandBuffer *)c nvmtlRecordDrawable:d presentation:^{}];
    [c commit];
}
- (void)waitForDrawable:(id<MTLDrawable>)d {}
- (void)addResidencySet:(id<MTLResidencySet>)s { @synchronized (self) { if (!_sets) _sets = [NSMutableArray new]; if (s && ![_sets containsObject:s]) [_sets addObject:s]; } }
- (void)addResidencySets:(const id<MTLResidencySet> __unsafe_unretained [])s count:(NSUInteger)n { for (NSUInteger i = 0; i < n; i++) [self addResidencySet:s[i]]; }
- (void)removeResidencySet:(id<MTLResidencySet>)s { @synchronized (self) { [_sets removeObject:s]; } }
- (void)removeResidencySets:(const id<MTLResidencySet> __unsafe_unretained [])s count:(NSUInteger)n { for (NSUInteger i = 0; i < n; i++) [self removeResidencySet:s[i]]; }
// Placement sparse textures (NVMTL_SPARSE_TEXTURES=1, NVMTLSparse.m): the mappings ride a command buffer of the private
// queue, like the waits and signals above, so they order against commits
- (void)updateTextureMappings:(id<MTLTexture>)t heap:(id<MTLHeap>)h operations:(const MTL4UpdateSparseTextureMappingOperation [])o count:(NSUInteger)n {
    if (!nvmtl_vk_sparse_tex()) { nvlog("Metal 4: sparse texture mapping updates need NVMTL_SPARSE_TEXTURES=1 - ignored"); return; }
    id<MTLCommandBuffer> c = [nvmtl_m4_hidden_queue(_dev) commandBuffer];
    if (nvmtl_sparse_m4_update(c, t, h, o, n)) [c commit];
}
- (void)copyTextureMappingsFromTexture:(id<MTLTexture>)s toTexture:(id<MTLTexture>)d operations:(const MTL4CopySparseTextureMappingOperation [])o count:(NSUInteger)n {
    if (!nvmtl_vk_sparse_tex()) { nvlog("Metal 4: sparse texture mapping copies need NVMTL_SPARSE_TEXTURES=1 - ignored"); return; }
    id<MTLCommandBuffer> c = [nvmtl_m4_hidden_queue(_dev) commandBuffer];
    if (nvmtl_sparse_m4_copy(c, s, d, o, n)) [c commit];
}
// Placement sparse buffers (NVMTL_SPARSE_TEXTURES=1 with sparseResidencyBuffer, NVMTLSparse.m), the same way
- (void)updateBufferMappings:(id<MTLBuffer>)b heap:(id<MTLHeap>)h operations:(const MTL4UpdateSparseBufferMappingOperation [])o count:(NSUInteger)n {
    if (!nvmtl_vk_sparse_buf()) { nvlog("Metal 4: sparse buffer mapping updates need NVMTL_SPARSE_TEXTURES=1 and sparse residency buffers - ignored"); return; }
    id<MTLCommandBuffer> c = [nvmtl_m4_hidden_queue(_dev) commandBuffer];
    if (nvmtl_sparse_m4_buffer_update(c, b, h, o, n)) [c commit];
}
- (void)copyBufferMappingsFromBuffer:(id<MTLBuffer>)s toBuffer:(id<MTLBuffer>)d operations:(const MTL4CopySparseBufferMappingOperation [])o count:(NSUInteger)n {
    if (!nvmtl_vk_sparse_buf()) { nvlog("Metal 4: sparse buffer mapping copies need NVMTL_SPARSE_TEXTURES=1 and sparse residency buffers - ignored"); return; }
    id<MTLCommandBuffer> c = [nvmtl_m4_hidden_queue(_dev) commandBuffer];
    if (nvmtl_sparse_m4_buffer_copy(c, s, d, o, n)) [c commit];
}
@end

// ---- compiler -----------------------------------------------------------------------------------------------------------
API_AVAILABLE(macos(26.0))
@interface NVMTL4CompilerTask : NSObject <MTL4CompilerTask> { @public id<MTL4Compiler> _comp; dispatch_semaphore_t _done; MTL4CompilerTaskStatus _st; } @end
@implementation NVMTL4CompilerTask
- (id<MTL4Compiler>)compiler { return _comp; }
- (MTL4CompilerTaskStatus)status { return _st; }
- (void)waitUntilCompleted { if (_done) dispatch_semaphore_wait(_done, DISPATCH_TIME_FOREVER), dispatch_semaphore_signal(_done); }
@end

API_AVAILABLE(macos(26.0))
@interface NVMTL4Compiler : NSObject <MTL4Compiler> { @public id<MTLDevice> _dev; NSString *_label; id<MTL4PipelineDataSetSerializer> _ser; } @end

// A Metal 4 function descriptor as a Metal 3 function.
API_AVAILABLE(macos(26.0))
static id<MTLFunction> nvmtl_m4_function(MTL4FunctionDescriptor *fd, NSError **err)
{
    if (!fd) return nil;
    if ([fd isKindOfClass:[MTL4LibraryFunctionDescriptor class]]) {
        MTL4LibraryFunctionDescriptor *l = (MTL4LibraryFunctionDescriptor *)fd;
        id<MTLFunction> f = l.name ? [l.library newFunctionWithName:l.name] : nil;
        if (!f && err) *err = [NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorFunctionNotFound userInfo:@{ NSLocalizedDescriptionKey: [NSString stringWithFormat:@"Function '%@' not found in the library", l.name ?: @"(nil)"] }];
        return f;
    }
    if ([fd isKindOfClass:[MTL4SpecializedFunctionDescriptor class]]) {
        MTL4SpecializedFunctionDescriptor *s = (MTL4SpecializedFunctionDescriptor *)fd;
        if (![s.functionDescriptor isKindOfClass:[MTL4LibraryFunctionDescriptor class]]) {
            if (err) *err = [NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorUnsupported userInfo:@{ NSLocalizedDescriptionKey: @"Metal 4: a specialized function must wrap a library function descriptor" }];
            return nil;
        }
        MTL4LibraryFunctionDescriptor *l = (MTL4LibraryFunctionDescriptor *)s.functionDescriptor;
        MTLFunctionDescriptor *d = [MTLFunctionDescriptor functionDescriptor];
        d.name = l.name; d.specializedName = s.specializedName; d.constantValues = s.constantValues;
        return [l.library newFunctionWithDescriptor:d error:err];
    }
    if (err) *err = [NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorUnsupported userInfo:@{ NSLocalizedDescriptionKey: [NSString stringWithFormat:@"Metal 4: %@ function descriptors are not implemented", NSStringFromClass([fd class])] }];
    return nil;
}

API_AVAILABLE(macos(26.0))
static void nvmtl_m4_convert_attachments(MTL4RenderPipelineColorAttachmentDescriptorArray *src, MTLRenderPipelineColorAttachmentDescriptorArray *dst)
{
    for (NSUInteger i = 0; i < 8; i++) {
        MTL4RenderPipelineColorAttachmentDescriptor *s = src[i]; MTLRenderPipelineColorAttachmentDescriptor *d = dst[i];
        d.pixelFormat = s.pixelFormat; d.blendingEnabled = s.blendingState == MTL4BlendStateEnabled;
        d.sourceRGBBlendFactor = s.sourceRGBBlendFactor; d.destinationRGBBlendFactor = s.destinationRGBBlendFactor; d.rgbBlendOperation = s.rgbBlendOperation;
        d.sourceAlphaBlendFactor = s.sourceAlphaBlendFactor; d.destinationAlphaBlendFactor = s.destinationAlphaBlendFactor; d.alphaBlendOperation = s.alphaBlendOperation;
        d.writeMask = s.writeMask;
    }
}

// MTL4StaticLinkingDescriptor as MTLLinkedFunctions (functions, private functions, and groups whose call sites name
// functions by descriptor). NO with *err set when a descriptor does not resolve; *out nil when there is nothing to link.
API_AVAILABLE(macos(26.0))
static BOOL nvmtl_m4_linked(MTL4StaticLinkingDescriptor *s, MTLLinkedFunctions **out, NSError **err)
{
    *out = nil;
    if (!s || (!s.functionDescriptors.count && !s.privateFunctionDescriptors.count && !s.groups.count)) return YES;
    NSMutableArray *fs = [NSMutableArray new], *ps = [NSMutableArray new];
    NSMutableDictionary<NSString *, id<MTLFunction>> *byName = [NSMutableDictionary new];
    for (int pass = 0; pass < 2; pass++)
        for (MTL4FunctionDescriptor *fd in pass ? s.privateFunctionDescriptors : s.functionDescriptors) {
            id<MTLFunction> f = nvmtl_m4_function(fd, err);
            if (!f) return NO;
            [pass ? ps : fs addObject:f]; if (f.name) byName[f.name] = f;
        }
    NSMutableDictionary *groups = [NSMutableDictionary new];
    [s.groups enumerateKeysAndObjectsUsingBlock:^(NSString *site, NSArray<MTL4FunctionDescriptor *> *fds, BOOL *stop) {
        NSMutableArray *g = [NSMutableArray new];
        for (MTL4FunctionDescriptor *fd in fds) {
            NSString *n = [fd isKindOfClass:[MTL4LibraryFunctionDescriptor class]] ? ((MTL4LibraryFunctionDescriptor *)fd).name : nil;
            id<MTLFunction> f = (n ? byName[n] : nil) ?: nvmtl_m4_function(fd, NULL);
            if (f) [g addObject:f];
        }
        groups[site] = g;
    }];
    MTLLinkedFunctions *lf = [MTLLinkedFunctions linkedFunctions];
    lf.functions = fs; lf.privateFunctions = ps; if (groups.count) lf.groups = groups;
    *out = lf;
    return YES;
}

// ---- binary functions and dynamic linking -------------------------------------------------------------------------------
// A Metal 4 binary function is the driver's MTLFunction for its function descriptor: there is no GPU binary to make ahead
// of the pipeline (pipelines are SPIR-V that ANV compiles), so "binary" changes when the AIR is linked, not what it is.
// A pipeline that lists binary functions in a dynamic linking descriptor gets them as MTLLinkedFunctions.binaryFunctions,
// which the Metal 3 path links like its linked functions: a direct call to one resolves to its body, and a kernel or a
// vertex or fragment function that reads a visible function table gets a switch over the linked set, with each function's
// handle being its place in that set (NVMTLLibraryLoad.m nvmtl_link_stage, nvmtl_link_table_list). A binary function made
// with MTL4BinaryFunctionOptionPipelineIndependent instead gets one process-wide value (nvmtl_mark_independent), which is
// its switch case in every pipeline that links it, so its handle is the same in all of them.
API_AVAILABLE(macos(26.0))
@interface NVMTL4BinaryFunction : NSObject <MTL4BinaryFunction> { @public NSString *_name; id<MTLFunction> _fn; } @end
@implementation NVMTL4BinaryFunction
- (NSString *)name { return _name; }
- (MTLFunctionType)functionType { return _fn.functionType; }
@end
// The driver's functions under binary functions. nil with *err set when one is not this driver's; `what` names the stage.
API_AVAILABLE(macos(26.0))
static NSArray<id<MTLFunction>> *nvmtl_m4_binaries(NSArray<id<MTL4BinaryFunction>> *bfs, NSString *what, NSError **err)
{
    NSMutableArray *out = [NSMutableArray new];
    for (id b in bfs) {
        if (![b isKindOfClass:[NVMTL4BinaryFunction class]] || !((NVMTL4BinaryFunction *)b)->_fn) {
            if (err) *err = [NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorUnsupported userInfo:@{ NSLocalizedDescriptionKey:
                [NSString stringWithFormat:@"Metal 4: %@: binary function %@ (%s) was not made by this device's MTL4Compiler", what,
                 [b respondsToSelector:@selector(name)] ? [b name] : @"?", object_getClassName(b)] }];
            return nil;
        }
        [out addObject:((NVMTL4BinaryFunction *)b)->_fn];
    }
    return out;
}
// Whether a stage's dynamic linking descriptor asks for anything (binary functions or preloaded libraries).
API_AVAILABLE(macos(26.0))
static BOOL nvmtl_m4_dl_used(MTL4PipelineStageDynamicLinkingDescriptor *dl) { return dl && (dl.binaryLinkedFunctions.count || dl.preloadedLibraries.count); }
// A stage's dynamic linking descriptor applied to its Metal 3 linked functions: the binary functions after the ones the
// static linking descriptor gave. *lf is created when there was none. NO with *err set when a binary function is foreign.
API_AVAILABLE(macos(26.0))
static BOOL nvmtl_m4_dynamic(MTL4PipelineStageDynamicLinkingDescriptor *dl, MTLLinkedFunctions **lf, NSString *what, NSError **err)
{
    if (!dl.binaryLinkedFunctions.count) return YES;
    NSArray *fns = nvmtl_m4_binaries(dl.binaryLinkedFunctions, what, err);
    if (!fns) return NO;
    MTLLinkedFunctions *l = *lf ? *lf : [MTLLinkedFunctions linkedFunctions];
    NSMutableArray *bin = [NSMutableArray arrayWithArray:l.binaryFunctions ?: @[]];
    for (id f in fns) if (![bin containsObject:f]) [bin addObject:f];
    l.binaryFunctions = bin; *lf = l;
    return YES;
}
// The refusal of a stage this driver cannot link into (tile functions: lowered on their own, NVMTLTile.m; object and mesh functions: the
// translator links vertex, fragment and kernel entry points only).
API_AVAILABLE(macos(26.0))
static BOOL nvmtl_m4_refuse_stage(BOOL used, NSString *what, NSError **err)
{
    if (!used) return YES;
    if (err) *err = nvmtl_unsupported_err([NSString stringWithFormat:@"Metal 4: %@ is not supported by this driver", what]);
    return NO;
}

// MTL4PipelineOptions.shaderReflection: the reflection a pipeline made with it carries (MTLComputePipelineState /
// MTLRenderPipelineState -reflection, macOS 26). Without it, and for every Metal 3 pipeline, -reflection is nil, as on
// Apple GPUs. BindingInfo and BufferTypeInfo are MTLPipelineOptionBindingInfo and MTLPipelineOptionBufferTypeInfo.
API_AVAILABLE(macos(26.0))
static MTLPipelineOption nvmtl_m4_refl_option(MTL4PipelineDescriptor *d)
{
    const MTL4ShaderReflection r = d.options.shaderReflection;
    return (r & MTL4ShaderReflectionBindingInfo ? MTLPipelineOptionBindingInfo : 0) | (r & MTL4ShaderReflectionBufferTypeInfo ? MTLPipelineOptionBufferTypeInfo : 0);
}
static char kNVMTL4Reflection;
static void nvmtl_m4_keep_reflection(id ps, id r) { if (ps && r) objc_setAssociatedObject(ps, &kNVMTL4Reflection, r, OBJC_ASSOCIATION_RETAIN); }
@implementation NVMTLComputePipelineState (NVMTL4Reflection)
- (MTLComputePipelineReflection *)reflection { return objc_getAssociatedObject(self, &kNVMTL4Reflection); }
@end
@implementation NVMTLRenderPipelineState (NVMTL4Reflection)
- (MTLRenderPipelineReflection *)reflection { return objc_getAssociatedObject(self, &kNVMTL4Reflection); }
@end

// ---- handles of binary functions; pipelines with binary functions added (macOS 26) --------------------------------------
// functionHandleWithBinaryFunction: is the handle of the binary function's own MTLFunction (its place in the pipeline's
// linked set, NVMTLLibraryLoad.m); functionHandleWithName: names functions linked at the IR level only (static linking),
// as on Apple's M1; a pipeline with binary functions added is the Metal 3 pipeline built again with them
// (newComputePipelineStateWithAdditionalBinaryFunctions:), the earlier functions keeping their handles.
API_AVAILABLE(macos(26.0))
static id<MTLFunction> nvmtl_m4_binary_fn(id<MTL4BinaryFunction> b)
{
    if ([(id)b isKindOfClass:[NVMTL4BinaryFunction class]]) return ((NVMTL4BinaryFunction *)b)->_fn;
    nvlog("Metal 4: functionHandleWithBinaryFunction: %s is not a binary function this driver made -> nil", object_getClassName(b));
    return nil;
}
// These are protocol methods (macOS 26 MTLComputePipelineState / MTLRenderPipelineState) the primary classes do not
// implement; clang warns for any protocol method a category implements.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"
@interface NVMTLComputePipelineState (NVMTL4BinaryFunctions)
- (id<MTLFunctionHandle>)functionHandleWithBinaryFunction:(id<MTL4BinaryFunction>)b API_AVAILABLE(macos(26.0));
- (id<MTLComputePipelineState>)newComputePipelineStateWithBinaryFunctions:(NSArray<id<MTL4BinaryFunction>> *)bfs error:(NSError **)err API_AVAILABLE(macos(26.0));
@end
@implementation NVMTLComputePipelineState (NVMTL4BinaryFunctions)
- (id<MTLFunctionHandle>)functionHandleWithBinaryFunction:(id<MTL4BinaryFunction>)b { id<MTLFunction> f = nvmtl_m4_binary_fn(b); return f ? [self functionHandleWithFunction:f] : nil; }
- (id<MTLFunctionHandle>)functionHandleWithName:(NSString *)name { return [self nvmtlHandleNamed:name]; }
- (id<MTLComputePipelineState>)newComputePipelineStateWithBinaryFunctions:(NSArray<id<MTL4BinaryFunction>> *)bfs error:(NSError **)err {
    NSArray *fns = nvmtl_m4_binaries(bfs, @"newComputePipelineStateWithBinaryFunctions", err);
    if (!fns) return nil;
    id<MTLComputePipelineState> ps = [self newComputePipelineStateWithAdditionalBinaryFunctions:fns error:err];
    if (ps) nvmtl_m4_keep_reflection(ps, objc_getAssociatedObject(self, &kNVMTL4Reflection));
    return ps;
}
@end
@interface NVMTLRenderPipelineState (NVMTL4BinaryFunctions)
- (id<MTLFunctionHandle>)functionHandleWithBinaryFunction:(id<MTL4BinaryFunction>)b stage:(MTLRenderStages)st API_AVAILABLE(macos(26.0));
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithBinaryFunctions:(MTL4RenderPipelineBinaryFunctionsDescriptor *)b error:(NSError **)err API_AVAILABLE(macos(26.0));
@end
@implementation NVMTLRenderPipelineState (NVMTL4BinaryFunctions)
- (id<MTLFunctionHandle>)functionHandleWithBinaryFunction:(id<MTL4BinaryFunction>)b stage:(MTLRenderStages)st {
    id<MTLFunction> f = nvmtl_m4_binary_fn(b); return f ? [self functionHandleWithFunction:f stage:st] : nil; }
- (id<MTLFunctionHandle>)functionHandleWithName:(NSString *)name stage:(MTLRenderStages)st { return [self nvmtlHandleNamed:name stage:st]; }
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithBinaryFunctions:(MTL4RenderPipelineBinaryFunctionsDescriptor *)b error:(NSError **)err {
    if (b.tileAdditionalBinaryFunctions.count || b.objectAdditionalBinaryFunctions.count || b.meshAdditionalBinaryFunctions.count) {
        NSError *e = nvmtl_unsupported_err(@"Metal 4: newRenderPipelineStateWithBinaryFunctions: binary functions for tile, object or mesh functions are not supported by this driver");
        if (err) *err = e;
        return nil;
    }
    NSArray *v = nvmtl_m4_binaries(b.vertexAdditionalBinaryFunctions, @"vertex binary functions", err); if (!v) return nil;
    NSArray *f = nvmtl_m4_binaries(b.fragmentAdditionalBinaryFunctions, @"fragment binary functions", err); if (!f) return nil;
    MTLRenderPipelineFunctionsDescriptor *add = [MTLRenderPipelineFunctionsDescriptor new];
    add.vertexAdditionalBinaryFunctions = v; add.fragmentAdditionalBinaryFunctions = f;
    id<MTLRenderPipelineState> ps = [self newRenderPipelineStateWithAdditionalBinaryFunctions:add error:err];
    if (ps) nvmtl_m4_keep_reflection(ps, objc_getAssociatedObject(self, &kNVMTL4Reflection));
    return ps;
}
@end
#pragma clang diagnostic pop

// ---- pipeline data set serializer and archives ----------------------------------------------------------------------
// There is no GPU binary to keep (pipelines are SPIR-V compiled by ANV, which has its own cache), so a serializer
// records which pipelines a compiler built - the same keys as the Metal 3 binary archive (function name, AIR hash,
// function constants) - and an archive is that list: a lookup of a pipeline it holds builds it through the compiler, a
// lookup of one it does not hold fails, as on Apple GPUs. Format: a binary plist {format NVMTL4Archive, version, keys}.
static NSString *const kNVMTL4ArchiveFormat = @"NVMTL4Archive";
static NSError *nvmtl_m4_archive_error(NSInteger code, NSString *what)
{
    return [NSError errorWithDomain:@"MTLArchiveDomain" code:code userInfo:@{ NSLocalizedDescriptionKey: what }];
}
API_AVAILABLE(macos(26.0))
@interface NVMTL4Serializer : NSObject <MTL4PipelineDataSetSerializer> { @public MTL4PipelineDataSetSerializerConfiguration _cfg; NSMutableSet<NSString *> *_keys; } @end
@implementation NVMTL4Serializer
- (void)nvmtlRecord:(NSString *)key { if (key) @synchronized (self) { [_keys addObject:key]; } }
- (BOOL)serializeAsArchiveAndFlushToURL:(NSURL *)url error:(NSError **)err {
    if (!(_cfg & MTL4PipelineDataSetSerializerConfigurationCaptureBinaries)) {
        if (err) *err = nvmtl_m4_archive_error(2, @"the serializer was not configured with MTL4PipelineDataSetSerializerConfigurationCaptureBinaries");
        return NO; }
    NSArray *keys; @synchronized (self) { keys = [_keys.allObjects sortedArrayUsingSelector:@selector(compare:)]; }
    NSError *pe = nil;
    NSData *pl = [NSPropertyListSerialization dataWithPropertyList:@{ @"format": kNVMTL4ArchiveFormat, @"version": @1, @"keys": keys }
                                                            format:NSPropertyListBinaryFormat_v1_0 options:0 error:&pe];
    if (pl && [pl writeToURL:url options:NSDataWritingAtomic error:&pe]) {
        nvlog("Metal 4: pipeline data set: %lu pipeline(s) written to %s", (unsigned long)keys.count, url.path.UTF8String); return YES; }
    if (err) *err = pe ?: nvmtl_m4_archive_error(1, @"Invalid URL");
    return NO;
}
// A pipelines script is the JSON input of Apple's offline binary generator (metal-tt), which makes binaries for Apple GPUs
// only; there is nothing it could make for this one. Refused as a feature the device does not support.
- (NSData *)serializeAsPipelinesScriptWithError:(NSError **)err {
    NSError *e = nvmtl_unsupported_err(@"Metal 4: pipelines scripts (the offline binary generator's input) are not supported by this device");
    if (err) *err = e;
    return nil;
}
@end
// The archive key of a binary function: its function's compute key (name, AIR hash, constants) under its own prefix.
static NSString *nvmtl_m4_binary_key(id<MTLFunction> f) { NSString *k = nvmtl_archive_key_compute(f); return k ? [@"binary:" stringByAppendingString:k] : nil; }
API_AVAILABLE(macos(26.0))
@interface NVMTL4Archive : NSObject <MTL4Archive> { @public NSSet<NSString *> *_keys; NSString *_label; id<MTLDevice> _dev; } @end

@implementation NVMTL4Compiler
- (void)nvmtlRecord:(NSString *)key {
    if ([(id)_ser isKindOfClass:[NVMTL4Serializer class]]) [(NVMTL4Serializer *)_ser nvmtlRecord:key];
}
- (id<MTLDevice>)device { return _dev; }
- (NSString *)label { return _label; }
- (id<MTL4PipelineDataSetSerializer>)pipelineDataSetSerializer { return _ser; }
- (id<MTLLibrary>)newLibraryWithDescriptor:(MTL4LibraryDescriptor *)d error:(NSError **)err {
    if (!d.source) { if (err) *err = [NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorUnsupported userInfo:@{ NSLocalizedDescriptionKey: @"Metal 4: a library descriptor needs source" }]; return nil; }
    id<MTLLibrary> l = [_dev newLibraryWithSource:d.source options:d.options error:err];
    if (l && d.name) l.label = d.name;
    return l;
}
- (id<MTLDynamicLibrary>)newDynamicLibrary:(id<MTLLibrary>)lib error:(NSError **)err { return [_dev newDynamicLibrary:lib error:err]; }
- (id<MTLDynamicLibrary>)newDynamicLibraryWithURL:(NSURL *)url error:(NSError **)err { return [_dev newDynamicLibraryWithURL:url error:err]; }
// Compute: static linking gives MTLLinkedFunctions functions / private functions / groups, dynamic linking its binary
// functions, preloaded libraries and call stack depth.
- (id<MTLComputePipelineState>)nvmtlCompute:(MTL4ComputePipelineDescriptor *)d dynamic:(MTL4PipelineStageDynamicLinkingDescriptor *)dl error:(NSError **)err {
    id<MTLFunction> f = nvmtl_m4_function(d.computeFunctionDescriptor, err);
    if (!f) return nil;
    MTLComputePipelineDescriptor *p = [MTLComputePipelineDescriptor new];
    if (d.label) p.label = d.label;   /* Metal asserts on a nil label */ p.computeFunction = f;
    p.threadGroupSizeIsMultipleOfThreadExecutionWidth = d.threadGroupSizeIsMultipleOfThreadExecutionWidth;
    if (d.maxTotalThreadsPerThreadgroup) p.maxTotalThreadsPerThreadgroup = d.maxTotalThreadsPerThreadgroup;
    if (d.requiredThreadsPerThreadgroup.width) p.requiredThreadsPerThreadgroup = d.requiredThreadsPerThreadgroup;
    p.supportIndirectCommandBuffers = d.supportIndirectCommandBuffers == MTL4IndirectCommandBufferSupportStateEnabled;
    p.supportAddingBinaryFunctions = d.supportBinaryLinking;
    MTLLinkedFunctions *lf = nil;
    if (!nvmtl_m4_linked(d.staticLinkingDescriptor, &lf, err)) return nil;
    if (!nvmtl_m4_dynamic(dl, &lf, @"compute dynamic linking", err)) return nil;
    if (lf) p.linkedFunctions = lf;
    if (dl.preloadedLibraries.count) p.preloadedLibraries = dl.preloadedLibraries;
    if (dl.maxCallStackDepth) p.maxCallStackDepth = dl.maxCallStackDepth;
    const MTLPipelineOption po = nvmtl_m4_refl_option(d);
    MTLAutoreleasedComputePipelineReflection r = nil;
    id<MTLComputePipelineState> ps = [_dev newComputePipelineStateWithDescriptor:p options:po reflection:po ? &r : NULL error:err];
    if (ps) { nvmtl_m4_keep_reflection(ps, r); [self nvmtlRecord:nvmtl_archive_key_compute(f)]; }
    return ps;
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)d compilerTaskOptions:(MTL4CompilerTaskOptions *)o error:(NSError **)err {
    return [self nvmtlCompute:d dynamic:nil error:err];
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)d dynamicLinkingDescriptor:(MTL4PipelineStageDynamicLinkingDescriptor *)dl compilerTaskOptions:(MTL4CompilerTaskOptions *)o error:(NSError **)err {
    return [self nvmtlCompute:d dynamic:dl error:err];
}
// Render and mesh: vertex and fragment link through the Metal 3 descriptor's linked functions and preloaded libraries.
// Object and mesh functions are not linked by this driver (the translator links vertex, fragment and kernel entry points),
// and a tile function is lowered and translated on its own (NVMTLTile.m), so linking into those stages is refused rather than dropped.
- (id<MTLRenderPipelineState>)nvmtlRender:(MTL4PipelineDescriptor *)desc dynamic:(MTL4RenderPipelineDynamicLinkingDescriptor *)dl error:(NSError **)err {
    // a tile pipeline: the Metal 3 tile descriptor, made by render-pass splitting (NVMTLTile.m)
    if ([desc isKindOfClass:[MTL4TileRenderPipelineDescriptor class]]) {
        MTL4TileRenderPipelineDescriptor *d = (MTL4TileRenderPipelineDescriptor *)desc;
        MTLLinkedFunctions *tl = nil;
        if (!nvmtl_m4_linked(d.staticLinkingDescriptor, &tl, err)) return nil;
        if (!nvmtl_m4_refuse_stage(tl || nvmtl_m4_dl_used(dl.tileLinkingDescriptor), @"linking functions into a tile function", err)) return nil;
        MTLTileRenderPipelineDescriptor *p = [MTLTileRenderPipelineDescriptor new];
        if (d.label) p.label = d.label;
        p.tileFunction = nvmtl_m4_function(d.tileFunctionDescriptor, err);
        if (!p.tileFunction) return nil;
        p.rasterSampleCount = d.rasterSampleCount; p.threadgroupSizeMatchesTileSize = d.threadgroupSizeMatchesTileSize;
        p.maxTotalThreadsPerThreadgroup = d.maxTotalThreadsPerThreadgroup;
        for (NSUInteger i = 0; i < 8; i++) p.colorAttachments[i].pixelFormat = d.colorAttachments[i].pixelFormat;
        const MTLPipelineOption po = nvmtl_m4_refl_option(d);
        MTLAutoreleasedRenderPipelineReflection r = nil;
        id<MTLRenderPipelineState> ps = [_dev newRenderPipelineStateWithTileDescriptor:p options:po reflection:po ? &r : NULL error:err];
        if (ps) nvmtl_m4_keep_reflection(ps, r);
        return ps;
    }
    if (!nvmtl_m4_refuse_stage(nvmtl_m4_dl_used(dl.tileLinkingDescriptor), @"dynamic linking into tile functions (a tile function is lowered on its own; the translator links vertex, fragment and kernel entry points)", err)) return nil;
    if ([desc isKindOfClass:[MTL4RenderPipelineDescriptor class]]) {
        MTL4RenderPipelineDescriptor *d = (MTL4RenderPipelineDescriptor *)desc;
        if (!nvmtl_m4_refuse_stage(nvmtl_m4_dl_used(dl.objectLinkingDescriptor) || nvmtl_m4_dl_used(dl.meshLinkingDescriptor),
                                   @"dynamic linking into object or mesh functions of a vertex render pipeline", err)) return nil;
        MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
        if (d.label) p.label = d.label;   /* Metal asserts on a nil label */
        p.vertexFunction = nvmtl_m4_function(d.vertexFunctionDescriptor, err);
        if (d.vertexFunctionDescriptor && !p.vertexFunction) return nil;
        p.fragmentFunction = nvmtl_m4_function(d.fragmentFunctionDescriptor, err);
        if (d.fragmentFunctionDescriptor && !p.fragmentFunction) return nil;
        p.vertexDescriptor = d.vertexDescriptor; p.rasterSampleCount = d.rasterSampleCount;
        p.alphaToCoverageEnabled = d.alphaToCoverageState == MTL4AlphaToCoverageStateEnabled;
        p.alphaToOneEnabled = d.alphaToOneState == MTL4AlphaToOneStateEnabled;
        p.rasterizationEnabled = d.rasterizationEnabled; p.maxVertexAmplificationCount = d.maxVertexAmplificationCount;
        p.inputPrimitiveTopology = d.inputPrimitiveTopology;
        p.supportIndirectCommandBuffers = d.supportIndirectCommandBuffers == MTL4IndirectCommandBufferSupportStateEnabled;
        p.supportAddingVertexBinaryFunctions = d.supportVertexBinaryLinking; p.supportAddingFragmentBinaryFunctions = d.supportFragmentBinaryLinking;
        nvmtl_m4_convert_attachments(d.colorAttachments, p.colorAttachments);
        MTLLinkedFunctions *vl = nil, *fl = nil;
        if (!nvmtl_m4_linked(d.vertexStaticLinkingDescriptor, &vl, err) || !nvmtl_m4_linked(d.fragmentStaticLinkingDescriptor, &fl, err)) return nil;
        if (!nvmtl_m4_dynamic(dl.vertexLinkingDescriptor, &vl, @"vertex dynamic linking", err) ||
            !nvmtl_m4_dynamic(dl.fragmentLinkingDescriptor, &fl, @"fragment dynamic linking", err)) return nil;
        if (vl) p.vertexLinkedFunctions = vl;
        if (fl) p.fragmentLinkedFunctions = fl;
        if (dl.vertexLinkingDescriptor.preloadedLibraries.count) p.vertexPreloadedLibraries = dl.vertexLinkingDescriptor.preloadedLibraries;
        if (dl.fragmentLinkingDescriptor.preloadedLibraries.count) p.fragmentPreloadedLibraries = dl.fragmentLinkingDescriptor.preloadedLibraries;
        if (dl.vertexLinkingDescriptor.maxCallStackDepth) p.maxVertexCallStackDepth = dl.vertexLinkingDescriptor.maxCallStackDepth;
        if (dl.fragmentLinkingDescriptor.maxCallStackDepth) p.maxFragmentCallStackDepth = dl.fragmentLinkingDescriptor.maxCallStackDepth;
        const MTLPipelineOption po = nvmtl_m4_refl_option(d);
        MTLAutoreleasedRenderPipelineReflection r = nil;
        id<MTLRenderPipelineState> ps = po ? [_dev newRenderPipelineStateWithDescriptor:p options:po reflection:&r error:err]
                                           : [_dev newRenderPipelineStateWithDescriptor:p error:err];
        if (ps) { nvmtl_m4_keep_reflection(ps, r); nvmtl_m4_keep_base(ps, p, 0, _dev); [self nvmtlRecord:nvmtl_archive_key_render(p)]; }
        return ps;
    }
    if ([desc isKindOfClass:[MTL4MeshRenderPipelineDescriptor class]]) {
        MTL4MeshRenderPipelineDescriptor *d = (MTL4MeshRenderPipelineDescriptor *)desc;
        MTLLinkedFunctions *ol = nil, *ml = nil, *fl = nil;
        if (!nvmtl_m4_linked(d.objectStaticLinkingDescriptor, &ol, err) || !nvmtl_m4_linked(d.meshStaticLinkingDescriptor, &ml, err) ||
            !nvmtl_m4_linked(d.fragmentStaticLinkingDescriptor, &fl, err)) return nil;
        if (!nvmtl_m4_refuse_stage(ol || ml || nvmtl_m4_dl_used(dl.objectLinkingDescriptor) || nvmtl_m4_dl_used(dl.meshLinkingDescriptor),
                                   @"linking functions into the object or mesh function of a mesh pipeline", err)) return nil;
        if (!nvmtl_m4_refuse_stage(dl.vertexLinkingDescriptor.binaryLinkedFunctions.count || dl.vertexLinkingDescriptor.preloadedLibraries.count,
                                   @"a vertex linking descriptor on a mesh pipeline (it has no vertex function)", err)) return nil;
        if (!nvmtl_m4_refuse_stage(dl.fragmentLinkingDescriptor.preloadedLibraries.count != 0,
                                   @"preloaded libraries for the fragment function of a mesh pipeline", err)) return nil;
        if (!nvmtl_m4_dynamic(dl.fragmentLinkingDescriptor, &fl, @"fragment dynamic linking", err)) return nil;
        MTLMeshRenderPipelineDescriptor *p = [MTLMeshRenderPipelineDescriptor new];
        if (d.label) p.label = d.label;   /* Metal asserts on a nil label */
        p.objectFunction = nvmtl_m4_function(d.objectFunctionDescriptor, err);
        if (d.objectFunctionDescriptor && !p.objectFunction) return nil;
        p.meshFunction = nvmtl_m4_function(d.meshFunctionDescriptor, err);
        if (d.meshFunctionDescriptor && !p.meshFunction) return nil;
        p.fragmentFunction = nvmtl_m4_function(d.fragmentFunctionDescriptor, err);
        if (d.fragmentFunctionDescriptor && !p.fragmentFunction) return nil;
        p.maxTotalThreadsPerObjectThreadgroup = d.maxTotalThreadsPerObjectThreadgroup; p.maxTotalThreadsPerMeshThreadgroup = d.maxTotalThreadsPerMeshThreadgroup;
        p.requiredThreadsPerObjectThreadgroup = d.requiredThreadsPerObjectThreadgroup; p.requiredThreadsPerMeshThreadgroup = d.requiredThreadsPerMeshThreadgroup;
        p.objectThreadgroupSizeIsMultipleOfThreadExecutionWidth = d.objectThreadgroupSizeIsMultipleOfThreadExecutionWidth;
        p.meshThreadgroupSizeIsMultipleOfThreadExecutionWidth = d.meshThreadgroupSizeIsMultipleOfThreadExecutionWidth;
        p.payloadMemoryLength = d.payloadMemoryLength; p.maxTotalThreadgroupsPerMeshGrid = d.maxTotalThreadgroupsPerMeshGrid;
        p.rasterSampleCount = d.rasterSampleCount;
        p.alphaToCoverageEnabled = d.alphaToCoverageState == MTL4AlphaToCoverageStateEnabled;
        p.alphaToOneEnabled = d.alphaToOneState == MTL4AlphaToOneStateEnabled;
        p.rasterizationEnabled = d.rasterizationEnabled; p.maxVertexAmplificationCount = d.maxVertexAmplificationCount;
        p.supportIndirectCommandBuffers = d.supportIndirectCommandBuffers == MTL4IndirectCommandBufferSupportStateEnabled;
        if (fl) p.fragmentLinkedFunctions = fl;
        nvmtl_m4_convert_attachments(d.colorAttachments, p.colorAttachments);
        const MTLPipelineOption po = nvmtl_m4_refl_option(d);
        MTLAutoreleasedRenderPipelineReflection r = nil;
        id<MTLRenderPipelineState> ps = [_dev newRenderPipelineStateWithMeshDescriptor:p options:po reflection:po ? &r : NULL error:err];
        if (ps) { nvmtl_m4_keep_reflection(ps, r); nvmtl_m4_keep_base(ps, p, 1, _dev); }
        return ps;
    }
    if (err) *err = [NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorUnsupported userInfo:@{ NSLocalizedDescriptionKey: [NSString stringWithFormat:@"Metal 4: %@ render pipelines are not implemented", NSStringFromClass([desc class])] }];
    return nil;
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)desc compilerTaskOptions:(MTL4CompilerTaskOptions *)o error:(NSError **)err {
    return [self nvmtlRender:desc dynamic:nil error:err];
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)d dynamicLinkingDescriptor:(MTL4RenderPipelineDynamicLinkingDescriptor *)dl compilerTaskOptions:(MTL4CompilerTaskOptions *)o error:(NSError **)err {
    return [self nvmtlRender:d dynamic:dl error:err];
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateBySpecializationWithDescriptor:(MTL4PipelineDescriptor *)d pipeline:(id<MTLRenderPipelineState>)p error:(NSError **)err {
    return [self newRenderPipelineStateWithDescriptor:d compilerTaskOptions:nil error:err];   // specialization is an optimisation; a full build gives the same pipeline
}
// A binary function: the descriptor's function, named as the descriptor names it. Apple's M1 makes one from any function
// (also a kernel); a pipeline that cannot call it fails when it links.
// MTL4BinaryFunctionOptionPipelineIndependent: the function object (a new one per binary function) gets its process-wide
// handle value here; every pipeline that links it gives it that switch case.
- (id<MTL4BinaryFunction>)newBinaryFunctionWithDescriptor:(MTL4BinaryFunctionDescriptor *)d compilerTaskOptions:(MTL4CompilerTaskOptions *)o error:(NSError **)err {
    id<MTLFunction> f = nvmtl_m4_function(d.functionDescriptor, err);
    if (!f) return nil;
    if ((d.options & MTL4BinaryFunctionOptionPipelineIndependent) && !nvmtl_mark_independent(f)) {
        NSError *e = nvmtl_unsupported_err([NSString stringWithFormat:@"Metal 4: binary function \"%@\": MTL4BinaryFunctionOptionPipelineIndependent: "
            "no process-wide handle value is left for it", d.name ?: @"(nil)"]);
        if (err) *err = e;
        return nil;
    }
    NVMTL4BinaryFunction *b = [NVMTL4BinaryFunction new]; b->_name = [d.name copy] ?: f.name; b->_fn = f;
    [self nvmtlRecord:nvmtl_m4_binary_key(f)];
    if (err) *err = nil;
    return b;
}
// Machine-learning pipelines run Core ML packages on Apple's neural accelerators through the GPU driver; this driver has
// no such path. Refused as a feature the device does not support (MTLDeviceErrorNotSupported).
- (id<MTL4MachineLearningPipelineState>)newMachineLearningPipelineStateWithDescriptor:(MTL4MachineLearningPipelineDescriptor *)d error:(NSError **)err {
    NSError *e = nvmtl_unsupported_err(@"Metal 4: machine learning pipelines are not supported by this device");
    if (err) *err = e;
    return nil;
}
// The completion-handler forms run the synchronous build on a global queue and report through the handler.
- (id<MTL4CompilerTask>)nvmtlTask:(void (^)(void))work {
    NVMTL4CompilerTask *t = [NVMTL4CompilerTask new]; t->_comp = self; t->_done = dispatch_semaphore_create(1); t->_st = MTL4CompilerTaskStatusScheduled;
    dispatch_semaphore_wait(t->_done, DISPATCH_TIME_FOREVER);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ t->_st = MTL4CompilerTaskStatusCompiling; work(); t->_st = MTL4CompilerTaskStatusFinished; dispatch_semaphore_signal(t->_done); });
    return t;
}
- (id<MTL4CompilerTask>)newLibraryWithDescriptor:(MTL4LibraryDescriptor *)d completionHandler:(MTLNewLibraryCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLLibrary> l = [self newLibraryWithDescriptor:d error:&e]; h(l, e); }];
}
- (id<MTL4CompilerTask>)newDynamicLibrary:(id<MTLLibrary>)lib completionHandler:(MTLNewDynamicLibraryCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLDynamicLibrary> l = [self newDynamicLibrary:lib error:&e]; h(l, e); }];
}
- (id<MTL4CompilerTask>)newDynamicLibraryWithURL:(NSURL *)url completionHandler:(MTLNewDynamicLibraryCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLDynamicLibrary> l = [self newDynamicLibraryWithURL:url error:&e]; h(l, e); }];
}
- (id<MTL4CompilerTask>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)d compilerTaskOptions:(MTL4CompilerTaskOptions *)o completionHandler:(MTLNewComputePipelineStateCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLComputePipelineState> p = [self newComputePipelineStateWithDescriptor:d compilerTaskOptions:o error:&e]; h(p, e); }];
}
- (id<MTL4CompilerTask>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)d dynamicLinkingDescriptor:(MTL4PipelineStageDynamicLinkingDescriptor *)dl compilerTaskOptions:(MTL4CompilerTaskOptions *)o completionHandler:(MTLNewComputePipelineStateCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLComputePipelineState> p = [self newComputePipelineStateWithDescriptor:d dynamicLinkingDescriptor:dl compilerTaskOptions:o error:&e]; h(p, e); }];
}
- (id<MTL4CompilerTask>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)d compilerTaskOptions:(MTL4CompilerTaskOptions *)o completionHandler:(MTLNewRenderPipelineStateCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLRenderPipelineState> p = [self newRenderPipelineStateWithDescriptor:d compilerTaskOptions:o error:&e]; h(p, e); }];
}
- (id<MTL4CompilerTask>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)d dynamicLinkingDescriptor:(MTL4RenderPipelineDynamicLinkingDescriptor *)dl compilerTaskOptions:(MTL4CompilerTaskOptions *)o completionHandler:(MTLNewRenderPipelineStateCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLRenderPipelineState> p = [self newRenderPipelineStateWithDescriptor:d dynamicLinkingDescriptor:dl compilerTaskOptions:o error:&e]; h(p, e); }];
}
- (id<MTL4CompilerTask>)newRenderPipelineStateBySpecializationWithDescriptor:(MTL4PipelineDescriptor *)d pipeline:(id<MTLRenderPipelineState>)p completionHandler:(MTLNewRenderPipelineStateCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTLRenderPipelineState> r = [self newRenderPipelineStateBySpecializationWithDescriptor:d pipeline:p error:&e]; h(r, e); }];
}
- (id<MTL4CompilerTask>)newBinaryFunctionWithDescriptor:(MTL4BinaryFunctionDescriptor *)d compilerTaskOptions:(MTL4CompilerTaskOptions *)o completionHandler:(MTL4NewBinaryFunctionCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTL4BinaryFunction> f = [self newBinaryFunctionWithDescriptor:d compilerTaskOptions:o error:&e]; h(f, e); }];
}
- (id<MTL4CompilerTask>)newMachineLearningPipelineStateWithDescriptor:(MTL4MachineLearningPipelineDescriptor *)d completionHandler:(MTL4NewMachineLearningPipelineStateCompletionHandler)h {
    return [self nvmtlTask:^{ NSError *e = nil; id<MTL4MachineLearningPipelineState> p = [self newMachineLearningPipelineStateWithDescriptor:d error:&e]; h(p, e); }];
}
@end

@implementation NVMTL4Archive
- (NSString *)label { return _label; }
- (void)setLabel:(NSString *)l { _label = [l copy]; }
- (NVMTL4Compiler *)nvmtlCompiler { NVMTL4Compiler *c = [NVMTL4Compiler new]; c->_dev = _dev; return c; }
- (BOOL)nvmtlHolds:(NSString *)key what:(NSString *)what error:(NSError **)err {
    if (key && [_keys containsObject:key]) return YES;
    if (err) *err = nvmtl_m4_archive_error(3, [NSString stringWithFormat:@"%@ was not found in the archive", what]);
    return NO;
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)d error:(NSError **)err {
    id<MTLFunction> f = nvmtl_m4_function(d.computeFunctionDescriptor, err);
    if (!f || ![self nvmtlHolds:nvmtl_archive_key_compute(f) what:[NSString stringWithFormat:@"compute pipeline '%@'", f.name] error:err]) return nil;
    return [[self nvmtlCompiler] newComputePipelineStateWithDescriptor:d compilerTaskOptions:nil error:err];
}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTL4ComputePipelineDescriptor *)d dynamicLinkingDescriptor:(MTL4PipelineStageDynamicLinkingDescriptor *)dl error:(NSError **)err {
    id<MTLFunction> f = nvmtl_m4_function(d.computeFunctionDescriptor, err);
    if (!f || ![self nvmtlHolds:nvmtl_archive_key_compute(f) what:[NSString stringWithFormat:@"compute pipeline '%@'", f.name] error:err]) return nil;
    return [[self nvmtlCompiler] newComputePipelineStateWithDescriptor:d dynamicLinkingDescriptor:dl compilerTaskOptions:nil error:err];
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)desc error:(NSError **)err {
    return [self nvmtlLookupRender:desc dynamic:nil error:err];
}
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTL4PipelineDescriptor *)desc dynamicLinkingDescriptor:(MTL4RenderPipelineDynamicLinkingDescriptor *)dl error:(NSError **)err {
    return [self nvmtlLookupRender:desc dynamic:dl error:err];
}
- (id<MTLRenderPipelineState>)nvmtlLookupRender:(MTL4PipelineDescriptor *)desc dynamic:(MTL4RenderPipelineDynamicLinkingDescriptor *)dl error:(NSError **)err {
    if ([desc isKindOfClass:[MTL4TileRenderPipelineDescriptor class]]) return [[self nvmtlCompiler] nvmtlRender:desc dynamic:dl error:err];   // refused there
    if (![desc isKindOfClass:[MTL4RenderPipelineDescriptor class]]) {
        if (err) *err = nvmtl_m4_archive_error(3, [NSString stringWithFormat:@"%@ pipelines are not kept in this driver's archives", NSStringFromClass([desc class])]);
        return nil; }
    MTL4RenderPipelineDescriptor *d = (MTL4RenderPipelineDescriptor *)desc;
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
    p.vertexFunction = nvmtl_m4_function(d.vertexFunctionDescriptor, err);
    if (!p.vertexFunction) return nil;
    p.fragmentFunction = nvmtl_m4_function(d.fragmentFunctionDescriptor, err);
    if (d.fragmentFunctionDescriptor && !p.fragmentFunction) return nil;
    if (![self nvmtlHolds:nvmtl_archive_key_render(p) what:[NSString stringWithFormat:@"render pipeline '%@'", p.vertexFunction.name] error:err]) return nil;
    return [[self nvmtlCompiler] nvmtlRender:d dynamic:dl error:err];
}
// A binary function the serializer recorded (by its function's key) is made again through the compiler; any other fails.
- (id<MTL4BinaryFunction>)newBinaryFunctionWithDescriptor:(MTL4BinaryFunctionDescriptor *)d error:(NSError **)err {
    id<MTLFunction> f = nvmtl_m4_function(d.functionDescriptor, err);
    if (!f || ![self nvmtlHolds:nvmtl_m4_binary_key(f) what:[NSString stringWithFormat:@"binary function '%@'", d.name ?: f.name] error:err]) return nil;
    return [[self nvmtlCompiler] newBinaryFunctionWithDescriptor:d compilerTaskOptions:nil error:err];
}
@end

// ---- the device's Metal 4 entry points ----------------------------------------------------------------------------------
// Signatures use plain `id` (the Metal 4 protocol types do not exist on macOS 15, which this plugin also loads on) and every
// body is guarded; with the knob off or on an older OS each answers nil, as a device without Metal 4 does.
// The device's Metal 4 entry points. NVMTLDevice is a subclass of Metal's MTLIOAccelDevice, whose superclass _MTLDevice
// already answers every one of these selectors (newMTL4CommandQueue, newCommandAllocator, newCommandBuffer,
// newArgumentTableWithDescriptor:error:, newCompilerWithDescriptor:error:, newArchiveWithURL:error:,
// newCounterHeapWithDescriptor:error:, sizeOfCounterHeapEntry:, queryTimestampFrequency) with Metal's own layer over the
// driver's Metal 3 objects. Upstream defines them as a category on the device, which replaces Metal's answers in every
// process even while this layer is off (they then returned nil): on macOS 26 WindowServer (Core Animation / RenderBox)
// asks the device for a Metal 4 compiler and queue, and with nil it drew the desktop white, icons as empty boxes (nm29 on
// the B580; the plugin before the merge inherited Metal's implementations). They are therefore kept on a holder class and
// copied onto NVMTLDevice only when NVMTL_METAL4=1 (nvmtl_m4_install); off, the device answers exactly as before.
@interface NVMTL4DeviceMethods : NSObject @end   // its methods run with an NVMTLDevice as self (nvmtl_m4_install)
@implementation NVMTL4DeviceMethods
- (id)newMTL4CommandQueue {
    if (@available(macOS 26.0, *)) {
        if (!nvmtl_m4_enabled() || !nvmtl_m4_hidden_queue((id)self)) return nil;
        NVMTL4Queue *q = [NVMTL4Queue new]; q->_dev = (id)self; nvlog("Metal 4: newMTL4CommandQueue -> %p", (__bridge void *)q); return q;
    }
    return nil;
}
- (id)newMTL4CommandQueueWithDescriptor:(id)descriptor error:(NSError **)err {
    if (@available(macOS 26.0, *)) {
        MTL4CommandQueueDescriptor *d = descriptor;
        NVMTL4Queue *q = (NVMTL4Queue *)[self newMTL4CommandQueue];
        if (!q) { if (err) *err = [NSError errorWithDomain:MTL4CommandQueueErrorDomain code:MTL4CommandQueueErrorNotPermitted userInfo:@{ NSLocalizedDescriptionKey: @"Metal 4 is off (NVMTL_METAL4=0) or the queue could not be made" }]; return nil; }
        q->_label = [d.label copy]; q->_fb = d.feedbackQueue;
        return q;
    }
    return nil;
}
- (id)newCommandAllocator {
    if (@available(macOS 26.0, *)) { if (!nvmtl_m4_enabled()) return nil; NVMTL4Allocator *a = [NVMTL4Allocator new]; a->_dev = (id)self; return a; }
    return nil;
}
- (id)newCommandAllocatorWithDescriptor:(id)descriptor error:(NSError **)err {
    if (@available(macOS 26.0, *)) {
        MTL4CommandAllocatorDescriptor *d = descriptor;
        NVMTL4Allocator *a = (NVMTL4Allocator *)[self newCommandAllocator];
        if (a) a->_label = [d.label copy];
        return a;
    }
    return nil;
}
- (id)newCommandBuffer {
    if (@available(macOS 26.0, *)) { if (!nvmtl_m4_enabled()) return nil; NVMTL4CommandBuffer *c = [NVMTL4CommandBuffer new]; c->_dev = (id)self; return c; }
    return nil;
}
- (id)newArgumentTableWithDescriptor:(id)descriptor error:(NSError **)err {
    if (@available(macOS 26.0, *)) {
        if (!nvmtl_m4_enabled()) return nil;
        return [[NVMTL4ArgumentTable alloc] initWithDescriptor:descriptor device:(id)self];
    }
    return nil;
}
- (id)newCompilerWithDescriptor:(id)descriptor error:(NSError **)err {
    if (@available(macOS 26.0, *)) {
        MTL4CompilerDescriptor *d = descriptor;
        if (!nvmtl_m4_enabled()) return nil;
        NVMTL4Compiler *c = [NVMTL4Compiler new]; c->_dev = (id)self; c->_label = [d.label copy]; c->_ser = d.pipelineDataSetSerializer; return c;
    }
    return nil;
}
- (id)newArchiveWithURL:(NSURL *)url error:(NSError **)err {
    if (@available(macOS 26.0, *)) {
        if (!nvmtl_m4_enabled()) return nil;
        NSData *data = url ? [NSData dataWithContentsOfURL:url] : nil;
        if (!data) { if (err) *err = nvmtl_m4_archive_error(1, @"Invalid URL"); return nil; }
        NSDictionary *pl = [NSPropertyListSerialization propertyListWithData:data options:0 format:NULL error:NULL];
        if (![pl isKindOfClass:[NSDictionary class]] || ![pl[@"format"] isEqual:kNVMTL4ArchiveFormat] || ![pl[@"keys"] isKindOfClass:[NSArray class]]) {
            nvlog("Metal 4: newArchiveWithURL: %s is not an archive this driver wrote (%lu B) - refused", url.path.UTF8String, (unsigned long)data.length);
            if (err) *err = nvmtl_m4_archive_error(2, @"Invalid archive: not written by this driver's pipeline data set serializer");
            return nil; }
        NSMutableSet *keys = [NSMutableSet new];
        for (id k in pl[@"keys"]) if ([k isKindOfClass:[NSString class]]) [keys addObject:k];
        NVMTL4Archive *a = [NVMTL4Archive new]; a->_keys = keys; a->_dev = (id)self;
        nvlog("Metal 4: newArchiveWithURL: %s -> %p, %lu pipeline(s)", url.path.UTF8String, (__bridge void *)a, (unsigned long)keys.count);
        if (err) *err = nil;
        return a;
    }
    return nil;
}
- (id)newPipelineDataSetSerializerWithDescriptor:(id)descriptor {
    if (@available(macOS 26.0, *)) {
        if (!nvmtl_m4_enabled()) return nil;
        NVMTL4Serializer *s = [NVMTL4Serializer new]; s->_keys = [NSMutableSet new];
        s->_cfg = [(MTL4PipelineDataSetSerializerDescriptor *)descriptor configuration];
        return s;
    }
    return nil;
}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
- (NSUInteger)sizeOfCounterHeapEntry:(MTL4CounterHeapType)type { return (NSUInteger)nvmtl_heap_entry_size((int)type); }
#pragma clang diagnostic pop
- (uint64_t)queryTimestampFrequency { return nvmtl_vk_timestamp_frequency(); }   // nullmoth f8c5bfb: our samples are host nanoseconds
- (id)newCounterHeapWithDescriptor:(id)descriptor error:(NSError **)err {
    if (@available(macOS 26.0, *)) {
    MTL4CounterHeapDescriptor *d = descriptor;
    const char *why = nvmtl_heap_refusal((int)d.type, d.count, nvmtl_vk_timestamp_frequency());
    id<MTLCounterSampleBuffer> sb = nil;
    if (!why) {
        MTLCounterSampleBufferDescriptor *sd = [MTLCounterSampleBufferDescriptor new];
        sd.counterSet = [(NSArray *)[(id<MTLDevice>)self counterSets] firstObject]; sd.sampleCount = d.count; sd.storageMode = MTLStorageModeShared;
        NSError *e = nil; sb = [(id<MTLDevice>)self newCounterSampleBufferWithDescriptor:sd error:&e];
        if (!sb) why = "the query pool behind the heap could not be made";
    }
    if (why) {
        nvlog("Metal 4: newCounterHeap refused - %s", why);
        if (err) *err = [NSError errorWithDomain:MTLCounterErrorDomain code:MTLCounterSampleBufferErrorInvalid userInfo:@{ NSLocalizedDescriptionKey: [NSString stringWithFormat:@"counter heap refused: %s", why] }];
        return nil;
    }
    NVMTL4CounterHeap *h = [NVMTL4CounterHeap new]; h->_sb = sb; h->_count = d.count;
    if (err) *err = nil;
    return h;
    }
    return nil;
}

@end
// Copies the holder's methods onto NVMTLDevice, once, when NVMTL_METAL4=1 (called from the device's initializer, after the
// conf file has set the process's knobs). Nothing is installed otherwise, so Metal's own _MTLDevice answers stay.
void nvmtl_m4_install(Class device)
{
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (!nvmtl_m4_enabled() || !device) return;
        unsigned n = 0; Method *ms = class_copyMethodList([NVMTL4DeviceMethods class], &n);
        for (unsigned i = 0; i < n; i++) class_replaceMethod(device, method_getName(ms[i]), method_getImplementation(ms[i]), method_getTypeEncoding(ms[i]));
        free(ms);
        nvlog("Metal 4: %u device entry points installed (NVMTL_METAL4=1)", n);
    });
}
#pragma clang attribute pop
