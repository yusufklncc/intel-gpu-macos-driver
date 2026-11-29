// SPDX-License-Identifier: MIT
// mtl_yuv422: Metal's packed 4:2:2 textures (MTLPixelFormatGBGR422 / BGRG422), the formats CoreVideo gives camera frames
// ('2vuy', 'yuvs') to Metal in. A camera preview stayed black while the plugin refused them (nullmoth #568). Each path the
// plugin carries is read back by a kernel (read() at every pixel) and compared with nullmoth/plugin/nvmtl_yuv422.h's
// decoder, which matched what Apple's GPUs return (on an M1 Pro this program passes on Apple's own driver too):
//   1. a texture of its own, filled by replaceRegion; getBytes gives the packed bytes back
//   2. a texture over an IOSurface ('2vuy' and 'yuvs'), read, the surface rewritten by the CPU, read again (the seed)
//   3. CVMetalTextureCache over a '2vuy' CVPixelBuffer, as AVFoundation's camera frames reach Core Image / Photo Booth
//   4. a buffer-to-texture blit (the plugin's GPU conversion pass)
//   5. a render-target 4:2:2 descriptor: refused by the plugin, made by Apple's driver - only reported
//
//   clang -fobjc-arc -O1 -g -Wall -I nullmoth/plugin -o mtl_yuv422 user/tests/metal/mtl_yuv422.m \
//     -framework Foundation -framework Metal -framework IOSurface -framework CoreVideo
//   ./mtl_yuv422              the Arc if there is one, else the default device
//   ./mtl_yuv422 --expect-off a run with NVMTL_PROCESS_ENV=1 NVMTL_YUV422=0: every 4:2:2 texture must be refused (nil)
// Exit: 0 all as expected, 1 a value differs, 2 no device / pipeline.
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#import <CoreVideo/CoreVideo.h>
#include <stdio.h>
#include <string.h>
#include "nvmtl_yuv422.h"

static NSString *const kSrc = @"#include <metal_stdlib>\nusing namespace metal;\n"
 "kernel void k(texture2d<float, access::read> t [[texture(0)]], device float4 *o [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {\n"
 "  if (p.x < t.get_width() && p.y < t.get_height()) o[p.y * t.get_width() + p.x] = t.read(p); }\n";
static id<MTLDevice> D; static id<MTLCommandQueue> Q; static id<MTLComputePipelineState> P;
static int bad;
static void result(const char *what, int ok, const char *detail) { printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, detail ? ": " : "", detail ? detail : ""); bad += !ok; }

// reads every pixel of rows [y0, y0 + n) of t and compares it with the decoder's RGBA8 for `packed` (the first of those rows;
// rows of 2*w bytes, `stride` apart)
static int check_rows(id<MTLTexture> t, uint32_t fmt, const uint8_t *packed, size_t stride, uint32_t y0, uint32_t n, char *why, size_t whylen) {
    const uint32_t w = (uint32_t)t.width, h = (uint32_t)t.height;
    id<MTLBuffer> o = [D newBufferWithLength:(NSUInteger)w * h * 16 options:MTLResourceStorageModeShared];
    memset(o.contents, 0, o.length);
    id<MTLCommandBuffer> cb = [Q commandBuffer]; id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
    [en setComputePipelineState:P]; [en setTexture:t atIndex:0]; [en setBuffer:o offset:0 atIndex:0];
    [en dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(MIN(w, 16u), 1, 1)]; [en endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    if (cb.error) { snprintf(why, whylen, "command buffer error %s", cb.error.localizedDescription.UTF8String); return 0; }
    const float *r = o.contents; uint8_t want[4 * 4096];
    for (uint32_t y = y0; y < y0 + n && y < h; y++) {
        nvmtl_y422_decode_row(fmt, packed + (y - y0) * stride, w, want);
        for (uint32_t x = 0; x < w; x++) for (int c = 0; c < 4; c++) {
            const float got = r[((size_t)y * w + x) * 4 + c] * 255.0f, exp = want[4 * x + c];
            if (got < exp - 0.6f || got > exp + 0.6f) {
                snprintf(why, whylen, "pixel (%u,%u) channel %d reads %.1f/255, want %u (format %u)", x, y, c, got, want[4 * x + c], fmt); return 0; }
        }
    }
    if (y0 || n != h) snprintf(why, whylen, "%ux%u, rows %u-%u as decoded", w, h, y0, y0 + n - 1);
    else snprintf(why, whylen, "%ux%u, every pixel as decoded", w, h);
    return 1;
}
static int check_texture(id<MTLTexture> t, uint32_t fmt, const uint8_t *packed, size_t stride, char *why, size_t whylen) {
    return check_rows(t, fmt, packed, stride, 0, (uint32_t)t.height, why, whylen);
}
static void fill(uint8_t *b, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) { seed = seed * 1103515245u + 12345u; b[i] = (uint8_t)(seed >> 16); } }

