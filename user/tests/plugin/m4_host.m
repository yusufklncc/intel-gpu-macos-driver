// SPDX-License-Identifier: MIT
// m4_host: the plugin's Metal 4 layer (nullmoth/plugin/NVMTLMetal4.m) without a GPU. The plugin binary is loaded into this
// process (x86_64; under Rosetta on an Apple silicon Mac); its Metal 4 objects are made directly, over stand-in Metal 3
// objects (a device, queue, command buffers and encoders that record what they are asked), and checked for:
//   feedback   MTL4CommitOptions feedback handlers run once per commit, after the last command buffer, with the first one's
//              GPU start and the last one's GPU end, on the queue's feedbackQueue when it has one; also when a command
//              buffer of the commit is empty (the plugin used to call Metal's handler store as a block: a crash)
//   allocsize  MTL4CommandAllocator allocatedSize grows while commands are recorded with it and drops to 0 on reset
//   depth      a Metal 4 render pipeline (no depth/stencil formats in its descriptor) bound in a pass with a depth and/or
//              stencil texture: the Metal 3 encoder gets a variant built with the pass's formats, once per formats; a pass
//              without one gets the pipeline itself; a variant that cannot be built leaves the pipeline; mesh pipelines too
//   suspend    suspending / resuming render encoders: the Metal 3 passes store (suspend) and load (resume) every attachment,
//              the app's descriptor is unchanged; sample positions and the visibility result type are carried
//   resid      setResource:atBufferIndex: in an argument table: an acceleration structure's resource ID binds the structure
//              (setAccelerationStructure:atBufferIndex:), a function table's (its buffer's address) binds that buffer, any
//              other ID the 8-byte handle
//   accel      MTL4 acceleration structure descriptors (buffer ranges by GPU address) become the Metal 3 descriptors the
//              Metal 3 encoder builds and refits from (triangle, bounding box and curve geometry, instance and indirect
//              instance descriptors); copies, compaction and the 64-bit compacted size; motion geometry and unknown
//              addresses are dropped; tensor copies are answered
//
//   m4_host <NVMTLDriver.bundle or its NVMTLDriver binary>
//   build: clang -arch x86_64 -fobjc-arc -I user/tests/metal user/tests/plugin/m4_host.m -framework Foundation -framework Metal
// It makes no Metal device (plugin_image.h). Needs macOS 26 (SKIP, exit 3, below). Exit: 0 pass, 2 setup failure, 4 wrong results.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <dlfcn.h>
#include <string.h>
#include <stdarg.h>
#include "plugin_image.h"

static int npass, nfail;
static void check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(int ok, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    printf("%s ", ok ? "PASS" : "FAIL"); vprintf(fmt, ap); printf("\n");
    va_end(ap);
    if (ok) npass++; else nfail++;
}
static void set_ivar(id o, const char *name, id v)
{
    Ivar iv = class_getInstanceVariable(object_getClass(o), name);
    if (!iv) { printf("setup: %s has no ivar %s\n", object_getClassName(o), name); exit(2); }
    object_setIvarWithStrongDefault(o, iv, v);
}

// ---- stand-ins -------------------------------------------------------------------------------------------------------
// An encoder that records every call it gets (Metal 3 render, compute, blit and acceleration structure encoder selectors)
@interface HEnc : NSObject { @public NSString *kind; NSMutableArray<NSInvocation *> *calls; NSString *label; } @end
@implementation HEnc
- (NSMethodSignature *)methodSignatureForSelector:(SEL)s {
    Protocol *ps[] = { @protocol(MTLRenderCommandEncoder), @protocol(MTLComputeCommandEncoder), @protocol(MTLBlitCommandEncoder),
                       @protocol(MTLAccelerationStructureCommandEncoder), @protocol(MTLCommandEncoder) };
    for (size_t i = 0; i < sizeof ps / sizeof ps[0]; i++)
        for (int req = 1; req >= 0; req--) {
            struct objc_method_description m = protocol_getMethodDescription(ps[i], s, req, YES);
            if (m.types) return [NSMethodSignature signatureWithObjCTypes:m.types];
        }
    return [super methodSignatureForSelector:s];
}
- (void)forwardInvocation:(NSInvocation *)inv { [inv retainArguments]; [calls addObject:inv]; }
- (NSArray<NSInvocation *> *)callsOf:(SEL)s { NSMutableArray *o = [NSMutableArray new]; for (NSInvocation *i in calls) if (i.selector == s) [o addObject:i]; return o; }
@end
static id arg_obj(NSInvocation *inv, NSInteger i) { __unsafe_unretained id v = nil; [inv getArgument:&v atIndex:i]; return v; }
static NSUInteger arg_uint(NSInvocation *inv, NSInteger i) { NSUInteger v = 0; [inv getArgument:&v atIndex:i]; return v; }

static NSMutableArray *gCmdBufs;   // every stand-in command buffer, in creation order
@interface HCmdBuf : NSObject {
    @public NSMutableArray *handlers; NSMutableArray<HEnc *> *encs; NSMutableArray<MTLRenderPassDescriptor *> *passes;
    double t0, t1; NSString *label; BOOL committed;
}
@end
@implementation HCmdBuf
- (instancetype)init { if ((self = [super init])) { handlers = [NSMutableArray new]; encs = [NSMutableArray new]; passes = [NSMutableArray new]; } return self; }
- (NSString *)label { return label; }
- (void)setLabel:(NSString *)l { label = l; }
- (void)addCompletedHandler:(void (^)(id))h { [handlers addObject:[h copy]]; }
- (double)GPUStartTime { return t0; }
- (double)GPUEndTime { return t1; }
- (NSError *)error { return nil; }
- (void)pushDebugGroup:(NSString *)s {}
- (void)popDebugGroup {}
- (HEnc *)enc:(NSString *)k { HEnc *e = [HEnc new]; e->kind = k; e->calls = [NSMutableArray new]; [encs addObject:e]; return e; }
- (id)computeCommandEncoder { return [self enc:@"compute"]; }
- (id)blitCommandEncoder { return [self enc:@"blit"]; }
- (id)accelerationStructureCommandEncoder { return [self enc:@"accel"]; }
- (id)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)p { [passes addObject:[p copy]]; return [self enc:@"render"]; }
// completes on another thread, after the command buffer committed before it (in commit order, like one serial queue)
- (void)commit {
    committed = YES;
    static dispatch_queue_t q; static dispatch_once_t once; dispatch_once(&once, ^{ q = dispatch_queue_create("m4_host.gpu", DISPATCH_QUEUE_SERIAL); });
    NSArray *hs = [handlers copy];
    dispatch_async(q, ^{ usleep(20000); for (void (^h)(id) in hs) h(self); });
}
@end
@interface HQueue : NSObject { NSString *label; } @end
@implementation HQueue
- (NSString *)label { return label; }
- (void)setLabel:(NSString *)l { label = l; }
- (id)commandBuffer { HCmdBuf *c = [HCmdBuf new]; @synchronized (gCmdBufs) { [gCmdBufs addObject:c]; } return c; }
@end
@interface HPipe : NSObject { @public id desc; } @end
@implementation HPipe @end
// the device under the Metal 4 objects: a queue, and render pipelines it records (nil for a depth format it is told to refuse)
@interface HDevice : NSObject { @public NSMutableArray *built; MTLPixelFormat refuseDepth; } @end
@implementation HDevice
- (id)newCommandQueue { return [HQueue new]; }
- (id)rec:(id)d { [built addObject:[d copy]]; if (refuseDepth && [d depthAttachmentPixelFormat] == refuseDepth) return nil; HPipe *p = [HPipe new]; p->desc = [d copy]; return p; }
- (id)newRenderPipelineStateWithDescriptor:(id)d error:(NSError **)e { return [self rec:d]; }
- (id)newRenderPipelineStateWithDescriptor:(id)d options:(MTLPipelineOption)o reflection:(id *)r error:(NSError **)e { return [self rec:d]; }
- (id)newRenderPipelineStateWithMeshDescriptor:(id)d options:(MTLPipelineOption)o reflection:(id *)r error:(NSError **)e { return [self rec:d]; }
@end
@interface HFunc : NSObject { @public NSString *name; MTLFunctionType type; } @end
@implementation HFunc
- (NSString *)name { return name; }
- (MTLFunctionType)functionType { return type; }
- (NSString *)label { return nil; }
- (void)setLabel:(NSString *)l {}
- (id)device { return nil; }
@end
@interface HLib : NSObject @end
@implementation HLib
- (id)newFunctionWithName:(NSString *)n {
    HFunc *f = [HFunc new]; f->name = n;
    f->type = [n hasPrefix:@"vs"] ? MTLFunctionTypeVertex : [n hasPrefix:@"ms"] ? MTLFunctionTypeMesh : MTLFunctionTypeFragment;
    return f;
}
- (NSString *)label { return nil; }
- (void)setLabel:(NSString *)l {}
@end
@interface HTex : NSObject { @public MTLPixelFormat fmt; } @end
@implementation HTex
- (MTLPixelFormat)pixelFormat { return fmt; }
- (NSUInteger)width { return 8; }
- (NSUInteger)height { return 8; }
- (NSUInteger)depth { return 1; }
- (NSUInteger)sampleCount { return 1; }
- (MTLTextureType)textureType { return MTLTextureType2D; }
@end
static HTex *htex(MTLPixelFormat f) { HTex *t = [HTex new]; t->fmt = f; return t; }
@interface HBuf : NSObject { @public uint64_t addr, len; } @end
@implementation HBuf
- (uint64_t)gpuAddress { return addr; }
- (NSUInteger)length { return (NSUInteger)len; }
@end

// ---- the plugin's objects ----------------------------------------------------------------------------------------------
static const char *gBin;
static HDevice *gDev;
static Class cQueue, cCmdBuf, cAlloc, cCompiler, cArgTable, cAccel;
static void (*gNote)(id, uint64_t, uint64_t);
static NSMutableArray *gKeep;   // the noted buffers (the plugin's address table holds them weakly)
static HBuf *note(uint64_t addr, uint64_t len) { HBuf *b = [HBuf new]; b->addr = addr; b->len = len; [gKeep addObject:b]; gNote(b, addr, len); return b; }

API_AVAILABLE(macos(26.0))
static id<MTL4CommandBuffer> begin(id<MTL4CommandAllocator> a)
{
    id cb = [cCmdBuf new]; set_ivar(cb, "_dev", gDev);
    [(id<MTL4CommandBuffer>)cb beginCommandBufferWithAllocator:a];
    return cb;
}
// the stand-in command buffer under a Metal 4 one (made by its begin)
static HCmdBuf *under(id cb) { Ivar iv = class_getInstanceVariable(object_getClass(cb), "_u"); return iv ? object_getIvar(cb, iv) : nil; }

#pragma clang attribute push (__attribute__((availability(macos, introduced = 26.0))), apply_to = function)