int main(int argc, char **argv) { @autoreleasepool {
    const int expectOff = argc > 1 && !strcmp(argv[1], "--expect-off");
    for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Arc"]) D = x;
    if (!D) D = MTLCreateSystemDefaultDevice();
    if (!D) { printf("no Metal device\n"); return 2; }
    printf("device %s%s\n", D.name.UTF8String, expectOff ? " (expecting 4:2:2 switched off)" : "");
    NSError *e = nil; id<MTLLibrary> l = [D newLibraryWithSource:kSrc options:nil error:&e];
    P = l ? [D newComputePipelineStateWithFunction:[l newFunctionWithName:@"k"] error:&e] : nil;
    if (!P) { printf("FAIL pipeline %s\n", e.localizedDescription.UTF8String); return 2; }
    Q = [D newCommandQueue];
    char why[256];
    const MTLPixelFormat fm[2] = { MTLPixelFormatGBGR422, MTLPixelFormatBGRG422 };
    const char *fname[2] = { "GBGR422", "BGRG422" };

    // ---- 1. own texture: the eight pixels upstream measured, then a 64x3 random image
    for (int f = 0; f < 2; f++) {
        const uint8_t m[16] = { 10, 100, 20, 200, 30, 120, 40, 220, 50, 140, 60, 240, 70, 160, 80, 250 };
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fm[f] width:8 height:1 mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead;
        id<MTLTexture> t = [D newTextureWithDescriptor:td];
        char name[64]; snprintf(name, sizeof name, "1 own %s 8x1 (measured values)", fname[f]);
        if (expectOff) { result(name, t == nil, t ? "made although NVMTL_YUV422=0" : "refused, as switched off"); continue; }
        if (!t) { result(name, 0, "newTextureWithDescriptor returned nil"); continue; }
        [t replaceRegion:MTLRegionMake2D(0, 0, 8, 1) mipmapLevel:0 withBytes:m bytesPerRow:16];
        result(name, check_texture(t, (uint32_t)fm[f], m, 16, why, sizeof why), why);
        uint8_t back[16] = { 0 }; [t getBytes:back bytesPerRow:16 fromRegion:MTLRegionMake2D(0, 0, 8, 1) mipmapLevel:0];
        snprintf(name, sizeof name, "1 own %s getBytes", fname[f]);
        result(name, !memcmp(back, m, 16), "the packed bytes come back");
        enum { W = 64, H = 3 }; uint8_t img[W * 2 * H]; fill(img, sizeof img, 7u + (unsigned)f);
        td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fm[f] width:W height:H mipmapped:NO]; td.usage = MTLTextureUsageShaderRead;
        t = [D newTextureWithDescriptor:td];
        [t replaceRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0 withBytes:img bytesPerRow:W * 2];
        snprintf(name, sizeof name, "1 own %s 64x3 random", fname[f]);
        result(name, t && check_texture(t, (uint32_t)fm[f], img, W * 2, why, sizeof why), t ? why : "nil");
        // a sub-rectangle of whole pairs: the rows' chroma neighbours change with it
        uint8_t patch[8 * 2] = { 0 }; fill(patch, sizeof patch, 99u);
        [t replaceRegion:MTLRegionMake2D(10, 1, 4, 2) mipmapLevel:0 withBytes:patch bytesPerRow:8];
        for (int y = 0; y < 2; y++) memcpy(img + (1 + y) * W * 2 + 10 * 2, patch + y * 8, 8);
        snprintf(name, sizeof name, "1 own %s replaceRegion (10,1) 4x2", fname[f]);
        result(name, t && check_texture(t, (uint32_t)fm[f], img, W * 2, why, sizeof why), t ? why : "nil");
    }

    // ---- 2. over an IOSurface: '2vuy' is BGRG422 (Cb Y0 Cr Y1), 'yuvs' GBGR422 (Y0 Cb Y1 Cr)
    for (int f = 0; f < 2; f++) {
        enum { W = 96, H = 4 };
        const uint32_t cc = f ? '2vuy' : 'yuvs';
        NSDictionary *props = @{ (id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H), (id)kIOSurfaceBytesPerElement: @4,
                                 (id)kIOSurfaceElementWidth: @2, (id)kIOSurfaceBytesPerRow: @(W * 2 + 64), (id)kIOSurfacePixelFormat: @(cc) };
        IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)props);
        char name[80]; snprintf(name, sizeof name, "2 IOSurface '%s' %s %dx%d", f ? "2vuy" : "yuvs", fname[f], W, H);
        if (!s) { result(name, 0, "IOSurfaceCreate failed"); continue; }
        const size_t stride = IOSurfaceGetBytesPerRow(s);
        uint8_t img[(W * 2 + 64) * H];
        IOSurfaceLock(s, 0, NULL); fill(IOSurfaceGetBaseAddress(s), stride * H, 21u + (unsigned)f); memcpy(img, IOSurfaceGetBaseAddress(s), stride * H); IOSurfaceUnlock(s, 0, NULL);
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fm[f] width:W height:H mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead; td.storageMode = MTLStorageModeShared;
        id<MTLTexture> t = [D newTextureWithDescriptor:td iosurface:s plane:0];
        if (expectOff) { result(name, t == nil, t ? "made although NVMTL_YUV422=0" : "refused, as switched off"); CFRelease(s); continue; }
        if (!t) { result(name, 0, "newTextureWithDescriptor:iosurface:plane: returned nil"); CFRelease(s); continue; }
        result(name, check_texture(t, (uint32_t)fm[f], img, stride, why, sizeof why), why);
        result("2   the texture names its surface", t.iosurface == s && t.iosurfacePlane == 0, NULL);
        IOSurfaceLock(s, 0, NULL); fill(IOSurfaceGetBaseAddress(s), stride * H, 555u + (unsigned)f); memcpy(img, IOSurfaceGetBaseAddress(s), stride * H); IOSurfaceUnlock(s, 0, NULL);
        snprintf(name, sizeof name, "2 IOSurface '%s' rewritten by the CPU, read again", f ? "2vuy" : "yuvs");
        result(name, check_texture(t, (uint32_t)fm[f], img, stride, why, sizeof why), why);
        t = nil; CFRelease(s);
    }

    // ---- 3. CVMetalTextureCache over a '2vuy' pixel buffer (the camera's frames on their way to Core Image)
    {
        enum { W = 128, H = 2 };
        CVPixelBufferRef pb = NULL; CVMetalTextureCacheRef cache = NULL;
        NSDictionary *attrs = @{ (id)kCVPixelBufferIOSurfacePropertiesKey: @{}, (id)kCVPixelBufferMetalCompatibilityKey: @YES };
        CVReturn rc = CVPixelBufferCreate(NULL, W, H, kCVPixelFormatType_422YpCbCr8, (__bridge CFDictionaryRef)attrs, &pb);
        if (rc == kCVReturnSuccess) rc = CVMetalTextureCacheCreate(NULL, NULL, D, NULL, &cache);
        if (rc != kCVReturnSuccess) result("3 CVMetalTextureCache '2vuy'", 0, "pixel buffer / texture cache could not be made");
        else {
            CVPixelBufferLockBaseAddress(pb, 0);
            const size_t stride = CVPixelBufferGetBytesPerRow(pb); uint8_t img[4096 * H];
            fill(CVPixelBufferGetBaseAddress(pb), stride * H, 1234u); memcpy(img, CVPixelBufferGetBaseAddress(pb), stride * H);
            CVPixelBufferUnlockBaseAddress(pb, 0);
            CVMetalTextureRef ct = NULL;
            rc = CVMetalTextureCacheCreateTextureFromImage(NULL, cache, pb, NULL, MTLPixelFormatBGRG422, W, H, 0, &ct);
            id<MTLTexture> t = ct ? CVMetalTextureGetTexture(ct) : nil;
            if (expectOff) result("3 CVMetalTextureCache '2vuy' as BGRG422", t == nil, t ? "made although NVMTL_YUV422=0" : "refused, as switched off");
            else if (!t) result("3 CVMetalTextureCache '2vuy' as BGRG422", 0, "no texture (the black camera preview of #568)");
            else result("3 CVMetalTextureCache '2vuy' as BGRG422", check_texture(t, NVMTL_PF_BGRG422, img, stride, why, sizeof why), why);
            t = nil; if (ct) CFRelease(ct);
        }
        if (cache) CFRelease(cache); if (pb) CVPixelBufferRelease(pb);
    }

    if (!expectOff) {
        // ---- 4. buffer -> texture blit: whole-width rows at row 1 of a 32x4 texture
        for (int f = 0; f < 2; f++) {
            enum { W = 32, H = 4, PITCH = 80 };
            uint8_t src[PITCH * 2]; fill(src, sizeof src, 77u + (unsigned)f);
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fm[f] width:W height:H mipmapped:NO];
            td.usage = MTLTextureUsageShaderRead; td.storageMode = MTLStorageModePrivate;
            id<MTLTexture> t = [D newTextureWithDescriptor:td];
            id<MTLBuffer> b = [D newBufferWithBytes:src length:sizeof src options:MTLResourceStorageModeShared];
            char name[64]; snprintf(name, sizeof name, "4 blit buffer -> %s rows 1-2", fname[f]);
            if (!t) { result(name, 0, "nil texture"); continue; }
            id<MTLCommandBuffer> cb = [Q commandBuffer]; id<MTLBlitCommandEncoder> be = [cb blitCommandEncoder];
            [be copyFromBuffer:b sourceOffset:0 sourceBytesPerRow:PITCH sourceBytesPerImage:PITCH * 2 sourceSize:MTLSizeMake(W, 2, 1)
                     toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 1, 0)];
            [be endEncoding]; [cb commit]; [cb waitUntilCompleted];
            // only rows 1-2 are compared: what a Private texture holds before its first write is not defined
            result(name, !cb.error && check_rows(t, (uint32_t)fm[f], src, PITCH, 1, 2, why, sizeof why), cb.error ? "blit command buffer error" : why);
        }
        // ---- 5. what the plugin refuses (reported, not failed: Apple's driver takes them)
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRG422 width:16 height:2 mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        id<MTLTexture> rt = [D newTextureWithDescriptor:td];
        printf("INFO 5 a render-target BGRG422 texture: %s\n", rt ? "made" : "refused (nil)");
        // (an odd width is not asked: Metal's own descriptor validation asserts on it before Apple's driver sees it)
    }
    printf("%s (%d failed)\n", bad ? "FAILED" : "ALL PASS", bad);
    return bad ? 1 : 0;
} }