static void case_feedback(void)
{
    id<MTL4CommandQueue> q = [cQueue new]; set_ivar(q, "_dev", gDev);
    id<MTL4CommandAllocator> al = [cAlloc new];
    for (int variant = 0; variant < 3; variant++) {
        static char key;
        dispatch_queue_t fq = nil;
        if (variant == 1) {
            fq = dispatch_queue_create("m4_host.feedback", DISPATCH_QUEUE_SERIAL); dispatch_queue_set_specific(fq, &key, &key, NULL);
            Ivar iv = class_getInstanceVariable(object_getClass(q), "_fb"); object_setIvar(q, iv, fq);
        }
        id<MTL4CommandBuffer> c0 = begin(al), c1 = begin(al), c2 = [cCmdBuf new];   // c2: never begun (empty)
        set_ivar(c2, "_dev", gDev);
        [c0 endCommandBuffer]; [c1 endCommandBuffer]; [c2 endCommandBuffer];
        HCmdBuf *u0 = under(c0), *u1 = under(c1);
        u0->t0 = 100.25; u0->t1 = 100.5; u1->t0 = 100.75; u1->t1 = 101.0;
        __block int calls = 0, onQueue = -1; __block double t0 = 0, t1 = 0; __block NSError *ferr = nil;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        MTL4CommitOptions *o = [MTL4CommitOptions new];
        [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) {
            @synchronized (q) { calls++; t0 = f.GPUStartTime; t1 = f.GPUEndTime; ferr = f.error; onQueue = dispatch_get_specific(&key) == &key; }
            dispatch_semaphore_signal(sem);
        }];
        __block int second = 0;
        [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) { @synchronized (q) { second++; } }];
        __unsafe_unretained id<MTL4CommandBuffer> l[3] = { c0, c1, c2 };
        const NSUInteger n = variant == 2 ? 3 : 2;   // variant 2: the commit ends with the empty command buffer
        [q commit:l count:n options:o];
        const long late = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
        usleep(150000);   // a second (wrong) call would land here
        const char *what = variant == 0 ? "default queue" : variant == 1 ? "queue with a feedbackQueue" : "commit ending with an empty command buffer";
        @synchronized (q) {
            check(!late && calls == 1 && second == 1 && !ferr, "feedback, %s: 2 handlers, one commit of %lu command buffers -> called %d and %d time(s)",
                  what, (unsigned long)n, calls, second);
            check(t0 == 100.25 && t1 == 101.0, "feedback, %s: GPUStartTime %.2f (first command buffer's 100.25), GPUEndTime %.2f (last one's 101.00)", what, t0, t1);
            if (variant == 1) check(onQueue == 1, "feedback: the handler ran on the queue's feedbackQueue (%d)", onQueue);
        }
        if (variant == 1) { Ivar iv = class_getInstanceVariable(object_getClass(q), "_fb"); object_setIvar(q, iv, nil); }
    }
    // a commit without handlers, and one with a handler and no command buffer of this driver
    id<MTL4CommandBuffer> c = begin(al); [c endCommandBuffer];
    __unsafe_unretained id<MTL4CommandBuffer> l1[1] = { c };
    [q commit:l1 count:1];
    __block int calls = 0; dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    MTL4CommitOptions *o = [MTL4CommitOptions new];
    [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) { calls++; dispatch_semaphore_signal(sem); }];
    [q commit:l1 count:0 options:o];
    const long late = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
    check(!late && calls == 1, "feedback: a commit of no command buffers still calls its handler once (%d)", calls);
}

static void case_allocsize(void)
{
    id<MTL4CommandAllocator> a = [cAlloc new];
    const uint64_t s0 = a.allocatedSize;
    id<MTL4CommandBuffer> cb = begin(a);
    const uint64_t s1 = a.allocatedSize;
    id<MTL4ComputeCommandEncoder> ce = [cb computeCommandEncoder];
    [ce setComputePipelineState:(id)[HPipe new]];
    for (int i = 0; i < 100; i++) [ce dispatchThreads:MTLSizeMake(64, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    const uint64_t s2 = a.allocatedSize;
    [ce endEncoding];
    MTL4RenderPassDescriptor *p = [MTL4RenderPassDescriptor new]; p.colorAttachments[0].texture = (id)htex(MTLPixelFormatBGRA8Unorm);
    id<MTL4RenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:p];
    for (int i = 0; i < 50; i++) [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [re endEncoding]; [cb endCommandBuffer];
    const uint64_t s3 = a.allocatedSize;
    [a reset];
    const uint64_t s4 = a.allocatedSize;
    check(s0 == 0 && s1 > s0 && s2 >= s1 + 100 * 64 && s3 >= s2 + 50 * 64 && s4 == 0,
          "allocsize: %llu new, %llu begun, %llu after 100 dispatches, %llu after 50 draws, %llu after reset",
          (unsigned long long)s0, (unsigned long long)s1, (unsigned long long)s2, (unsigned long long)s3, (unsigned long long)s4);
}

static MTL4LibraryFunctionDescriptor *fd(NSString *n) { MTL4LibraryFunctionDescriptor *d = [MTL4LibraryFunctionDescriptor new]; d.library = (id)[HLib new]; d.name = n; return d; }
static MTL4RenderPassDescriptor *rpass(MTLPixelFormat df, MTLPixelFormat sf)
{
    MTL4RenderPassDescriptor *p = [MTL4RenderPassDescriptor new];
    p.colorAttachments[0].texture = (id)htex(MTLPixelFormatBGRA8Unorm);
    p.colorAttachments[0].loadAction = MTLLoadActionClear; p.colorAttachments[0].storeAction = MTLStoreActionDontCare;
    if (df) { p.depthAttachment.texture = (id)htex(df); p.depthAttachment.loadAction = MTLLoadActionClear; p.depthAttachment.storeAction = MTLStoreActionDontCare; }
    if (sf) { p.stencilAttachment.texture = (id)htex(sf); p.stencilAttachment.loadAction = MTLLoadActionClear; p.stencilAttachment.storeAction = MTLStoreActionDontCare; }
    return p;
}
// the pipeline the Metal 3 encoder of the last pass got
static id bound(id<MTL4CommandBuffer> cb)
{
    HEnc *e = under(cb)->encs.lastObject;
    NSInvocation *i = [e callsOf:@selector(setRenderPipelineState:)].lastObject;
    return i ? arg_obj(i, 2) : nil;
}
static id bindIn(id<MTL4CommandAllocator> a, id ps, MTLPixelFormat df, MTLPixelFormat sf)
{
    id<MTL4CommandBuffer> cb = begin(a);
    id<MTL4RenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:rpass(df, sf)];
    [re setRenderPipelineState:ps]; [re setRenderPipelineState:ps];
    [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [re endEncoding]; [cb endCommandBuffer];
    return bound(cb);
}

static void case_depth(void)
{
    id<MTL4Compiler> comp = [cCompiler new]; set_ivar(comp, "_dev", gDev);
    id<MTL4CommandAllocator> a = [cAlloc new];
    MTL4RenderPipelineDescriptor *d = [MTL4RenderPipelineDescriptor new];
    d.vertexFunctionDescriptor = fd(@"vs_main"); d.fragmentFunctionDescriptor = fd(@"fs_main");
    d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    NSError *e = nil;
    [gDev->built removeAllObjects];
    id ps = [comp newRenderPipelineStateWithDescriptor:d compilerTaskOptions:nil error:&e];
    MTLRenderPipelineDescriptor *b0 = gDev->built.lastObject;
    check(ps && gDev->built.count == 1 && b0.depthAttachmentPixelFormat == MTLPixelFormatInvalid,
          "depth: the Metal 4 pipeline is built without a depth format (%lu build(s), depth %lu)%s%s", (unsigned long)gDev->built.count,
          (unsigned long)b0.depthAttachmentPixelFormat, ps ? "" : " - ", ps ? "" : e.localizedDescription.UTF8String);
    if (!ps) return;

    id v0 = bindIn(a, ps, MTLPixelFormatInvalid, MTLPixelFormatInvalid);
    check(v0 == ps && gDev->built.count == 1, "depth: a pass without depth or stencil binds the pipeline itself (%s, %lu build(s))", v0 == ps ? "same" : "other", (unsigned long)gDev->built.count);

    id v1 = bindIn(a, ps, MTLPixelFormatDepth32Float, MTLPixelFormatInvalid);
    MTLRenderPipelineDescriptor *b1 = gDev->built.lastObject;
    check(v1 && v1 != ps && gDev->built.count == 2 && b1.depthAttachmentPixelFormat == MTLPixelFormatDepth32Float &&
          b1.stencilAttachmentPixelFormat == MTLPixelFormatInvalid && b1.colorAttachments[0].pixelFormat == MTLPixelFormatBGRA8Unorm &&
          [[(HFunc *)b1.vertexFunction name] isEqualToString:@"vs_main"],
          "depth: a Depth32Float pass binds a variant built with depth 252 (got %lu, stencil %lu, colour %lu, vertex %s; %lu build(s))",
          (unsigned long)b1.depthAttachmentPixelFormat, (unsigned long)b1.stencilAttachmentPixelFormat, (unsigned long)b1.colorAttachments[0].pixelFormat,
          [(HFunc *)b1.vertexFunction name].UTF8String ?: "-", (unsigned long)gDev->built.count);
    id v1b = bindIn(a, ps, MTLPixelFormatDepth32Float, MTLPixelFormatInvalid);
    check(v1b == v1 && gDev->built.count == 2, "depth: the next Depth32Float pass binds the same variant, nothing built (%lu build(s))", (unsigned long)gDev->built.count);

    id v2 = bindIn(a, ps, MTLPixelFormatDepth32Float_Stencil8, MTLPixelFormatDepth32Float_Stencil8);
    MTLRenderPipelineDescriptor *b2 = gDev->built.lastObject;
    check(v2 && v2 != v1 && v2 != ps && gDev->built.count == 3 && b2.depthAttachmentPixelFormat == MTLPixelFormatDepth32Float_Stencil8 &&
          b2.stencilAttachmentPixelFormat == MTLPixelFormatDepth32Float_Stencil8,
          "depth: a Depth32Float_Stencil8 depth + stencil pass binds its own variant (depth %lu, stencil %lu)",
          (unsigned long)b2.depthAttachmentPixelFormat, (unsigned long)b2.stencilAttachmentPixelFormat);
    id v3 = bindIn(a, ps, MTLPixelFormatInvalid, MTLPixelFormatStencil8);
    MTLRenderPipelineDescriptor *b3 = gDev->built.lastObject;
    check(v3 && v3 != ps && gDev->built.count == 4 && b3.depthAttachmentPixelFormat == MTLPixelFormatInvalid && b3.stencilAttachmentPixelFormat == MTLPixelFormatStencil8,
          "depth: a stencil-only pass: variant with stencil 253 (got %lu), no depth", (unsigned long)b3.stencilAttachmentPixelFormat);

    gDev->refuseDepth = MTLPixelFormatDepth16Unorm;
    id v4 = bindIn(a, ps, MTLPixelFormatDepth16Unorm, MTLPixelFormatInvalid);
    const NSUInteger n4 = gDev->built.count;
    id v4b = bindIn(a, ps, MTLPixelFormatDepth16Unorm, MTLPixelFormatInvalid);
    check(v4 == ps && v4b == ps && n4 == 5 && gDev->built.count == 5, "depth: a variant the device refuses leaves the pipeline, asked once (%lu build(s))", (unsigned long)gDev->built.count);
    gDev->refuseDepth = 0;

    HPipe *m3 = [HPipe new];
    id v5 = bindIn(a, m3, MTLPixelFormatDepth32Float, MTLPixelFormatInvalid);
    check(v5 == m3 && gDev->built.count == 5, "depth: a pipeline no Metal 4 compiler made is bound as it is");

    MTL4MeshRenderPipelineDescriptor *md = [MTL4MeshRenderPipelineDescriptor new];
    md.meshFunctionDescriptor = fd(@"ms_main"); md.fragmentFunctionDescriptor = fd(@"fs_main");
    md.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    id mps = [comp newRenderPipelineStateWithDescriptor:md compilerTaskOptions:nil error:&e];
    const NSUInteger nm = gDev->built.count;
    id v6 = bindIn(a, mps, MTLPixelFormatDepth32Float, MTLPixelFormatInvalid);
    id b6 = gDev->built.lastObject;
    check(mps && v6 && v6 != mps && gDev->built.count == nm + 1 && [b6 isKindOfClass:[MTLMeshRenderPipelineDescriptor class]] &&
          [(MTLMeshRenderPipelineDescriptor *)b6 depthAttachmentPixelFormat] == MTLPixelFormatDepth32Float,
          "depth: a mesh pipeline gets a mesh variant with the pass's depth format (%s)", NSStringFromClass([b6 class]).UTF8String);
}

static void case_suspend(void)
{
    id<MTL4CommandAllocator> a = [cAlloc new];
    struct { MTL4RenderEncoderOptions o; MTLLoadAction load; MTLStoreAction store; const char *name; } k[] = {
        { MTL4RenderEncoderOptionNone, MTLLoadActionClear, MTLStoreActionDontCare, "none" },
        { MTL4RenderEncoderOptionSuspending, MTLLoadActionClear, MTLStoreActionStore, "suspending" },
        { MTL4RenderEncoderOptionResuming, MTLLoadActionLoad, MTLStoreActionDontCare, "resuming" },
        { MTL4RenderEncoderOptionSuspending | MTL4RenderEncoderOptionResuming, MTLLoadActionLoad, MTLStoreActionStore, "resuming and suspending" },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        MTL4RenderPassDescriptor *p = rpass(MTLPixelFormatDepth32Float_Stencil8, MTLPixelFormatDepth32Float_Stencil8);
        p.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;   // a resolve belongs to the part that ends the pass
        p.visibilityResultType = MTLVisibilityResultTypeReset;
        const MTLStoreAction cstore = k[i].o & MTL4RenderEncoderOptionSuspending ? MTLStoreActionStore : MTLStoreActionMultisampleResolve;
        MTLSamplePosition sp[4] = { { 0.25f, 0.25f }, { 0.75f, 0.25f }, { 0.25f, 0.75f }, { 0.75f, 0.75f } };
        [p setSamplePositions:sp count:4];
        id<MTL4CommandBuffer> cb = begin(a);
        id<MTL4RenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:p options:k[i].o];
        [re endEncoding]; [cb endCommandBuffer];
        MTLRenderPassDescriptor *m = under(cb)->passes.lastObject;
        MTLSamplePosition got[8]; const NSUInteger ns = [m getSamplePositions:NULL count:0]; if (ns && ns <= 8) [m getSamplePositions:got count:ns];
        const MTLVisibilityResultType vt = k[i].o & MTL4RenderEncoderOptionResuming ? MTLVisibilityResultTypeAccumulate : MTLVisibilityResultTypeReset;
        check(m && m.colorAttachments[0].loadAction == k[i].load && m.colorAttachments[0].storeAction == cstore &&
              m.depthAttachment.loadAction == k[i].load && m.depthAttachment.storeAction == k[i].store &&
              m.stencilAttachment.loadAction == k[i].load && m.stencilAttachment.storeAction == k[i].store && m.visibilityResultType == vt,
              "suspend: %s -> colour load %lu store %lu, depth load %lu store %lu, stencil load %lu store %lu, visibility %lu",
              k[i].name, (unsigned long)m.colorAttachments[0].loadAction, (unsigned long)m.colorAttachments[0].storeAction,
              (unsigned long)m.depthAttachment.loadAction, (unsigned long)m.depthAttachment.storeAction,
              (unsigned long)m.stencilAttachment.loadAction, (unsigned long)m.stencilAttachment.storeAction, (unsigned long)m.visibilityResultType);
        check(p.colorAttachments[0].loadAction == MTLLoadActionClear && p.colorAttachments[0].storeAction == MTLStoreActionMultisampleResolve &&
              p.depthAttachment.loadAction == MTLLoadActionClear && p.depthAttachment.storeAction == MTLStoreActionDontCare,
              "suspend: %s: the app's descriptor is unchanged", k[i].name);
        if (i == 0) check(ns == 4 && got[1].x == 0.75f && got[2].y == 0.75f, "pass: the 4 custom sample positions are carried (%lu)", (unsigned long)ns);
    }
}

static void case_resid(void)
{
    id<MTL4CommandAllocator> a = [cAlloc new];
    id as = [cAccel new]; [gKeep addObject:as]; gNote(as, 0x7f2000000000ull, 4096);   // as the device notes a structure it makes
    HBuf *vft = note(0x7f2000100000ull, 256);                                          // a function table's buffer
    MTL4ArgumentTableDescriptor *td = [MTL4ArgumentTableDescriptor new]; td.maxBufferBindCount = 4;
    id<MTL4ArgumentTable> t = ((id (*)(id, SEL, id, id))objc_msgSend)([cArgTable alloc], sel_registerName("initWithDescriptor:device:"), td, gDev);
    MTLResourceID r0 = { 0x7f2000000000ull }, r1 = { 0x7f2000100000ull }, r2 = { 0x1234560000ull }, r3 = { 0x7f2000000040ull };
    [t setResource:r0 atBufferIndex:0]; [t setResource:r1 atBufferIndex:1]; [t setResource:r2 atBufferIndex:2]; [t setResource:r3 atBufferIndex:3];
    id<MTL4CommandBuffer> cb = begin(a);
    id<MTL4ComputeCommandEncoder> ce = [cb computeCommandEncoder];
    [ce setComputePipelineState:(id)[HPipe new]]; [ce setArgumentTable:t];
    [ce dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [ce endEncoding];
    MTL4RenderPassDescriptor *p = rpass(MTLPixelFormatInvalid, MTLPixelFormatInvalid);
    id<MTL4RenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:p];
    [re setArgumentTable:t atStages:MTLRenderStageVertex | MTLRenderStageFragment];
    [re drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [re endEncoding]; [cb endCommandBuffer];
    HEnc *c = under(cb)->encs.firstObject, *r = under(cb)->encs.lastObject;
    NSArray *sa = [c callsOf:@selector(setAccelerationStructure:atBufferIndex:)], *sb = [c callsOf:@selector(setBuffer:offset:atIndex:)];
    NSArray *sy = [c callsOf:@selector(setBytes:length:atIndex:)];
    BOOL bufOK = NO; for (NSInvocation *i in sb) if (arg_obj(i, 2) == (id)vft && arg_uint(i, 3) == 0 && arg_uint(i, 4) == 1) bufOK = YES;
    NSMutableArray *byteIdx = [NSMutableArray new]; for (NSInvocation *i in sy) [byteIdx addObject:@(arg_uint(i, 4))];
    check(sa.count == 1 && arg_obj(sa[0], 2) == as && arg_uint(sa[0], 3) == 0, "resid: compute: the structure's resource ID binds the structure at index 0 (%lu call(s))", (unsigned long)sa.count);
    check(bufOK, "resid: compute: a function table's resource ID binds its buffer at offset 0, index 1");
    check([byteIdx isEqualToArray:@[@2, @3]], "resid: compute: an unknown ID and one inside a structure (not its start) stay 8-byte handles (indices %s)",
          [[byteIdx valueForKey:@"stringValue"] componentsJoinedByString:@","].UTF8String);
    check([r callsOf:@selector(setVertexAccelerationStructure:atBufferIndex:)].count == 1 && [r callsOf:@selector(setFragmentAccelerationStructure:atBufferIndex:)].count == 1,
          "resid: render: the structure is bound to the vertex and the fragment stage");
}

static HEnc *accelEnc(id<MTL4CommandBuffer> cb) { for (HEnc *e in under(cb)->encs) if ([e->kind isEqualToString:@"accel"]) return e; return nil; }
static void case_accel(void)
{
    id<MTL4CommandAllocator> a = [cAlloc new];
    HBuf *vb = note(0x7f1000000000ull, 4096), *ib = note(0x7f1000010000ull, 1024), *sb = note(0x7f1000020000ull, 65536), *out = note(0x7f1000040000ull, 256);
    id as = [NSObject new], as2 = [NSObject new];
    MTL4AccelerationStructureTriangleGeometryDescriptor *tri = [MTL4AccelerationStructureTriangleGeometryDescriptor new];
    tri.vertexBuffer = MTL4BufferRangeMake(vb->addr + 256, 72); tri.vertexFormat = MTLAttributeFormatFloat3; tri.vertexStride = 12;
    tri.indexBuffer = MTL4BufferRangeMake(ib->addr + 16, 12); tri.indexType = MTLIndexTypeUInt16; tri.triangleCount = 2;
    tri.opaque = YES; tri.intersectionFunctionTableOffset = 3; tri.label = @"g0";
    tri.primitiveDataBuffer = MTL4BufferRangeMake(vb->addr + 2048, 64); tri.primitiveDataStride = 16; tri.primitiveDataElementSize = 8;
    MTL4AccelerationStructureBoundingBoxGeometryDescriptor *box = [MTL4AccelerationStructureBoundingBoxGeometryDescriptor new];
    box.boundingBoxBuffer = MTL4BufferRangeMake(vb->addr + 1024, 120); box.boundingBoxStride = 24; box.boundingBoxCount = 5;
    MTL4PrimitiveAccelerationStructureDescriptor *pd = [MTL4PrimitiveAccelerationStructureDescriptor new];
    pd.geometryDescriptors = @[tri, box]; pd.usage = MTLAccelerationStructureUsageRefit;

    id<MTL4CommandBuffer> cb = begin(a);
    id<MTL4ComputeCommandEncoder> ce = [cb computeCommandEncoder];
    [ce buildAccelerationStructure:as descriptor:pd scratchBuffer:MTL4BufferRangeMake(sb->addr + 512, 4096)];
    MTL4InstanceAccelerationStructureDescriptor *id1 = [MTL4InstanceAccelerationStructureDescriptor new];
    id1.instanceDescriptorBuffer = MTL4BufferRangeMake(out->addr, 144); id1.instanceCount = 2;
    id1.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect; id1.instanceDescriptorStride = 72;
    [ce buildAccelerationStructure:as2 descriptor:id1 scratchBuffer:MTL4BufferRangeMake(sb->addr, 4096)];
    MTL4IndirectInstanceAccelerationStructureDescriptor *id2 = [MTL4IndirectInstanceAccelerationStructureDescriptor new];
    id2.instanceDescriptorBuffer = MTL4BufferRangeMake(out->addr + 64, 72); id2.maxInstanceCount = 1;
    id2.instanceCountBuffer = MTL4BufferRangeMake(out->addr + 8, 4); id2.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect;
    [ce buildAccelerationStructure:as2 descriptor:id2 scratchBuffer:MTL4BufferRangeMake(sb->addr, 4096)];
    [ce refitAccelerationStructure:as descriptor:pd destination:as2 scratchBuffer:MTL4BufferRangeMake(sb->addr + 8192, 4096) options:MTLAccelerationStructureRefitOptionVertexData];
    [ce refitAccelerationStructure:as descriptor:pd destination:nil scratchBuffer:MTL4BufferRangeMake(0, 0)];
    [ce writeCompactedAccelerationStructureSize:as toBuffer:MTL4BufferRangeMake(out->addr + 8, 8)];
    [ce copyAccelerationStructure:as toAccelerationStructure:as2];
    [ce copyAndCompactAccelerationStructure:as toAccelerationStructure:as2];
    // dropped: motion geometry; an address no noted buffer holds
    MTL4AccelerationStructureMotionTriangleGeometryDescriptor *mot = [MTL4AccelerationStructureMotionTriangleGeometryDescriptor new];
    MTL4PrimitiveAccelerationStructureDescriptor *pm = [MTL4PrimitiveAccelerationStructureDescriptor new]; pm.geometryDescriptors = @[mot];
    [ce buildAccelerationStructure:as descriptor:pm scratchBuffer:MTL4BufferRangeMake(sb->addr, 4096)];
    MTL4AccelerationStructureTriangleGeometryDescriptor *lost = [MTL4AccelerationStructureTriangleGeometryDescriptor new];
    lost.vertexBuffer = MTL4BufferRangeMake(0x7e0000000000ull, 36); lost.triangleCount = 1;
    MTL4PrimitiveAccelerationStructureDescriptor *pl = [MTL4PrimitiveAccelerationStructureDescriptor new]; pl.geometryDescriptors = @[lost];
    [ce buildAccelerationStructure:as descriptor:pl scratchBuffer:MTL4BufferRangeMake(sb->addr, 4096)];
    const BOOL tens = [ce respondsToSelector:@selector(copyFromTensor:sourceOrigin:sourceDimensions:toTensor:destinationOrigin:destinationDimensions:)] &&
                      [ce respondsToSelector:@selector(copyFromTensor:sourceOrigin:sourceDimensions:sourcePlane:toTensor:destinationOrigin:destinationDimensions:destinationPlane:)];
    id none = gKeep.count > 1000000 ? gKeep : nil;   // nil, as a variable (the parameters are nonnull)
    if (tens) [ce copyFromTensor:none sourceOrigin:none sourceDimensions:none toTensor:none destinationOrigin:none destinationDimensions:none];
    [ce dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [ce endEncoding]; [cb endCommandBuffer];

    HCmdBuf *u = under(cb);
    NSMutableArray *kinds = [NSMutableArray new]; for (HEnc *e in u->encs) [kinds addObject:e->kind];
    check([kinds isEqualToArray:@[@"accel", @"compute"]], "accel: the acceleration structure work shares one Metal 3 encoder, the dispatch after it a compute one (%s)",
          [kinds componentsJoinedByString:@","].UTF8String);
    HEnc *e = accelEnc(cb);
    NSArray<NSInvocation *> *builds = [e callsOf:@selector(buildAccelerationStructure:descriptor:scratchBuffer:scratchBufferOffset:)];
    check(builds.count == 3, "accel: 3 builds reach the Metal 3 encoder (motion geometry and an unknown address are dropped): %lu", (unsigned long)builds.count);
    if (builds.count < 3) return;
    MTLPrimitiveAccelerationStructureDescriptor *m = arg_obj(builds[0], 3);
    MTLAccelerationStructureTriangleGeometryDescriptor *t = [m isKindOfClass:[MTLPrimitiveAccelerationStructureDescriptor class]] ? (id)m.geometryDescriptors.firstObject : nil;
    MTLAccelerationStructureBoundingBoxGeometryDescriptor *bx = m.geometryDescriptors.count > 1 ? (id)m.geometryDescriptors[1] : nil;
    check(arg_obj(builds[0], 2) == as && arg_obj(builds[0], 4) == sb && arg_uint(builds[0], 5) == 512 && m.usage == MTLAccelerationStructureUsageRefit,
          "accel: primitive build: structure, scratch buffer + 512 (%lu), usage Refit", (unsigned long)arg_uint(builds[0], 5));
    check([t isKindOfClass:[MTLAccelerationStructureTriangleGeometryDescriptor class]] && t.vertexBuffer == (id)vb && t.vertexBufferOffset == 256 &&
          t.vertexStride == 12 && t.vertexFormat == MTLAttributeFormatFloat3 && t.indexBuffer == (id)ib && t.indexBufferOffset == 16 &&
          t.indexType == MTLIndexTypeUInt16 && t.triangleCount == 2 && t.opaque && t.intersectionFunctionTableOffset == 3 && [t.label isEqualToString:@"g0"] &&
          t.primitiveDataBuffer == (id)vb && t.primitiveDataBufferOffset == 2048 && t.primitiveDataStride == 16 && t.primitiveDataElementSize == 8 && !t.transformationMatrixBuffer,
          "accel: triangle geometry: vertices at +%lu, indices at +%lu, %lu triangles, primitive data at +%lu, no transform",
          (unsigned long)t.vertexBufferOffset, (unsigned long)t.indexBufferOffset, (unsigned long)t.triangleCount, (unsigned long)t.primitiveDataBufferOffset);
    check([bx isKindOfClass:[MTLAccelerationStructureBoundingBoxGeometryDescriptor class]] && bx.boundingBoxBuffer == (id)vb && bx.boundingBoxBufferOffset == 1024 &&
          bx.boundingBoxStride == 24 && bx.boundingBoxCount == 5, "accel: bounding box geometry: boxes at +%lu, stride %lu, %lu boxes",
          (unsigned long)bx.boundingBoxBufferOffset, (unsigned long)bx.boundingBoxStride, (unsigned long)bx.boundingBoxCount);
    MTLInstanceAccelerationStructureDescriptor *i1 = arg_obj(builds[1], 3);
    check([i1 isKindOfClass:[MTLInstanceAccelerationStructureDescriptor class]] && i1.instanceDescriptorBuffer == (id)out && i1.instanceDescriptorBufferOffset == 0 &&
          i1.instanceCount == 2 && i1.instanceDescriptorStride == 72 && i1.instanceDescriptorType == MTLAccelerationStructureInstanceDescriptorTypeIndirect &&
          !i1.instancedAccelerationStructures.count, "accel: instance descriptor: %s, %lu instances of type %lu",
          NSStringFromClass([i1 class]).UTF8String, (unsigned long)i1.instanceCount, (unsigned long)i1.instanceDescriptorType);
    MTLIndirectInstanceAccelerationStructureDescriptor *i2 = arg_obj(builds[2], 3);
    check([i2 isKindOfClass:[MTLIndirectInstanceAccelerationStructureDescriptor class]] && i2.instanceDescriptorBuffer == (id)out && i2.instanceDescriptorBufferOffset == 64 &&
          i2.instanceCountBuffer == (id)out && i2.instanceCountBufferOffset == 8 && i2.maxInstanceCount == 1,
          "accel: indirect instance descriptor: descriptors at +%lu, count at +%lu", (unsigned long)i2.instanceDescriptorBufferOffset, (unsigned long)i2.instanceCountBufferOffset);
    NSArray *ro = [e callsOf:@selector(refitAccelerationStructure:descriptor:destination:scratchBuffer:scratchBufferOffset:options:)];
    NSArray *rf = [e callsOf:@selector(refitAccelerationStructure:descriptor:destination:scratchBuffer:scratchBufferOffset:)];
    check(ro.count == 1 && arg_obj(ro[0], 4) == as2 && arg_obj(ro[0], 5) == sb && arg_uint(ro[0], 6) == 8192 && arg_uint(ro[0], 7) == MTLAccelerationStructureRefitOptionVertexData &&
          rf.count == 1 && arg_obj(rf[0], 4) == nil && arg_obj(rf[0], 5) == nil,
          "accel: refits (with options into another structure, scratch +8192; in place without scratch): %lu + %lu", (unsigned long)ro.count, (unsigned long)rf.count);
    NSArray *wc = [e callsOf:@selector(writeCompactedAccelerationStructureSize:toBuffer:offset:sizeDataType:)];
    check(wc.count == 1 && arg_obj(wc[0], 3) == out && arg_uint(wc[0], 4) == 8 && arg_uint(wc[0], 5) == MTLDataTypeULong,
          "accel: compacted size into the buffer at +8 as a 64-bit value (data type %lu)", wc.count ? (unsigned long)arg_uint(wc[0], 5) : 0ul);
    check([e callsOf:@selector(copyAccelerationStructure:toAccelerationStructure:)].count == 1 &&
          [e callsOf:@selector(copyAndCompactAccelerationStructure:toAccelerationStructure:)].count == 1, "accel: copy and copy-and-compact forwarded");
    check(tens, "accel: the compute encoder answers both tensor copies (dropped: no tensors here)");
}

static void run(int argc, char **argv)
{
    static const struct { const char *n; void (*f)(void); } cases[] = {
        { "feedback", case_feedback }, { "allocsize", case_allocsize }, { "depth", case_depth }, { "suspend", case_suspend }, { "resid", case_resid }, { "accel", case_accel } };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        BOOL want = argc < 3;
        for (int a = 2; a < argc; a++) if (!strcmp(argv[a], cases[i].n)) want = YES;
        if (!want) continue;
        printf("== %s\n", cases[i].n);
        @autoreleasepool { cases[i].f(); }
    }
}

#pragma clang attribute pop

int main(int argc, char **argv)
{
    @autoreleasepool {
        setvbuf(stdout, NULL, _IOLBF, 0);
        if (argc < 2) { fprintf(stderr, "usage: %s <NVMTLDriver.bundle | NVMTLDriver> [case ...]\n", argv[0]); return 2; }
        NSString *bin = plugin_image_binary(argv[1]);
        BOOL isDir = NO;
        [[NSFileManager defaultManager] fileExistsAtPath:@(argv[1]) isDirectory:&isDir];
        if (isDir) {
            NSError *e = nil;
            if (![[NSBundle bundleWithPath:@(argv[1])] loadAndReturnError:&e]) { printf("setup: cannot load %s: %s\n", argv[1], e.localizedDescription.UTF8String); return 2; }
        } else if (!dlopen(argv[1], RTLD_NOW | RTLD_GLOBAL)) { printf("setup: dlopen %s: %s\n", argv[1], dlerror()); return 2; }
        void *h = bin ? dlopen(bin.fileSystemRepresentation, RTLD_NOW | RTLD_NOLOAD) : NULL;
        if (!h) { printf("setup: %s is not loaded as %s\n", argv[1], bin ? bin.UTF8String : "(no executable)"); return 2; }
        gBin = bin.fileSystemRepresentation;
        gNote = dlsym(h, "nvmtl_m4_note_buffer");
        cQueue = plugin_image_class(gBin, "NVMTL4Queue"); cCmdBuf = plugin_image_class(gBin, "NVMTL4CommandBuffer");
        cAlloc = plugin_image_class(gBin, "NVMTL4Allocator"); cCompiler = plugin_image_class(gBin, "NVMTL4Compiler");
        cArgTable = plugin_image_class(gBin, "NVMTL4ArgumentTable"); cAccel = plugin_image_class(gBin, "NVMTLAccelerationStructure");
        if (!gNote || !cQueue || !cCmdBuf || !cAlloc || !cCompiler || !cArgTable || !cAccel) { printf("setup: the plugin has no nvmtl_m4_note_buffer or NVMTL4 classes\n"); return 2; }
        if (plugin_image_foreign(gBin, (const void *)gNote, cCmdBuf, "setup")) return 2;
        gDev = [HDevice new]; gDev->built = [NSMutableArray new]; gCmdBufs = [NSMutableArray new]; gKeep = [NSMutableArray new];
        if (@available(macOS 26.0, *)) run(argc, argv);
        else { printf("SKIP: the Metal 4 classes need macOS 26\n"); return 3; }
        if (plugin_image_foreign(gBin, NULL, Nil, "setup")) {
            printf("%d PASS, %d FAIL (not counted: another NVMTLDriver was loaded during the checks)\n", npass, nfail); return 2; }
        printf("%d PASS, %d FAIL\n", npass, nfail);
        return nfail ? 4 : 0;
    }
}
