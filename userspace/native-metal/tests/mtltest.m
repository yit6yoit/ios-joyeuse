// SPDX-License-Identifier: MIT
/* The Metal side of 3D, on the phone: mtltest [-b BUNDLE] [TEST]
 * Without -b the system's own device; with it the driver in BUNDLE, loaded into this process only. Every shader is
 * compiled from the text below, as WebGL and many games do it. */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreImage/CoreImage.h>
#import <MetalPerformanceShaders/MetalPerformanceShaders.h>
#import <SceneKit/SceneKit.h>
#import <SpriteKit/SpriteKit.h>
#import <IOSurface/IOSurfaceRef.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreText/CoreText.h>
#include <mach/mach.h>
#include <unistd.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>

static id<MTLDevice> dev; static id<MTLCommandQueue> queue; static id<MTLLibrary> lib;
static unsigned failed, passed; static const char *test;
static void bad(const char *f, ...) { va_list a; va_start(a, f); printf("FAIL %s: ", test); vprintf(f, a); printf("\n"); va_end(a); failed++; }
#define NEED(x) do { if (!(x)) { bad("%s", #x); return; } } while (0)
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static NSString *const source = @"#include <metal_stdlib>\nusing namespace metal;\n"
"struct U { float4x4 m; float4 c; };\nstruct O { float4 p [[position]]; float4 c; float2 uv; };\n"
"vertex O vs(uint i [[vertex_id]], constant packed_float4 *p [[buffer(0)]], constant U &u [[buffer(1)]]) { O o; o.p = u.m * float4(p[i]); o.c = u.c; o.uv = o.p.xy * 0.5 + 0.5; return o; }\n"
"vertex O vt(uint i [[vertex_id]], constant packed_float4 *p [[buffer(0)]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { O o; o.p = float4(p[i]); o.c = t.sample(s, float2(0.5), level(0)); o.uv = float2(0); return o; }\n"
"struct A { float3 p [[attribute(0)]]; float2 uv [[attribute(1)]]; float3 n [[attribute(2)]]; };\n"
"vertex O vm(A a [[stage_in]], constant U &u [[buffer(1)]]) { O o; o.p = u.m * float4(a.p, 1); o.uv = a.uv; o.c = float4(u.c.rgb * max(dot(normalize(a.n), normalize(float3(1, 2, 3))), 0.2), 1); return o; }\n"
"fragment float4 fc(O i [[stage_in]]) { return i.c; }\n"
"fragment float4 ft(O i [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, i.uv) * i.c; }\n"
"struct M { float4 a [[color(0)]]; float4 b [[color(1)]]; };\nfragment M f2(O i [[stage_in]]) { M m; m.a = i.c; m.b = float4(1 - i.c.rgb, 1); return m; }\n"
"fragment float4 fu(O i [[stage_in]], float4 d [[color(0)]]) { return float4(d.rgb * 0.5 + i.c.rgb * 0.5, 1); }\nfragment M fw(O i [[stage_in]], float4 d [[color(1)]]) { M m; m.a = d; m.b = float4(0); return m; }\n"
"struct CI { packed_float2 p, q; };\nstruct CO { float4 p [[position]]; float2 q; };\n"
"vertex CO vc(uint i [[vertex_id]], constant CI *v [[buffer(0)]]) { CO o; o.p = float4(v[i].p, 0, 1); o.q = v[i].q; return o; }\n"
"struct KB { float4 b [[color(1)]]; };\nfragment KB fsave(CO i [[stage_in]], float4 d [[color(0)]]) { KB k; k.b = d; return k; }\n"
"fragment float4 frest(CO i [[stage_in]], float4 d [[color(0)]], float4 k [[color(1)]]) { float e = length(i.q); float a = saturate((1 - e) / max(fwidth(e), 0.0001) + 0.5); return mix(k, d, a); }\n"
"constant bool red [[function_constant(0)]];\nfragment float4 fk(O i [[stage_in]]) { return red ? float4(1, 0, 0, 1) : float4(0, 0, 1, 1); }\n"
// WebGL's uniforms are at 17 and 19; the GPU has 16 places
"struct H { float4 a, b; };\n"
"vertex O vh(uint i [[vertex_id]], constant packed_float4 *p [[buffer(0)]], constant H &h [[buffer(17)]], constant U &u [[buffer(19)]], constant H &k [[buffer(30)]]) { O o; float4 q = float4(p[i]); o.p = float4(q.xyz * (0.7 * h.a.x + 0.3 * k.b.x), q.w); o.c = u.c * 0.3 + h.b * 0.7; o.uv = q.xy; return o; }\n"
"fragment float4 fh(O i [[stage_in]], constant H &h [[buffer(17)]], constant U &u [[buffer(18)]]) { return float4((i.c.rgb - 0.45) * h.a.xyz * u.c.rgb * 0.9 + 0.35, 1); }\n"
// hidden: one program under two names; the driver knows where the first one's rectangles land (driver/sweet_quad.h)
"struct FI { float4 at [[attribute(0)]]; };\nstruct FO { float4 at [[position]]; };\nstruct F2 { float4 a [[color(0)]]; float4 b [[color(1)]]; };\n"
"vertex FO fixed_vert_lph_spc(FI in [[stage_in]], constant float4x4 &m [[buffer(2)]]) { FO o; o.at = m * in.at; return o; }\n"
"vertex FO fixed_vert_unknown(FI in [[stage_in]], constant float4x4 &m [[buffer(2)]]) { FO o; o.at = m * in.at; return o; }\n"
"fragment float4 flat1(constant float4 &c [[buffer(0)]]) { return c; }\nfragment F2 flat2(constant float4 &c [[buffer(0)]]) { F2 o; o.a = c; o.b = c.zyxw; return o; }\n"
"fragment float4 flatholes(FO in [[stage_in]], constant float4 &c [[buffer(0)]]) { if ((uint(in.at.x) ^ uint(in.at.y)) & 4) discard_fragment(); return c; }\n"
"fragment float4 flatcount(constant float4 &c [[buffer(0)]], device atomic_uint *n [[buffer(1)]]) { atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return c; }\n"
"fragment float4 flatread(float4 d [[color(0)]], constant float4 &c [[buffer(0)]]) { return d * 0.5 + c * 0.5; }\n"
"kernel void ka(device uint *a [[buffer(0)]]) { a[0] = 3; a[1] = 1; a[2] = 0; a[3] = 0; }\n"
"kernel void kf(device uint *o [[buffer(0)]], uint i [[thread_position_in_grid]]) { o[i] = i * i; }\n";

struct U { float m[16], c[4]; };
static id<MTLBuffer> uni(float r, float g, float b) { struct U u = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, { r, g, b, 1 } }; return [[dev newBufferWithBytes:&u length:sizeof u options:0] autorelease]; }
static id<MTLBuffer> tri(float z) { const float p[12] = { -1, -1, z, 1, 3, -1, z, 1, -1, 3, z, 1 }; return [[dev newBufferWithBytes:p length:sizeof p options:0] autorelease]; }
static id<MTLTexture> tex(MTLPixelFormat f, NSUInteger n, NSUInteger samples, NSUInteger levels)
{
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:n height:n mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget | MTLTextureUsagePixelFormatView; d.mipmapLevelCount = levels;
    if (samples > 1) { d.textureType = MTLTextureType2DMultisample; d.sampleCount = samples; d.storageMode = MTLStorageModePrivate; }
    return [[dev newTextureWithDescriptor:d] autorelease];
}
static id<MTLFunction> fn(NSString *n) { return n ? [[lib newFunctionWithName:n] autorelease] : nil; }
static id<MTLRenderPipelineState> mkpipe(NSString *v, NSString *f, void (^more)(MTLRenderPipelineDescriptor *))
{
    MTLRenderPipelineDescriptor *d = [[[MTLRenderPipelineDescriptor alloc] init] autorelease]; NSError *e = nil;
    d.vertexFunction = fn(v); d.fragmentFunction = fn(f); d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; if (more) more(d);
    id p = [dev newRenderPipelineStateWithDescriptor:d error:&e]; if (!p) printf("     pipeline %s/%s: %s\n", v.UTF8String, f.UTF8String ?: "-", e.localizedDescription.UTF8String); return [p autorelease];
}
static MTLRenderPassDescriptor *pass(id<MTLTexture> t, MTLClearColor c)
{
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; p.colorAttachments[0].texture = t; p.colorAttachments[0].loadAction = MTLLoadActionClear;
    p.colorAttachments[0].storeAction = MTLStoreActionStore; p.colorAttachments[0].clearColor = c; return p;
}
static void end(id<MTLCommandBuffer> cb) { [cb commit]; [cb waitUntilCompleted]; if (cb.status != MTLCommandBufferStatusCompleted) bad("the command buffer ended with %s", cb.error.localizedDescription.UTF8String); }
static void is(id<MTLTexture> t, NSUInteger x, NSUInteger y, int r, int g, int b, const char *what)
{
    uint8_t c[4] = { 0 }; [t getBytes:c bytesPerRow:4 fromRegion:MTLRegionMake2D(x, y, 1, 1) mipmapLevel:0];
    if (abs(c[0] - r) > 3 || abs(c[1] - g) > 3 || abs(c[2] - b) > 3) bad("%s at %lu,%lu: %u %u %u, wanted %d %d %d", what, (unsigned long)x, (unsigned long)y, c[0], c[1], c[2], r, g, b);
}

static void t_raster(void)
{
    id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1); id p = mkpipe(@"vs", @"fc", nil); NEED(t && p);
    for (unsigned k = 0; k < 6; k++) {
        id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 0, 1, 1))];
        [e setRenderPipelineState:p]; [e setCullMode:(MTLCullMode)(k % 3)]; [e setFrontFacingWinding:(MTLWinding)(k / 3)]; [e setVertexBuffer:tri(0) offset:0 atIndex:0]; [e setVertexBuffer:uni(1, 1, 0) offset:0 atIndex:1];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; end(cb);
        const bool gone = k % 3 && (k % 3 == 1) == (k / 3 == 1); char n[40]; snprintf(n, sizeof n, "cull %u winding %u", k % 3, k / 3); is(t, 8, 8, gone ? 0 : 255, gone ? 0 : 255, gone ? 255 : 0, n);
    }
}
static void t_samples(void)
{
    for (NSUInteger s = 2; s <= 4; s *= 2) {
        if (![dev supportsTextureSampleCount:s]) { bad("%lu samples not supported", (unsigned long)s); continue; }
        id<MTLTexture> ms = tex(MTLPixelFormatRGBA8Unorm, 32, s, 1), t = tex(MTLPixelFormatRGBA8Unorm, 32, 1, 1); id p = mkpipe(@"vs", @"fc", ^(MTLRenderPipelineDescriptor *d) { d.sampleCount = s; }); NEED(ms && t && p);
        MTLRenderPassDescriptor *d = pass(ms, MTLClearColorMake(0, 0, 0, 1)); d.colorAttachments[0].resolveTexture = t; d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
        const float v[12] = { -1, -1, 0, 1, 1, -.9f, 0, 1, -1, 1, 0, 1 }; id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
        [e setRenderPipelineState:p]; [e setVertexBytes:v length:sizeof v atIndex:0]; [e setVertexBuffer:uni(1, 1, 1) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; end(cb);
        is(t, 3, 28, 255, 255, 255, "inside"); is(t, 28, 3, 0, 0, 0, "outside"); unsigned grey = 0; for (NSUInteger i = 0; i < 1024; i++) { uint8_t c[4]; [t getBytes:c bytesPerRow:4 fromRegion:MTLRegionMake2D(i % 32, i / 32, 1, 1) mipmapLevel:0]; grey += c[0] > 20 && c[0] < 235; }
        if (grey < 12) bad("%lu samples: only %u smoothed pixels", (unsigned long)s, grey);
    }
}
/* the same picture in many ways: which of them loses the smoothed target? */
static void t_samples_ways(void)
{
    for (unsigned k = 0; k < 64; k++) {
        const NSUInteger n = k & 1 ? 256 : 32; const bool small = k & 2, z = k & 4, cull = k & 8, keep = k & 16, twice = k & 32;
        id<MTLTexture> ms = tex(MTLPixelFormatRGBA8Unorm, n, 4, 1), t = tex(MTLPixelFormatRGBA8Unorm, n, 1, 1), zt = z ? tex(MTLPixelFormatDepth32Float, n, 4, 1) : nil; id p = mkpipe(@"vs", @"fc", ^(MTLRenderPipelineDescriptor *d) { d.sampleCount = 4; if (z) d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float; }); NEED(ms && t && p);
        const float v[12] = { -1, -1, 0, 1, 1, -.9f, 0, 1, -1, 1, 0, 1 }; id<MTLBuffer> vb = [[dev newBufferWithBytes:v length:sizeof v options:0] autorelease];
        for (unsigned f = 0; f < (twice ? 2 : 1); f++) {
            MTLRenderPassDescriptor *d = pass(ms, MTLClearColorMake(0, 0, 1, 1)); d.colorAttachments[0].resolveTexture = t; d.colorAttachments[0].storeAction = keep ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionMultisampleResolve; if (z) { d.depthAttachment.texture = zt; d.depthAttachment.loadAction = MTLLoadActionClear; d.depthAttachment.clearDepth = 1; }
            id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d]; [e setRenderPipelineState:p]; if (cull) { [e setCullMode:MTLCullModeBack]; [e setFrontFacingWinding:MTLWindingCounterClockwise]; }
            if (small) [e setVertexBytes:v length:sizeof v atIndex:0]; else [e setVertexBuffer:vb offset:0 atIndex:0]; [e setVertexBuffer:uni(1, 0, 0) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; end(cb);
        }
        uint8_t c[8]; [t getBytes:c bytesPerRow:4 fromRegion:MTLRegionMake2D(3, n - 4, 1, 1) mipmapLevel:0]; [t getBytes:c + 4 bytesPerRow:4 fromRegion:MTLRegionMake2D(n - 4, 3, 1, 1) mipmapLevel:0];
        const bool fine = c[0] == 255 && !c[2] && !c[4] && c[6] == 255; printf("     %3u %-5s %-5s %-4s %-4s %-5s: %3u %3u %3u | %3u %3u %3u %s\n", (unsigned)n, small ? "bytes" : "buf", z ? "depth" : "-", cull ? "cull" : "-", keep ? "keep" : "-", twice ? "twice" : "once", c[0], c[1], c[2], c[4], c[5], c[6], fine ? "" : "WRONG"); if (!fine) failed++;
    }
}
/* constant buffers past the sixteenth, in a target large enough to be drawn in tiles (the vertex shader runs twice then) */
static void t_slots(void)
{
    for (unsigned k = 0; k < 8; k++) {
        const NSUInteger n = k & 1 ? 1024 : 32, s = k & 2 ? 4 : 1; const bool z = k & 4; id<MTLTexture> ms = s > 1 ? tex(MTLPixelFormatRGBA8Unorm, n, s, 1) : nil, t = tex(MTLPixelFormatRGBA8Unorm, n, 1, 1), zt = z ? tex(MTLPixelFormatDepth32Float, n, s, 1) : nil;
        id p = mkpipe(@"vh", @"fh", ^(MTLRenderPipelineDescriptor *d) { d.sampleCount = s; if (z) d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float; }); NEED(t && p);
        MTLRenderPassDescriptor *d = pass(ms ?: t, MTLClearColorMake(0, 0, 0, 1)); if (ms) { d.colorAttachments[0].resolveTexture = t; d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve; } if (z) { d.depthAttachment.texture = zt; d.depthAttachment.loadAction = MTLLoadActionClear; d.depthAttachment.clearDepth = 1; }
        const float h[8] = { 1, 1, 1, 1, 1, 1, .5f, 1 }, g[8] = { 1, -1, 1, 1, 0, 0, 0, 0 }; id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d]; [e setRenderPipelineState:p];
        [e setVertexBuffer:tri(.5f) offset:0 atIndex:0]; [e setVertexBytes:h length:sizeof h atIndex:17]; [e setVertexBuffer:uni(1, 0, .5f) offset:0 atIndex:19]; [e setVertexBytes:h length:sizeof h atIndex:30]; [e setFragmentBytes:g length:sizeof g atIndex:17]; [e setFragmentBuffer:uni(1, 1, 1) offset:0 atIndex:18];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; end(cb); char w[60]; snprintf(w, sizeof w, "%u pixels, %u samples%s", (unsigned)n, (unsigned)s, z ? ", depth" : ""); is(t, 2, 2, 215, 32, 101, w); is(t, n - 3, n - 3, 215, 32, 101, w);
    }
}
/* What WebKit's WebGL shaders have and Apple's own do not: outputs in front of the position, a sample mask and a depth that a function constant
 * switches off (never written, so undefined), a fragment shader that reads the point position and nothing else. Small pictures and ones drawn in tiles. */
static void t_webgl(void)
{
    static NSString *const text = @"#include <metal_stdlib>\nusing namespace metal; constant bool off [[function_constant(0)]]; constant bool on [[function_constant(1)]]; constant bool both = on && off;\n"
        "struct O { float3 c; float2 d; float4 p [[position]]; }; struct P { float4 p [[position]]; float s [[point_size]]; };\n"
        "struct F { uint m [[sample_mask, function_constant(off)]]; float4 c [[color(0)]]; float z [[depth(any), function_constant(both)]]; }; struct G { float4 c [[color(0)]]; uint m [[sample_mask, function_constant(on)]]; };\n"
        "vertex O v(uint i [[vertex_id]]) { O o; o.p = float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, .5, 1); o.c = float3(.2, .4, .6); o.d = .5; return o; }\n"
        "fragment F f(O i [[stage_in]], constant uint &m [[buffer(17)]]) { F o; o.c = float4(i.c, i.d.x * 2); if (off) o.m = m; if (both) o.z = float(m); return o; }\n"
        "fragment G g(O i [[stage_in]], constant uint &m [[buffer(17)]]) { G o; o.c = float4(i.c, 1); if (on) o.m = m; return o; }\n"
        "vertex P pv() { P o; o.p = float4(0, 0, 0, 1); o.s = 20; return o; } fragment float4 pf(float2 c [[point_coord]]) { return float4(c, 0, 1); }\n";
    NSError *e = nil; id<MTLLibrary> l = [[dev newLibraryWithSource:text options:nil error:&e] autorelease]; if (!l) { bad("%s", e.localizedDescription.UTF8String); return; }
    MTLFunctionConstantValues *k = [[[MTLFunctionConstantValues alloc] init] autorelease]; const bool val[2] = { false, true }; [k setConstantValues:val type:MTLDataTypeBool withRange:NSMakeRange(0, 2)];
    static NSString *const names[3][2] = { { @"v", @"f" }, { @"v", @"g" }, { @"pv", @"pf" } }; static const char *const what[3] = { "outputs switched off", "sample mask switched on", "point position alone" };
    for (unsigned m = 0; m < 24; m++) @autoreleasepool {   /* the pictures go before the next ones come: a program has room for some 200 MB */
        const unsigned kind = m / 8, n = m & 1 ? 1024 : 64, s = m & 2 ? 4 : 1; const bool z = m & 4; if (kind == 1 && s == 1) continue; char w[90]; snprintf(w, sizeof w, "%s, %u pixels, %u samples%s", what[kind], n, s, z ? ", depth" : "");
        id<MTLFunction> vf = [[l newFunctionWithName:names[kind][0] constantValues:k error:&e] autorelease], ff = [[l newFunctionWithName:names[kind][1] constantValues:k error:&e] autorelease]; if (!vf || !ff) { bad("%s", e.localizedDescription.UTF8String); return; }
        id<MTLTexture> ms = s > 1 ? tex(MTLPixelFormatRGBA8Unorm, n, s, 1) : nil, t = tex(MTLPixelFormatRGBA8Unorm, n, 1, 1), zt = z ? tex(MTLPixelFormatDepth32Float, n, s, 1) : nil; NEED(t);
        MTLRenderPipelineDescriptor *pd = [[[MTLRenderPipelineDescriptor alloc] init] autorelease]; pd.vertexFunction = vf; pd.fragmentFunction = ff; pd.sampleCount = s; pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; if (z) pd.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float; if (kind == 2) pd.inputPrimitiveTopology = MTLPrimitiveTopologyClassPoint;
        id<MTLRenderPipelineState> p = [[dev newRenderPipelineStateWithDescriptor:pd error:&e] autorelease]; if (!p) { bad("%s: %s", w, e.localizedDescription.UTF8String); return; }
        MTLRenderPassDescriptor *d = pass(ms ?: t, MTLClearColorMake(0, 0, 0, 1)); if (ms) { d.colorAttachments[0].resolveTexture = t; d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve; } if (z) { d.depthAttachment.texture = zt; d.depthAttachment.loadAction = MTLLoadActionClear; d.depthAttachment.clearDepth = 1; }
        const uint32_t mask[4] = { kind == 1 ? 3 : 0 }; id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> c = [cb renderCommandEncoderWithDescriptor:d]; [c setRenderPipelineState:p]; [c setFragmentBytes:mask length:sizeof mask atIndex:17];
        if (z) { MTLDepthStencilDescriptor *dd = [[[MTLDepthStencilDescriptor alloc] init] autorelease]; dd.depthCompareFunction = MTLCompareFunctionLess; dd.depthWriteEnabled = YES; [c setDepthStencilState:[[dev newDepthStencilStateWithDescriptor:dd] autorelease]]; }
        [c drawPrimitives:kind == 2 ? MTLPrimitiveTypePoint : MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:kind == 2 ? 1 : 3]; [c endEncoding]; end(cb);
        if (kind == 2) { is(t, n / 2 - 8, n / 2 + 7, 32, 223, 0, w); is(t, n / 2 + 5, n / 2 - 5, 198, 70, 0, w); is(t, n / 2 + 14, n / 2, 0, 0, 0, w); }
        else for (unsigned a = 0; a < 3; a++) is(t, a * (n - 1) / 2, n - 1 - a * (n - 1) / 2, kind ? 26 : 51, kind ? 51 : 102, kind ? 77 : 153, w);
    }
}
/* Shader text from the file in MTLTEST_TEXT (functions v and f), drawn the way WebGL draws: attribute 0 = float3 in buffer 0, its own numbers
 * at 17, the page's at 19, all function constants false. MTLTEST_17 and MTLTEST_19 are numbers in hexadecimal, words or floats as they are. */
static NSData *words(const char *name) { NSMutableData *d = [NSMutableData dataWithLength:256]; const char *s = getenv(name); uint32_t *w = d.mutableBytes; for (unsigned i = 0; s && *s && i < 64; i++) { char *e; w[i] = (uint32_t)strtoul(s, &e, 16); if (e == s) break; s = e + strspn(e, " ,"); } return d; }
static void t_text(void)
{
    if (!getenv("MTLTEST_TEXT")) return; NSError *e = nil; NSString *s = [NSString stringWithContentsOfFile:@(getenv("MTLTEST_TEXT")) encoding:NSUTF8StringEncoding error:&e]; id<MTLLibrary> l = s ? [[dev newLibraryWithSource:s options:nil error:&e] autorelease] : nil; if (!l) { bad("%s", e.localizedDescription.UTF8String); return; }
    MTLFunctionConstantValues *k = [[[MTLFunctionConstantValues alloc] init] autorelease]; bool no[16] = { 0 }; [k setConstantValues:no type:MTLDataTypeBool withRange:NSMakeRange(0, 16)]; id<MTLFunction> vf = [[l newFunctionWithName:@"v" constantValues:k error:&e] autorelease], ff = vf ? [[l newFunctionWithName:@"f" constantValues:k error:&e] autorelease] : nil; if (!vf || !ff) { bad("%s", e.localizedDescription.UTF8String); return; }
    const char *pts = getenv("MTLTEST_POINT"); const float zero[3] = { 0, 0, 0 }, full[9] = { -1, -1, 0, 3, -1, 0, -1, 3, 0 }; NSData *a = words("MTLTEST_17"), *b = words("MTLTEST_19"), *fa = getenv("MTLTEST_F17") ? words("MTLTEST_F17") : a;
    for (unsigned m = 0; m < 8; m++) {
        const NSUInteger n = m & 1 ? 1024 : 64, sc = m & 2 ? 4 : 1; const bool z = m & 4; id<MTLTexture> ms = sc > 1 ? tex(MTLPixelFormatRGBA8Unorm, n, sc, 1) : nil, t = tex(MTLPixelFormatRGBA8Unorm, n, 1, 1), zt = z ? tex(MTLPixelFormatDepth32Float, n, sc, 1) : nil;
        MTLRenderPipelineDescriptor *pd = [[[MTLRenderPipelineDescriptor alloc] init] autorelease]; pd.vertexFunction = vf; pd.fragmentFunction = ff; pd.sampleCount = sc; pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; if (z) pd.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float; if (pts) pd.inputPrimitiveTopology = MTLPrimitiveTopologyClassPoint;
        if (vf.vertexAttributes.count) { MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor]; vd.attributes[0].format = MTLVertexFormatFloat3; vd.layouts[0].stride = 12; pd.vertexDescriptor = vd; } id<MTLRenderPipelineState> p = [[dev newRenderPipelineStateWithDescriptor:pd error:&e] autorelease]; if (!p) { bad("%s", e.localizedDescription.UTF8String); return; }
        MTLRenderPassDescriptor *d = pass(ms ?: t, MTLClearColorMake(0, 0, 0, 1)); if (ms) { d.colorAttachments[0].resolveTexture = t; d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve; } if (z) { d.depthAttachment.texture = zt; d.depthAttachment.loadAction = MTLLoadActionClear; d.depthAttachment.clearDepth = 1; }
        id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> c = [cb renderCommandEncoderWithDescriptor:d]; [c setRenderPipelineState:p]; [c setVertexBytes:pts ? zero : full length:pts ? 12 : 36 atIndex:0]; [c setVertexBytes:a.bytes length:256 atIndex:17]; [c setVertexBytes:b.bytes length:256 atIndex:19]; [c setFragmentBytes:fa.bytes length:256 atIndex:17]; [c setFragmentBytes:b.bytes length:256 atIndex:19];
        [c drawPrimitives:pts ? MTLPrimitiveTypePoint : MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:pts ? 1 : 3]; [c endEncoding]; end(cb); const int at[4][2] = { { 0, 0 }, { -8, -8 }, { 8, 8 }, { 20, -20 } }; printf("     %4u pixels, %u samples, %s:", (unsigned)n, (unsigned)sc, z ? "depth" : "    -");
        for (unsigned i = 0; i < 4; i++) { uint8_t q[4]; [t getBytes:q bytesPerRow:4 fromRegion:MTLRegionMake2D(n / 2 + at[i][0], n / 2 + at[i][1], 1, 1) mipmapLevel:0]; printf("  %3u %3u %3u %3u", q[0], q[1], q[2], q[3]); } printf("\n");
    }
}
static void t_vertex_texture(void)
{
    id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1), s = tex(MTLPixelFormatRGBA8Unorm, 1, 1, 1); id p = mkpipe(@"vt", @"fc", nil); const uint8_t c[4] = { 30, 220, 90, 255 }; NEED(t && s && p); [s replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:c bytesPerRow:4];
    id<MTLSamplerState> sm = [[dev newSamplerStateWithDescriptor:[[[MTLSamplerDescriptor alloc] init] autorelease]] autorelease]; id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 0, 0, 1))];
    [e setRenderPipelineState:p]; [e setVertexBuffer:tri(0) offset:0 atIndex:0]; [e setVertexTexture:s atIndex:0]; [e setVertexSamplerState:sm atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; end(cb); is(t, 8, 8, 30, 220, 90, "vertex texture");
}
/* what a pass clears, keeps and drops: two colours with clears of their own and depth, several sizes, 1 and 4 samples */
static void t_clears(void)
{
    MTLDepthStencilDescriptor *dd = [[[MTLDepthStencilDescriptor alloc] init] autorelease]; dd.depthCompareFunction = MTLCompareFunctionLess; dd.depthWriteEnabled = YES; id<MTLDepthStencilState> ds = [[dev newDepthStencilStateWithDescriptor:dd] autorelease];
    for (unsigned m = 0; m < 24; m++) @autoreleasepool {
        const NSUInteger n = m & 1 ? 1024 : 48, s = m & 2 ? 4 : 1; const bool drop = m & 4; const MTLPixelFormat zf = m / 8 == 0 ? MTLPixelFormatDepth32Float : m / 8 == 1 ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatInvalid; char w[120];
        id<MTLTexture> t[2] = { tex(MTLPixelFormatRGBA8Unorm, n, 1, 1), tex(MTLPixelFormatRGBA8Unorm_sRGB, n, 1, 1) }, c[2] = { t[0], t[1] }, z = zf ? tex(zf, n, s, 1) : nil; if (s > 1) for (unsigned i = 0; i < 2; i++) c[i] = tex(t[i].pixelFormat, n, s, 1); NEED(t[0] && t[1] && c[0] && c[1] && (z || !zf));
        id p = mkpipe(@"vs", @"f2", ^(MTLRenderPipelineDescriptor *d) { d.sampleCount = s; d.colorAttachments[1].pixelFormat = MTLPixelFormatRGBA8Unorm_sRGB; d.depthAttachmentPixelFormat = zf; if (zf == MTLPixelFormatDepth32Float_Stencil8) d.stencilAttachmentPixelFormat = zf; }); NEED(p);
        for (unsigned round = 0; round < 3; round++) {   /* 0: clears and a left half in front of the depth; 1: the same targets again, loaded, right half; 2: only cleared */
            MTLRenderPassDescriptor *d = pass(c[0], MTLClearColorMake(.2, .4, .6, 1)); d.colorAttachments[1].texture = c[1]; d.colorAttachments[1].clearColor = MTLClearColorMake(1, 0, .2140411, 1);
            for (unsigned i = 0; i < 2; i++) { d.colorAttachments[i].loadAction = round == 1 ? MTLLoadActionLoad : MTLLoadActionClear; d.colorAttachments[i].storeAction = MTLStoreActionStore; if (s > 1) { d.colorAttachments[i].resolveTexture = t[i]; d.colorAttachments[i].storeAction = MTLStoreActionStoreAndMultisampleResolve; } }
            if (z) { const MTLStoreAction st = drop ? MTLStoreActionDontCare : MTLStoreActionStore; const MTLLoadAction la = round == 1 && !drop ? MTLLoadActionLoad : MTLLoadActionClear; d.depthAttachment.texture = z; d.depthAttachment.clearDepth = .5; d.depthAttachment.loadAction = la; d.depthAttachment.storeAction = st; if (zf == MTLPixelFormatDepth32Float_Stencil8) { d.stencilAttachment.texture = z; d.stencilAttachment.loadAction = la; d.stencilAttachment.storeAction = st; } }
            id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
            if (round < 2) { [e setRenderPipelineState:p]; if (z) [e setDepthStencilState:ds]; [e setScissorRect:(MTLScissorRect){ round * n / 2, 0, n / 2, n }];
                [e setVertexBuffer:tri(.25f) offset:0 atIndex:0]; [e setVertexBuffer:uni(1, 0, 0) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                if (z) { [e setScissorRect:(MTLScissorRect){ 0, 0, n, n }]; [e setVertexBuffer:tri(.75f) offset:0 atIndex:0]; [e setVertexBuffer:uni(0, 0, 0) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; } }   /* behind the .5 the depth was cleared to: not to be seen */
            [e endEncoding]; end(cb);
            for (unsigned half = 0; half < 2; half++) for (unsigned y = 0; y < 2; y++) { const bool drawn = round < 2 && half <= round; const NSUInteger x = half ? n - 5 : 4, yy = y ? n - 5 : 4; snprintf(w, sizeof w, "%lu pixels, %lu samples, depth format %lu%s, round %u, %s", (unsigned long)n, (unsigned long)s, (unsigned long)zf, drop ? " dropped" : "", round, drawn ? "drawn" : "cleared");
                is(t[0], x, yy, drawn ? 255 : 51, drawn ? 0 : 102, drawn ? 0 : 153, w); is(t[1], x, yy, drawn ? 0 : 255, drawn ? 255 : 0, drawn ? 255 : 127, w); }
        }
    }
}
/* a shader that reads the target below it, as Core Animation draws the shadow of an icon's name: over a background drawn just before, in a target
 * that still holds the last picture, once from the first target and once from the second. Every pixel of every box is looked at. */
static void t_behind(void)
{
    enum { W = 1024, H = 2048, BW = 200, BH = 120, ROUNDS = 40 }; id<MTLTexture> t[2]; for (unsigned i = 0; i < 2; i++) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:W height:H mipmapped:NO]; d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; t[i] = [[dev newTextureWithDescriptor:d] autorelease]; NEED(t[i]); }
    void (^two)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *d) { d.colorAttachments[1].pixelFormat = MTLPixelFormatRGBA8Unorm; }; id plain = mkpipe(@"vs", @"fc", two), under = mkpipe(@"vs", @"fu", two), both = mkpipe(@"vs", @"f2", two), copy = mkpipe(@"vs", @"fw", two); NEED(plain && under && both && copy);
    uint8_t *px = malloc(BW * BH * 4); unsigned boxes = 0, wrong = 0, pixels = 0; int first[7] = { 0 }; double spent = 0;
    for (unsigned r = 0; r < ROUNDS; r++) @autoreleasepool {
        const float g = (r * 7 % 16) / 15.f, h = (r * 11 % 16) / 15.f; MTLRenderPassDescriptor *d = pass(t[0], MTLClearColorMake(0, 0, 0, 0)); d.colorAttachments[1].texture = t[1]; d.colorAttachments[1].storeAction = MTLStoreActionStore; d.colorAttachments[1].loadAction = d.colorAttachments[0].loadAction = r ? MTLLoadActionLoad : MTLLoadActionClear;
        id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d]; id<MTLBuffer> all = tri(0), ground = uni(g, h, 1 - g), shade = uni(0, 0, 0); [e setVertexBuffer:all offset:0 atIndex:0];
        [e setRenderPipelineState:plain]; [e setVertexBuffer:ground offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        for (unsigned y = 0; y < 14; y++) for (unsigned x = 0; x < 4; x++) { const bool second = (x + y) & 1; const MTLScissorRect box = { 20 + x * 250, 10 + y * 145, BW, BH };
            if (second) { [e setScissorRect:box]; [e setRenderPipelineState:both]; [e setVertexBuffer:shade offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e setRenderPipelineState:copy]; }   /* black and white, then the second is laid over the first */
            else { [e setScissorRect:(MTLScissorRect){ box.x + 210, box.y, 30, 30 }]; [e setRenderPipelineState:plain]; [e setVertexBuffer:shade offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e setScissorRect:box]; [e setRenderPipelineState:under]; }   /* an icon beside it, then the shadow */
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; }
        [e endEncoding]; const double t0 = now(); end(cb); spent += now() - t0;
        for (unsigned y = 0; y < 14; y++) for (unsigned x = 0; x < 4; x++) { const bool second = (x + y) & 1; const int want[3] = { second ? 255 : (int)lroundf(g * 127.5f), second ? 255 : (int)lroundf(h * 127.5f), second ? 255 : (int)lroundf((1 - g) * 127.5f) }; unsigned off = 0; [t[0] getBytes:px bytesPerRow:BW * 4 fromRegion:MTLRegionMake2D(20 + x * 250, 10 + y * 145, BW, BH) mipmapLevel:0];
            for (unsigned i = 0; i < BW * BH; i++) for (unsigned c = 0; c < 3; c++) if (abs(px[i * 4 + c] - want[c]) > 3) { if (!wrong && !off) { first[0] = (int)r; first[1] = (int)(y * 4 + x); for (unsigned k = 0; k < 3; k++) first[2 + k] = px[i * 4 + k]; first[5] = want[0]; first[6] = want[1]; } off++; break; }
            boxes++; pixels += off; wrong += off != 0; }
    }
    free(px); printf("     %u boxes, %u wrong, %u pixels; %.2f ms a picture\n", boxes, wrong, pixels, spent / ROUNDS * 1000);
    if (wrong) bad("%u of %u boxes read an old background (first: picture %d, box %d: %d %d %d, wanted %d %d ..)", wrong, boxes, first[0], first[1], first[2], first[3], first[4], first[5], first[6]);
}
/* A slow draw that reads the target is still running when the target is painted over and read again: the second read has to see the new paint, not what the
 * slow one has just fetched. LATE=rounds. */
static void t_late(void)
{
    enum { W = 1125, H = 2436 }; const unsigned rounds = getenv("LATE") ? (unsigned)atoi(getenv("LATE")) : 24; NSError *e = nil;
    NSString *text = @"#include <metal_stdlib>\nusing namespace metal;\nvertex float4 v(uint i [[vertex_id]]) { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }\n"
        "struct two { float4 a [[color(0)]]; float4 b [[color(1)]]; };\nfragment float4 paint(constant float4 &c [[buffer(0)]]) { return c; }\n"
        "fragment two slow(float4 at [[position]], float4 old [[color(0)]], constant int &n [[buffer(0)]]) { float x = at.x * 0.01; for (int i = 0; i < n; i++) x = sin(x + at.y) * 1.01; two o; o.a = old; o.b = float4(old.rgb, x > 9 ? 0 : 1); return o; }\n"
        "fragment float4 again(float4 old [[color(0)]]) { return float4(1 - old.rgb, 1); }\n";
    id<MTLLibrary> l = [[dev newLibraryWithSource:text options:nil error:&e] autorelease]; if (!l) { bad("%s", e.localizedDescription.UTF8String); return; }
    id<MTLRenderPipelineState> pipe[3]; static NSString *const names[3] = { @"paint", @"slow", @"again" };
    for (unsigned i = 0; i < 3; i++) {
        MTLRenderPipelineDescriptor *d = [[[MTLRenderPipelineDescriptor alloc] init] autorelease]; d.vertexFunction = [[l newFunctionWithName:@"v"] autorelease]; d.fragmentFunction = [[l newFunctionWithName:names[i]] autorelease];
        d.colorAttachments[0].pixelFormat = d.colorAttachments[1].pixelFormat = MTLPixelFormatBGRA8Unorm; d.colorAttachments[0].writeMask = i == 1 ? MTLColorWriteMaskNone : MTLColorWriteMaskAll; d.colorAttachments[1].writeMask = i == 1 ? MTLColorWriteMaskAll : MTLColorWriteMaskNone;
        pipe[i] = [[dev newRenderPipelineStateWithDescriptor:d error:&e] autorelease]; if (!pipe[i]) { bad("%s: %s", names[i].UTF8String, e.localizedDescription.UTF8String); return; }
    }
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> t[2] = { [[dev newTextureWithDescriptor:d] autorelease], [[dev newTextureWithDescriptor:d] autorelease] }; NEED(t[0] && t[1]); uint8_t *px = malloc(W * H * 4); unsigned wrong = 0, pictures = 0, at = 0;
    for (unsigned r = 0; r < rounds; r++) @autoreleasepool {
        const float first[4] = { (r % 5) / 5.f, 1, (r % 3) / 3.f, 1 }, then[4] = { 1, (r % 4) / 4.f, (r % 7) / 7.f, 1 }; const int n = 4 + (int)(r % 4) * 20;
        MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; for (unsigned i = 0; i < 2; i++) { p.colorAttachments[i].texture = t[i]; p.colorAttachments[i].loadAction = MTLLoadActionClear; p.colorAttachments[i].storeAction = MTLStoreActionStore; }
        id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> c = [cb renderCommandEncoderWithDescriptor:p];
        for (unsigned k = 0; k < 4; k++) { [c setRenderPipelineState:pipe[k == 1 ? 1 : k == 3 ? 2 : 0]]; [c setFragmentBytes:k == 1 ? (const void *)&n : k ? then : first length:k == 1 ? sizeof n : sizeof first atIndex:0]; [c drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; }
        [c endEncoding]; [cb commit]; [cb waitUntilCompleted]; [t[0] getBytes:px bytesPerRow:W * 4 fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0]; unsigned off = 0;
        for (unsigned i = 0; i < W * H; i++) for (unsigned k = 0; k < 3; k++) if (abs(px[i * 4 + 2 - k] - (int)lroundf((1 - then[k]) * 255)) > 2) { if (!off++ && !pictures) at = i; break; }
        wrong += off; pictures += off != 0;
    }
    free(px); if (wrong) bad("%u of %u pictures read what was there before the last paint, %u pixels, the first at %u,%u", pictures, rounds, wrong, at % W, at / W);
}
/* The rounded corners of widgets, the way Core Animation draws them on the screen's own (linear) buffer: keep the four corners in a second target, draw
 * the widget as a full rectangle, lay the kept corners back over it outside the curve. Three pictures are on the way at once, each after a chain of
 * small passes. CORNERS=seconds, CORNERS_WAIT=1: one picture at a time, CORNERS_OWN=1: ordinary images instead of surfaces. */
struct corner { float x, y, u, v; };
static void t_corners(void)
{
    enum { W = 1125, H = 2436, FRAMES = 3, COLS = 2, ROWS = 6, WW = 480, WH = 340, R = 60, CHAIN = 6 };
    const double secs = getenv("CORNERS") ? atof(getenv("CORNERS")) : 2;
    const bool wait = getenv("CORNERS_WAIT") != NULL, own = getenv("CORNERS_OWN") != NULL;
    IOSurfaceRef s[FRAMES]; id<MTLTexture> t[FRAMES], keep, small[CHAIN];
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    for (unsigned i = 0; i < FRAMES; i++) {
        s[i] = IOSurfaceCreate((CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H), (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfaceBytesPerRow: @(1136 * 4), (id)kIOSurfacePixelFormat: @(0x42475241u) }); NEED(s[i]);
        t[i] = own ? [[dev newTextureWithDescriptor:d] autorelease] : [[dev newTextureWithDescriptor:d iosurface:s[i] plane:0] autorelease]; NEED(t[i]);
    }
    keep = [[dev newTextureWithDescriptor:d] autorelease]; NEED(keep);
    static const unsigned size[CHAIN][2] = { { 284, 611 }, { 144, 308 }, { 64, 128 }, { 64, 64 }, { 64, 64 }, { 119, 119 } };
    for (unsigned i = 0; i < CHAIN; i++) { d.width = size[i][0]; d.height = size[i][1]; small[i] = [[dev newTextureWithDescriptor:d] autorelease]; NEED(small[i]); }
    void (^two)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { p.colorAttachments[0].pixelFormat = p.colorAttachments[1].pixelFormat = MTLPixelFormatBGRA8Unorm; p.colorAttachments[1].writeMask = MTLColorWriteMaskNone; };
    void (^one)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm; };
    void (^blend)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { two(p); p.colorAttachments[0].blendingEnabled = YES; p.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne; p.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha; };
    void (^second)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { two(p); p.colorAttachments[0].writeMask = MTLColorWriteMaskNone; p.colorAttachments[1].writeMask = MTLColorWriteMaskAll; };
    id plain = mkpipe(@"vs", @"fc", two), image = mkpipe(@"vs", @"ft", blend), save = mkpipe(@"vc", @"fsave", second), restore = mkpipe(@"vc", @"frest", two), plain1 = mkpipe(@"vs", @"fc", one), image1 = mkpipe(@"vs", @"ft", one);
    NEED(plain && image && save && restore && plain1 && image1);
    id<MTLSamplerState> smooth = [[dev newSamplerStateWithDescriptor:[[[MTLSamplerDescriptor alloc] init] autorelease]] autorelease];
    static struct corner v[COLS * ROWS][24]; unsigned at[COLS * ROWS][2];
    for (unsigned n = 0; n < COLS * ROWS; n++) {
        const unsigned x0 = at[n][0] = 40 + n % COLS * 540, y0 = at[n][1] = 50 + n / COLS * 390;
        for (unsigned c = 0; c < 4; c++) for (unsigned k = 0; k < 6; k++) {   /* the outer triangle, then the inner one */
            static const uint8_t in[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
            const float x = c & 1 ? x0 + WW - in[k][0] * R : x0 + in[k][0] * R, y = c & 2 ? y0 + WH - in[k][1] * R : y0 + in[k][1] * R;
            v[n][c * 6 + k] = (struct corner){ x * 2 / W - 1, 1 - y * 2 / H, 1 - in[k][0], 1 - in[k][1] };
        }
    }
    id<MTLBuffer> corners = [[dev newBufferWithBytes:v length:sizeof v options:0] autorelease], all = tri(0);
    id<MTLCommandBuffer> cb[FRAMES] = { nil }; uint8_t ground[FRAMES][3], card[FRAMES][3];
    static const uint8_t look[4][2] = { { 2, 2 }, { 9, 9 }, { 27, 27 }, { R - 4, R - 4 } };   /* outside the curve twice, inside in the outer triangle, in the inner one */
    unsigned frames = 0, wrong[4] = { 0 }, zero = 0, swapped = 0, pictures = 0, told = 0; const double t0 = now();
    for (unsigned f = 0; f < FRAMES || now() - t0 < secs; f++) @autoreleasepool {
        const unsigned q = f % FRAMES;
        if (cb[q]) {
            [cb[q] waitUntilCompleted]; if (cb[q].status != MTLCommandBufferStatusCompleted) bad("picture %u ended with %s", f - FRAMES, cb[q].error.localizedDescription.UTF8String); [cb[q] release]; cb[q] = nil; frames++;
            IOSurfaceLock(s[q], kIOSurfaceLockReadOnly, NULL); const uint8_t *px = IOSurfaceGetBaseAddress(s[q]); bool any = false;
            for (unsigned n = 0; n < COLS * ROWS; n++) for (unsigned c = 0; c < 4; c++) for (unsigned k = 0; k < 4; k++) {
                const unsigned x = c & 1 ? at[n][0] + WW - 1 - look[k][0] : at[n][0] + look[k][0], y = c & 2 ? at[n][1] + WH - 1 - look[k][1] : at[n][1] + look[k][1]; uint8_t g[4];
                if (own) [t[q] getBytes:g bytesPerRow:4 fromRegion:MTLRegionMake2D(x, y, 1, 1) mipmapLevel:0]; else memcpy(g, px + y * 1136 * 4 + x * 4, 4);
                const uint8_t *want = k < 2 ? ground[q] : card[q], *other = k < 2 ? card[q] : ground[q]; bool w = false, o = false;
                for (unsigned i = 0; i < 3; i++) { w |= abs(g[2 - i] - want[i]) > 3; o |= abs(g[2 - i] - other[i]) > 3; }
                if (!w) continue;
                wrong[k]++; any = true; if (!g[0] && !g[1] && !g[2]) zero++; else if (!o) swapped++;
                if (told++ < 12) printf("     picture %u, widget %u, corner %u, place %u: %u %u %u %u, wanted %u %u %u\n", f - FRAMES, n, c, k, g[2], g[1], g[0], g[3], want[0], want[1], want[2]);
            }
            pictures += any; IOSurfaceUnlock(s[q], kIOSurfaceLockReadOnly, NULL);
        }
        if (now() - t0 >= secs && f >= FRAMES) continue;
        const uint8_t gr[3] = { 30 + f * 37 % 200, 30 + f * 59 % 200, 90 }, ca[3] = { 230, 30 + f * 23 % 200, 30 + f * 91 % 200 }; memcpy(ground[q], gr, 3); memcpy(card[q], ca, 3);
        id<MTLBuffer> ug = uni(gr[0] / 255.f, gr[1] / 255.f, gr[2] / 255.f), uc = uni(ca[0] / 255.f, ca[1] / 255.f, ca[2] / 255.f), white = uni(1, 1, 1);
        id<MTLCommandBuffer> b = cb[q] = [[queue commandBuffer] retain];
        for (unsigned i = 0; i < CHAIN; i++) {
            MTLRenderPassDescriptor *r = pass(small[i], MTLClearColorMake(0, 0, 0, 0)); r.colorAttachments[0].loadAction = MTLLoadActionDontCare; id<MTLRenderCommandEncoder> e = [b renderCommandEncoderWithDescriptor:r];
            [e setRenderPipelineState:i ? image1 : plain1]; [e setVertexBuffer:all offset:0 atIndex:0]; [e setVertexBuffer:i ? white : ug offset:0 atIndex:1]; if (i) { [e setFragmentTexture:small[i - 1] atIndex:0]; [e setFragmentSamplerState:smooth atIndex:0]; }
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding];
        }
        MTLRenderPassDescriptor *r = pass(t[q], MTLClearColorMake(0, 0, 0, 0)); r.colorAttachments[0].loadAction = MTLLoadActionLoad;
        r.colorAttachments[1].texture = keep; r.colorAttachments[1].loadAction = MTLLoadActionDontCare; r.colorAttachments[1].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> e = [b renderCommandEncoderWithDescriptor:r]; const MTLScissorRect whole = { 0, 0, W, H };
        [e setRenderPipelineState:plain]; [e setVertexBuffer:all offset:0 atIndex:0]; [e setVertexBuffer:ug offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [e setFragmentSamplerState:smooth atIndex:0];
        for (unsigned n = 0; n < COLS * ROWS; n++) {
            [e setRenderPipelineState:save]; [e setVertexBuffer:corners offset:n * sizeof v[0] atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:24];
            [e setVertexBuffer:all offset:0 atIndex:0]; [e setScissorRect:(MTLScissorRect){ at[n][0], at[n][1], WW, WH }]; [e setRenderPipelineState:plain]; [e setVertexBuffer:uc offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            for (unsigned k = 0; k < n % 5; k++) {   /* what is on the widget */
                [e setScissorRect:(MTLScissorRect){ at[n][0] + 80 + k * 70, at[n][1] + 100, 60, 100 }]; [e setRenderPipelineState:k & 1 ? plain : image]; [e setVertexBuffer:white offset:0 atIndex:1]; [e setFragmentTexture:small[(n + k) % CHAIN] atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            }
            [e setScissorRect:whole]; [e setRenderPipelineState:restore]; [e setVertexBuffer:corners offset:n * sizeof v[0] atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:24]; [e setVertexBuffer:all offset:0 atIndex:0];
        }
        [e endEncoding]; [b commit]; if (wait) [b waitUntilCompleted];
    }
    for (unsigned i = 0; i < FRAMES; i++) { if (cb[i]) { [cb[i] waitUntilCompleted]; [cb[i] release]; } CFRelease(s[i]); }
    const unsigned sum = wrong[0] + wrong[1] + wrong[2] + wrong[3];
    printf("     %u pictures in %.0f s, %u wrong; %u places: outside %u %u, inside %u, inner triangle %u; %u black, %u the other colour\n", frames, now() - t0, pictures, sum, wrong[0], wrong[1], wrong[2], wrong[3], zero, swapped);
    if (sum) bad("%u of %u pictures have a wrong corner", pictures, frames);
}
/* Layers that hide each other, as CoreAnimation draws them: the driver leaves out what an opaque rectangle covers later. Every scene is drawn
 * twice, the second time with a vertex program whose rectangles the driver does not know; both have to be the same to the byte.
 * HIDDEN=scenes. Then how long 24 layers of the whole screen take. */
static void t_hidden(void)
{
    enum { W = 300, H = 260, DRAWS = 60, BW = 1125, BH = 2436 }; const unsigned scenes = getenv("HIDDEN") ? atoi(getenv("HIDDEN")) : 150;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> t[2][2]; for (unsigned i = 0; i < 4; i++) { t[i / 2][i % 2] = [[dev newTextureWithDescriptor:d] autorelease]; NEED(t[i / 2][i % 2]); }
    MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor]; vd.attributes[0].format = MTLVertexFormatFloat4; vd.attributes[0].bufferIndex = 1; vd.layouts[1].stride = 48;
    id p[2][7]; for (unsigned k = 0; k < 14; k++) {   /* opaque; blended; writes both; one channel less; with holes; reads what is there; counts its pixels in a buffer */
        const unsigned w = k % 7; p[k / 7][w] = mkpipe(k / 7 ? @"fixed_vert_unknown" : @"fixed_vert_lph_spc", w == 2 ? @"flat2" : w == 4 ? @"flatholes" : w == 5 ? @"flatread" : w == 6 ? @"flatcount" : @"flat1", ^(MTLRenderPipelineDescriptor *q) {
            q.vertexDescriptor = vd; q.colorAttachments[0].pixelFormat = q.colorAttachments[1].pixelFormat = MTLPixelFormatBGRA8Unorm; if (w == 3) q.colorAttachments[0].writeMask = MTLColorWriteMaskAll & ~MTLColorWriteMaskGreen;
            if (w == 1) { q.colorAttachments[0].blendingEnabled = YES; q.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne; q.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha; } }); NEED(p[k / 7][w]); }
    unsigned wrong = 0, seed = 1; unsigned long counted = 0; static uint8_t a[W * H * 4], b[W * H * 4];
    #define R(n) ((seed = seed * 1103515245u + 12345u) >> 8 & 0xffffff) % (n)
    for (unsigned s = 0; s < scenes; s++) @autoreleasepool {
        id<MTLBuffer> v = [[dev newBufferWithLength:DRAWS * 6 * 48 options:0] autorelease], ix = [[dev newBufferWithLength:DRAWS * 12 options:0] autorelease], m = [[dev newBufferWithLength:128 options:0] autorelease]; float *f = v.contents; uint16_t *n = ix.contents;
        const float mat[16] = { 2.f / W, 0, 0, 0, 0, -2.f / H, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1 }; memcpy((char *)m.contents + 64, mat, 64);
        struct { unsigned kind, form; float c[4]; MTLScissorRect sc; } dr[DRAWS];
        for (unsigned i = 0; i < DRAWS; i++) {
            float x0 = R(W) - 40.f, y0 = R(H) - 40.f, x1 = x0 + 1 + R(W), y1 = y0 + 1 + R(H); const unsigned kind = R(11), size = R(6), part = R(5);
            if (!size) x0 = y0 = 0, x1 = W, y1 = H; else if (size == 1) x0 = -20, y0 = -20.5f, x1 = W + 9, y1 = H + 7.25f; if (part == 0) x0 += .5f, y1 += .5f; else if (part == 1) x1 += .37f, y0 += .61f;
            dr[i].kind = kind < 7 ? kind : 0; dr[i].form = R(4); for (unsigned k = 0; k < 4; k++) dr[i].c[k] = R(256) / 255.f; if (dr[i].kind == 1) dr[i].c[3] = .5f;
            const unsigned sx = R(3) ? 0 : R(W / 2), sy = R(3) ? 0 : R(H / 2); dr[i].sc = (MTLScissorRect){ sx, sy, sx ? 1 + R(W - sx - 1) : W, sy ? 1 + R(H - sy - 1) : H };
            const float at[4][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } }; const bool odd = dr[i].form == 3;   /* only one triangle and a half of the rectangle */
            for (unsigned k = 0; k < 6; k++) { static const uint8_t o[6] = { 0, 1, 2, 2, 3, 0 }, u[6] = { 0, 1, 2, 1, 2, 0 }; const unsigned c = odd ? u[k] : o[k]; float *q = f + (i * 6 + k) * 12; q[0] = at[c][0]; q[1] = at[c][1]; q[2] = 0; q[3] = 1; n[i * 6 + k] = i * 6 + (odd ? k : k == 3 ? 2 : k == 5 ? 0 : k); }
        }
        id<MTLCommandBuffer> c = [queue commandBuffer]; id<MTLBuffer> n2 = [[dev newBufferWithLength:512 options:0] autorelease]; memset(n2.contents, 0, 512); const uint32_t *nn = n2.contents;
        for (unsigned w = 0; w < 2; w++) {
            MTLRenderPassDescriptor *r = pass(t[w][0], MTLClearColorMake(.2, .4, .6, 1)); r.colorAttachments[1].texture = t[w][1]; r.colorAttachments[1].loadAction = MTLLoadActionClear; r.colorAttachments[1].clearColor = MTLClearColorMake(1, 0, 0, 1); r.colorAttachments[1].storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> e = [c renderCommandEncoderWithDescriptor:r]; [e setVertexBuffer:v offset:0 atIndex:1]; [e setVertexBuffer:m offset:64 atIndex:2]; [e setFragmentBuffer:n2 offset:w * 256 atIndex:1];
            for (unsigned i = 0; i < DRAWS; i++) { [e setRenderPipelineState:p[w][dr[i].kind]]; [e setScissorRect:dr[i].sc]; [e setFragmentBytes:dr[i].c length:16 atIndex:0]; if (dr[i].form & 1) [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:i * 6 vertexCount:6]; else [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt16 indexBuffer:ix indexBufferOffset:i * 12]; }
            [e endEncoding];
        }
        [c commit]; [c waitUntilCompleted]; counted += nn[0]; if (nn[0] != nn[64] && wrong++ < 6) printf("     scene %u: %u pixels counted, %u without\n", s, nn[0], nn[64]);
        for (unsigned k = 0; k < 2; k++) { [t[0][k] getBytes:a bytesPerRow:W * 4 fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0]; [t[1][k] getBytes:b bytesPerRow:W * 4 fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0];
            unsigned differ = 0, x = 0; for (unsigned i = 0; i < W * H; i++) if (memcmp(a + i * 4, b + i * 4, 4)) { if (!differ++) x = i; }
            if (differ && wrong++ < 6) printf("     scene %u, target %u: %u pixels differ, first at %u %u: %02x%02x%02x%02x, %02x%02x%02x%02x without\n", s, k, differ, x % W, x / W, a[x * 4], a[x * 4 + 1], a[x * 4 + 2], a[x * 4 + 3], b[x * 4], b[x * 4 + 1], b[x * 4 + 2], b[x * 4 + 3]); }
    }
    #undef R
    d.width = BW; d.height = BH; id<MTLTexture> big[2] = { [[dev newTextureWithDescriptor:d] autorelease], [[dev newTextureWithDescriptor:d] autorelease] }; NEED(big[0] && big[1]); double took[2];
    const float whole[6][12] = { { 0, 0, 0, 1 }, { BW, 0, 0, 1 }, { BW, BH, 0, 1 }, { BW, BH, 0, 1 }, { 0, BH, 0, 1 }, { 0, 0, 0, 1 } }, mat[16] = { 2.f / BW, 0, 0, 0, 0, -2.f / BH, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1 };
    for (unsigned w = 0; w < 2; w++) { const double t0 = now();
        for (unsigned f = 0; f < 5; f++) @autoreleasepool { id<MTLCommandBuffer> c = [queue commandBuffer]; MTLRenderPassDescriptor *r = pass(big[0], MTLClearColorMake(0, 0, 0, 0)); r.colorAttachments[0].loadAction = MTLLoadActionDontCare; r.colorAttachments[1].texture = big[1]; r.colorAttachments[1].loadAction = MTLLoadActionDontCare; r.colorAttachments[1].storeAction = MTLStoreActionDontCare;
            id<MTLRenderCommandEncoder> e = [c renderCommandEncoderWithDescriptor:r]; [e setRenderPipelineState:p[w][0]]; [e setVertexBytes:whole length:sizeof whole atIndex:1]; [e setVertexBytes:mat length:64 atIndex:2];
            for (unsigned i = 0; i < 24; i++) { const float col[4] = { i / 24.f, .5, 1 - i / 24.f, 1 }; [e setFragmentBytes:col length:16 atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6]; } [e endEncoding]; [c commit]; [c waitUntilCompleted]; }
        took[w] = (now() - t0) * 200; }
    printf("     %u scenes, %u differ, %lu pixels counted; 24 layers of the whole screen: %.1f ms, drawn one by one %.1f ms\n", scenes, wrong, counted, took[0], took[1]); if (wrong) bad("%u scenes differ", wrong);
}
/* What a layer over the whole screen costs, on an image of our own (compressed) and on one that the display could show (IOSurface, plain rows).
 * Not a check: it prints numbers. */
static void t_canvas(void)
{
    enum { W = 1125, H = 2436, N = 16, FRAMES = 4 }; id<MTLTexture> canvas[2], src[2], keep;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    IOSurfaceRef s = IOSurfaceCreate((CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H), (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfaceBytesPerRow: @(1136 * 4), (id)kIOSurfacePixelFormat: @(0x42475241u) }); NEED(s);
    canvas[0] = [[dev newTextureWithDescriptor:d] autorelease]; canvas[1] = [[dev newTextureWithDescriptor:d iosurface:s plane:0] autorelease]; keep = [[dev newTextureWithDescriptor:d] autorelease]; NEED(canvas[0] && canvas[1] && keep);
    uint32_t *px = malloc(W * H * 4); for (unsigned k = 0; k < 2; k++) {   /* a picture with soft colours, and one with noise */
        src[k] = [[dev newTextureWithDescriptor:d] autorelease]; NEED(src[k] && px); for (unsigned i = 0, r = 7; i < W * H; i++) { r = r * 1103515245u + 12345u; const unsigned x = i % W, y = i / W; px[i] = 0x80000000u | (x / 9 & 255) << 16 | (y / 19 & 127) << 8 | ((x + y) / 28 & 127); if (k) px[i] ^= r >> 9 & 0x3f3f3f; }
        [src[k] replaceRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0 withBytes:px bytesPerRow:W * 4]; }
    free(px);
    void (^blend)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm; p.colorAttachments[0].blendingEnabled = YES; p.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne; p.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha; };
    void (^over)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm; };
    void (^over2)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { over(p); p.colorAttachments[1].pixelFormat = MTLPixelFormatBGRA8Unorm; p.colorAttachments[1].writeMask = MTLColorWriteMaskNone; };
    void (^blend2)(MTLRenderPipelineDescriptor *) = ^(MTLRenderPipelineDescriptor *p) { blend(p); p.colorAttachments[1].pixelFormat = MTLPixelFormatBGRA8Unorm; p.colorAttachments[1].writeMask = MTLColorWriteMaskNone; };
    id p[8] = { mkpipe(@"vs", @"fc", over), mkpipe(@"vs", @"fc", blend), mkpipe(@"vs", @"ft", over), mkpipe(@"vs", @"ft", blend), mkpipe(@"vs", @"fc", over2), mkpipe(@"vs", @"fc", blend2), mkpipe(@"vs", @"ft", over2), mkpipe(@"vs", @"ft", blend2) }; for (unsigned k = 0; k < 8; k++) NEED(p[k]);
    static const char *const name[7] = { "nothing", "plain colour", "plain colour, blended", "soft picture", "soft picture, blended", "noisy picture", "noisy picture, blended" };
    id<MTLSamplerState> smooth = [[dev newSamplerStateWithDescriptor:[[[MTLSamplerDescriptor alloc] init] autorelease]] autorelease]; id<MTLBuffer> all = tri(0), one = uni(.5, .4, .3);
    double none[4] = { 0 };   /* c: 1 = plain rows, 2 = a second target that nothing writes, as CoreAnimation has it */
    for (unsigned k = 0; k < 7; k++) { double took[4];
        for (unsigned c = 0; c < 4; c++) { double best = 1e9;
            for (unsigned f = 0; f < FRAMES; f++) @autoreleasepool { const double t0 = now(); id<MTLCommandBuffer> b = [queue commandBuffer]; MTLRenderPassDescriptor *r = pass(canvas[c & 1], MTLClearColorMake(0, 0, 0, 0)); r.colorAttachments[0].loadAction = MTLLoadActionLoad; if (c & 2) { r.colorAttachments[1].texture = keep; r.colorAttachments[1].loadAction = MTLLoadActionDontCare; r.colorAttachments[1].storeAction = MTLStoreActionStore; } id<MTLRenderCommandEncoder> e = [b renderCommandEncoderWithDescriptor:r];
                [e setRenderPipelineState:p[(k ? (k - 1) % 2 + (k > 2) * 2 : 0) + (c & 2) * 2]]; [e setVertexBuffer:all offset:0 atIndex:0]; [e setVertexBuffer:one offset:0 atIndex:1]; [e setFragmentTexture:src[k > 4] atIndex:0]; [e setFragmentSamplerState:smooth atIndex:0]; if (!k) [e setScissorRect:(MTLScissorRect){ 0, 0, 4, 4 }];
                for (unsigned i = 0; i < N; i++) [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; [b commit]; [b waitUntilCompleted]; best = MIN(best, now() - t0); }
            if (!k) none[c] = best; took[c] = (best - (k ? none[c] : 0)) * 1000 / (k ? N : 1); }
        printf("     %-24s compressed %.2f ms, plain rows %.2f ms; with a second target %.2f ms, %.2f ms%s\n", name[k], took[0], took[1], took[2], took[3], k ? " a layer" : ""); }
    for (unsigned c = 0; c < 2; c++) { double best = 1e9;   /* one copy of the whole picture into plain rows, by drawing and by the copy command */
        for (unsigned f = 0; f < 6; f++) @autoreleasepool { const double t0 = now(); id<MTLCommandBuffer> b = [queue commandBuffer];
            if (c) { id<MTLBlitCommandEncoder> e = [b blitCommandEncoder]; for (unsigned i = 0; i < 4; i++) [e copyFromTexture:canvas[0] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(W, H, 1) toTexture:canvas[1] destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)]; [e endEncoding]; }
            else for (unsigned i = 0; i < 4; i++) { MTLRenderPassDescriptor *r = pass(canvas[1], MTLClearColorMake(0, 0, 0, 0)); r.colorAttachments[0].loadAction = MTLLoadActionDontCare; id<MTLRenderCommandEncoder> e = [b renderCommandEncoderWithDescriptor:r]; [e setRenderPipelineState:p[2]]; [e setVertexBuffer:all offset:0 atIndex:0]; [e setVertexBuffer:one offset:0 atIndex:1]; [e setFragmentTexture:canvas[0] atIndex:0]; [e setFragmentSamplerState:smooth atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; }
            [b commit]; [b waitUntilCompleted]; best = MIN(best, now() - t0); }
        printf("     the whole picture copied into plain rows by %s: %.2f ms\n", c ? "the copy command" : "drawing", best * 250); }
    CFRelease(s);
}
/* A home screen drawn by Core Animation itself, in this process: wallpaper, widgets with round corners, icons with names and shadows, a blurred dock.
 * The same STATES pictures over and over; every one has to look like the one of the second round.
 * LAYERS=seconds, LAYERS_DUMP=directory: the first wrong pictures and their references as raw BGRA, 1125x2436. */
static CGImageRef picture(unsigned w, unsigned h, unsigned seed, bool round)
{
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB(); CGContextRef c = CGBitmapContextCreate(NULL, w, h, 8, w * 4, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    if (round) { CGPathRef p = CGPathCreateWithRoundedRect(CGRectMake(0, 0, w, h), w * .22, h * .22, NULL); CGContextAddPath(c, p); CGContextClip(c); CGPathRelease(p); }
    const CGFloat k[8] = { .2 + seed * 37 % 7 / 10., .2 + seed * 53 % 7 / 10., .2 + seed * 71 % 7 / 10., 1, .2 + seed * 29 % 7 / 10., .2 + seed * 17 % 7 / 10., .9, 1 }; CGGradientRef g = CGGradientCreateWithColorComponents(cs, k, NULL, 2);
    CGContextDrawLinearGradient(c, g, CGPointZero, CGPointMake(w, h), 0); CGGradientRelease(g); CGContextSetRGBFillColor(c, 1, 1, 1, .8);
    for (unsigned i = 0; i < 5; i++) CGContextFillEllipseInRect(c, CGRectMake((seed * 13 + i * 31) % 70 * w / 100., (seed * 7 + i * 43) % 70 * h / 100., w / 6., h / 6.));
    CGImageRef i = CGBitmapContextCreateImage(c); CGContextRelease(c); CGColorSpaceRelease(cs); return (CGImageRef)CFAutorelease(i);
}
static void put(const uint8_t *px, const char *dir, const char *name, unsigned n) { char f[1024]; snprintf(f, sizeof f, "%s/%d-%s-%u.raw", dir, getpid(), name, n); FILE *o = fopen(f, "w"); if (!o) return; for (unsigned y = 0; y < 2436; y++) fwrite(px + y * 1136 * 4, 4, 1125, o); fclose(o); }
static void t_layers(void)
{
    enum { W = 1125, H = 2436, STATES = 6 }; const double secs = getenv("LAYERS") ? atof(getenv("LAYERS")) : 3; const char *dir = getenv("LAYERS_DUMP");
    IOSurfaceRef s[3]; id<MTLTexture> t[3]; uint8_t *right[STATES] = { NULL };   /* what is right is kept in ordinary memory: a program gets 128 MB of the GPU's */
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    for (unsigned i = 0; i < 3; i++) { s[i] = IOSurfaceCreate((CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H), (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfaceBytesPerRow: @(1136 * 4), (id)kIOSurfacePixelFormat: @(0x42475241u) }); NEED(s[i]); t[i] = [[dev newTextureWithDescriptor:d iosurface:s[i] plane:0] autorelease]; NEED(t[i]); }
    [CATransaction begin]; [CATransaction setDisableActions:YES];
    CALayer *root = [CALayer layer], *widgets[4], *page = [CALayer layer]; root.frame = CGRectMake(0, 0, W, H); root.contents = (id)picture(W / 3, H / 3, 5, false); page.frame = root.frame; [root addSublayer:page];
    for (unsigned i = 0; i < 4; i++) {   /* two halves, one whole, one half */
        CALayer *w = widgets[i] = [CALayer layer]; w.frame = i == 2 ? CGRectMake(69, 700, 987, 465) : CGRectMake(i & 1 ? 591 : 69, i == 3 ? 1220 : 180, 465, 465); w.cornerRadius = 66; w.masksToBounds = YES; if (i & 1) w.cornerCurve = kCACornerCurveContinuous;
        w.backgroundColor = (CGColorRef)CFAutorelease(CGColorCreateSRGB(i == 1, .3 + i * .2, 1 - i * .25, 1));
        for (unsigned k = 0; k < 9; k++) { CALayer *b = [CALayer layer]; b.frame = CGRectMake(40 + k % 3 * 140, 40 + k / 3 * 130, 120, 100); b.contents = k & 1 ? (id)picture(60, 50, i * 9 + k, false) : nil; b.backgroundColor = (CGColorRef)CFAutorelease(CGColorCreateSRGB(k / 9., 1, i / 4., .6)); b.cornerRadius = k % 4 ? 0 : 20; [w addSublayer:b]; }
        CALayer *over = [CALayer layer]; over.frame = CGRectMake(0, 300, 987, 165); over.backgroundColor = (CGColorRef)CFAutorelease(CGColorCreateSRGB(0, 0, 0, .35)); [w addSublayer:over]; [page addSublayer:w];
    }
    CTFontRef font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 34, NULL);
    for (unsigned i = 0; i < 14; i++) {
        const bool dock = i >= 10; CALayer *k = [CALayer layer]; k.frame = CGRectMake(81 + i % 4 * 261, dock ? 2169 : i < 2 ? 1220 : 1480 + (i - 2) / 4 * 250, 180, 180); if (i < 2) k.position = CGPointMake(700 + i * 261, 1310);
        k.contents = (id)picture(180, 180, i + 20, true); if (i == 4 || i == 7) { k.contents = (id)picture(180, 180, i + 20, false); k.cornerRadius = 40; k.masksToBounds = YES; } if (dock) k.frame = CGRectMake(81 + (i - 10) * 261, 2169, 180, 180); if (!dock) {
            CATextLayer *n = [CATextLayer layer]; n.string = [NSString stringWithFormat:@"App %u", i]; n.font = font; n.fontSize = 34; n.alignmentMode = kCAAlignmentCenter; n.frame = CGRectMake(k.position.x - 120, k.position.y + 100, 240, 46); n.shadowOpacity = .5; n.shadowRadius = 6; n.shadowOffset = CGSizeMake(0, 2); [page addSublayer:n]; }
        k.zPosition = dock ? 2 : 0; [dock ? root : page addSublayer:k];
    }
    CFRelease(font); Class bd = NSClassFromString(@"CABackdropLayer"), fl = NSClassFromString(@"CAFilter");
    for (unsigned i = 0; i < 2 && bd && fl; i++) {   /* the dock, and the search pill over it */
        CALayer *b = [bd layer]; id f = ((id (*)(id, SEL, id))objc_msgSend)(fl, sel_registerName("filterWithType:"), @"gaussianBlur"), g = ((id (*)(id, SEL, id))objc_msgSend)(fl, sel_registerName("filterWithType:"), @"colorSaturate"); [f setValue:@(i ? 20 : 60) forKey:@"inputRadius"]; [g setValue:@1.8 forKey:@"inputAmount"];
        b.frame = i ? CGRectMake(460, 2030, 205, 70) : CGRectMake(36, 2130, 1053, 258); b.filters = @[ f, g ]; [b setValue:@.25 forKey:@"scale"]; b.cornerRadius = i ? 35 : 90; b.masksToBounds = YES; b.zPosition = 1; [root addSublayer:b];
    }
    CALayer *dim = [CALayer layer]; dim.frame = root.frame; dim.backgroundColor = (CGColorRef)CFAutorelease(CGColorCreateSRGB(0, 0, 0, 1)); dim.opacity = 0; dim.zPosition = 3; [root addSublayer:dim];
    id<MTLCommandQueue> q = [[dev newCommandQueue] autorelease]; CARenderer *r = [CARenderer rendererWithMTLTexture:t[0] options:@{ kCARendererMetalCommandQueue: q }]; NEED(r); r.layer = root; r.bounds = root.frame; [CATransaction commit];
    unsigned frames = 0, wrong = 0, told = 0; bool known[STATES] = { false }; const double t0 = now(); id<MTLCommandBuffer> last[3] = { nil }; int state[3]; double handed[3][2] = { { 0 } };
    for (unsigned f = 0; now() - t0 < secs || f < STATES * 3; f++) @autoreleasepool {
        const unsigned slot = f % 3, st = f % STATES;
        if (last[slot]) {
            [last[slot] waitUntilCompleted]; if (last[slot].status != MTLCommandBufferStatusCompleted) bad("picture %u ended with %s", f - 3, last[slot].error.localizedDescription.UTF8String); [last[slot] release]; last[slot] = nil; const int o = state[slot];
            IOSurfaceLock(s[slot], 0, NULL); uint8_t *a = IOSurfaceGetBaseAddress(s[slot]), *b = right[o] ?: (right[o] = malloc(1136 * 4 * H));
            if (f - 3 >= STATES && !known[o]) { memcpy(b, a, 1136 * 4 * H); known[o] = true; }
            else if (known[o]) {
                frames++; unsigned n = 0, black = 0, x0 = W, y0 = H, x1 = 0, y1 = 0;
                for (unsigned y = 0; y < H; y++) { const uint8_t *p = a + y * 1136 * 4, *w = b + y * 1136 * 4; if (!memcmp(p, w, W * 4)) continue; for (unsigned x = 0; x < W; x++) { int m = 0; for (unsigned i = 0; i < 4; i++) m = MAX(m, abs(p[x * 4 + i] - w[x * 4 + i])); if (m <= 2) continue; n++; black += !p[x * 4] && !p[x * 4 + 1] && !p[x * 4 + 2]; x0 = MIN(x0, x); x1 = MAX(x1, x); y0 = MIN(y0, y); y1 = MAX(y1, y); } }
                if (n) { wrong++; if (told++ < 10) { printf("     picture %u (state %d), %.1f s: %u pixels differ, %u of them black, within %u,%u - %u,%u; encoded %.2f to %.2f\n", f - 3, o, now() - t0, n, black, x0, y0, x1, y1, handed[slot][0], handed[slot][1]); if (wrong == 1 && getenv("SWEET_HISTORY")) { FILE *ask = fopen("/var/local/sweet-native-history", "w"); if (ask) fclose(ask); } if (dir) { put(a, dir, "wrong", f - 3); put(b, dir, "right", f - 3); } } }
            }
            memset(a, 0x55, 1136 * 4 * H); IOSurfaceUnlock(s[slot], 0, NULL);
        }
        [CATransaction begin]; [CATransaction setDisableActions:YES]; page.position = CGPointMake(W / 2. - (st % 3) * 41, H / 2.); dim.opacity = st < 3 ? 0 : .1 * st; for (unsigned i = 0; i < 4; i++) widgets[i].transform = st == 4 ? CATransform3DMakeScale(.9, .9, 1) : CATransform3DIdentity; [CATransaction commit];
        handed[slot][0] = clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1e6; [r setDestination:t[slot]]; [r beginFrameAtTime:CACurrentMediaTime() timeStamp:NULL]; [r addUpdateRect:r.bounds]; [r render]; [r endFrame];
        state[slot] = (int)st; last[slot] = [[q commandBuffer] retain]; [last[slot] commit]; handed[slot][1] = clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1e6;
    }
    for (unsigned i = 0; i < 3; i++) if (last[i]) { [last[i] waitUntilCompleted]; [last[i] release]; }
    if (dir && !wrong) for (unsigned i = 0; i < STATES; i++) if (right[i]) put(right[i], dir, "state", i);
    for (unsigned i = 0; i < STATES; i++) free(right[i]);
    for (unsigned i = 0; i < 3; i++) CFRelease(s[i]); printf("     %u pictures in %.0f s, %u wrong\n", frames, now() - t0, wrong); if (wrong) bad("%u of %u pictures differ from the same picture drawn before", wrong, frames);
}
static void t_depth(void)
{   /* depth-only pass without a fragment function, then a pass that tests against it with a bias */
    id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1), z = tex(MTLPixelFormatDepth32Float, 16, 1, 1); id p0 = mkpipe(@"vs", nil, ^(MTLRenderPipelineDescriptor *d) { d.colorAttachments[0].pixelFormat = MTLPixelFormatInvalid; d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float; }), p1 = mkpipe(@"vs", @"fc", ^(MTLRenderPipelineDescriptor *d) { d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float; }); NEED(t && z && p0 && p1);
    MTLDepthStencilDescriptor *dd = [[[MTLDepthStencilDescriptor alloc] init] autorelease]; dd.depthCompareFunction = MTLCompareFunctionLess; dd.depthWriteEnabled = YES; id<MTLDepthStencilState> ds = [[dev newDepthStencilStateWithDescriptor:dd] autorelease];
    for (unsigned bias = 0; bias < 2; bias++) { id<MTLCommandBuffer> cb = [queue commandBuffer]; MTLRenderPassDescriptor *a = [MTLRenderPassDescriptor renderPassDescriptor]; a.depthAttachment.texture = z; a.depthAttachment.loadAction = MTLLoadActionClear; a.depthAttachment.clearDepth = 1; a.depthAttachment.storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:a]; [e setRenderPipelineState:p0]; [e setDepthStencilState:ds]; [e setVertexBuffer:tri(.5f) offset:0 atIndex:0]; [e setVertexBuffer:uni(1, 1, 1) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding];
        MTLRenderPassDescriptor *b = pass(t, MTLClearColorMake(0, 0, 0, 1)); b.depthAttachment.texture = z; b.depthAttachment.loadAction = MTLLoadActionLoad; e = [cb renderCommandEncoderWithDescriptor:b]; [e setRenderPipelineState:p1]; [e setDepthStencilState:ds]; if (bias) [e setDepthBias:-64 slopeScale:0 clamp:0];
        [e setVertexBuffer:tri(.5f) offset:0 atIndex:0]; [e setVertexBuffer:uni(1, 0, 1) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; end(cb); is(t, 8, 8, bias ? 255 : 0, 0, bias ? 255 : 0, bias ? "with a depth bias" : "same depth"); }
}
static void t_copies(void)
{
    id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 5), u = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1); id<MTLBuffer> b = [[dev newBufferWithLength:4096 options:0] autorelease], o = [[dev newBufferWithLength:4096 options:0] autorelease]; NEED(t && u && b && o); uint8_t *m = b.contents; for (unsigned i = 0; i < 4096; i++) m[i] = (uint8_t)(i * 13 + i / 64);
    id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder]; [e copyFromBuffer:b sourceOffset:0 sourceBytesPerRow:128 sourceBytesPerImage:0 sourceSize:MTLSizeMake(16, 16, 1) toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
    [e generateMipmapsForTexture:t]; [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(16, 16, 1) toTexture:u destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
    [e copyFromTexture:u sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(2, 3, 0) sourceSize:MTLSizeMake(4, 4, 1) toBuffer:o destinationOffset:256 destinationBytesPerRow:64 destinationBytesPerImage:0]; [e endEncoding]; end(cb);
    const uint8_t *r = o.contents; for (unsigned y = 0; y < 4; y++) if (memcmp(r + 256 + y * 64, m + (y + 3) * 128 + 8, 16)) { bad("row %u came back different", y); break; }
}
static void t_visibility(void)
{
    id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1); id p = mkpipe(@"vs", @"fc", nil); id<MTLBuffer> o = [[dev newBufferWithLength:64 options:0] autorelease]; NEED(t && p && o); memset(o.contents, 0xee, 64); MTLRenderPassDescriptor *d = pass(t, MTLClearColorMake(0, 0, 0, 1)); d.visibilityResultBuffer = o; id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
    [e setRenderPipelineState:p]; [e setVertexBuffer:tri(0) offset:0 atIndex:0]; [e setVertexBuffer:uni(1, 1, 1) offset:0 atIndex:1]; [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e setVisibilityResultMode:MTLVisibilityResultModeBoolean offset:8]; [e setScissorRect:(MTLScissorRect){ 0, 0, 4, 4 }]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:16]; [e endEncoding]; end(cb);
    const uint64_t *r = o.contents; if (r[0] != 256 || !r[1] || r[1] > 256 || r[2] != 0) bad("counted %llu %llu %llu, wanted 256, some, 0", r[0], r[1], r[2]);
}
static void t_indirect(void)
{
    id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1); id p = mkpipe(@"vs", @"fc", nil); NSError *er = nil; id<MTLComputePipelineState> k = [[dev newComputePipelineStateWithFunction:fn(@"ka") error:&er] autorelease], f = [[dev newComputePipelineStateWithFunction:fn(@"kf") error:&er] autorelease]; id<MTLBuffer> a = [[dev newBufferWithLength:64 options:0] autorelease], o = [[dev newBufferWithLength:4096 options:0] autorelease]; NEED(t && p && k && f && a && o);
    id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder]; [c setComputePipelineState:k]; [c setBuffer:a offset:0 atIndex:0]; [c dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)]; [c setComputePipelineState:f]; [c setBuffer:o offset:0 atIndex:0]; [c dispatchThreads:MTLSizeMake(77, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [c endEncoding];
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 0, 0, 1))]; [e setRenderPipelineState:p]; [e setVertexBuffer:tri(0) offset:0 atIndex:0]; [e setVertexBuffer:uni(0, 1, 1) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle indirectBuffer:a indirectBufferOffset:0]; [e endEncoding]; end(cb); is(t, 8, 8, 0, 255, 255, "indirect draw");
    const uint32_t *r = o.contents; if (r[76] != 76 * 76 || r[77] != 0) bad("77 threads: %u then %u", r[76], r[77]);
}
static void t_views(void)
{
    id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1), s = tex(MTLPixelFormatRGBA8Unorm, 2, 1, 1); id p = mkpipe(@"vs", @"ft", nil); NEED(t && s && p); uint8_t c[16]; for (unsigned i = 0; i < 4; i++) { c[i * 4] = 200; c[i * 4 + 1] = 100; c[i * 4 + 2] = 50; c[i * 4 + 3] = 255; } [s replaceRegion:MTLRegionMake2D(0, 0, 2, 2) mipmapLevel:0 withBytes:c bytesPerRow:8];
    id<MTLTexture> v = [[s newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm textureType:MTLTextureType2D levels:NSMakeRange(0, 1) slices:NSMakeRange(0, 1) swizzle:MTLTextureSwizzleChannelsMake(MTLTextureSwizzleBlue, MTLTextureSwizzleRed, MTLTextureSwizzleZero, MTLTextureSwizzleOne)] autorelease], l = [[s newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm_sRGB] autorelease]; NEED(v && l);
    id<MTLSamplerState> sm = [[dev newSamplerStateWithDescriptor:[[[MTLSamplerDescriptor alloc] init] autorelease]] autorelease]; for (unsigned i = 0; i < 2; i++) { id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 0, 0, 1))]; [e setRenderPipelineState:p]; [e setVertexBuffer:tri(0) offset:0 atIndex:0]; [e setVertexBuffer:uni(1, 1, 1) offset:0 atIndex:1]; [e setFragmentTexture:i ? l : v atIndex:0]; [e setFragmentSamplerState:sm atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; end(cb); is(t, 8, 8, i ? 147 : 50, i ? 32 : 200, i ? 8 : 0, i ? "sRGB view" : "channel order"); }
}
static void t_targets(void)
{
    id<MTLTexture> a = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1), b = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1); id p = mkpipe(@"vs", @"f2", ^(MTLRenderPipelineDescriptor *d) { d.colorAttachments[1].pixelFormat = MTLPixelFormatRGBA8Unorm; }); NEED(a && b && p); MTLRenderPassDescriptor *d = pass(a, MTLClearColorMake(0, 0, 0, 1)); d.colorAttachments[1].texture = b; d.colorAttachments[1].storeAction = MTLStoreActionStore; d.colorAttachments[1].loadAction = MTLLoadActionClear;
    id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLParallelRenderCommandEncoder> pe = [cb parallelRenderCommandEncoderWithDescriptor:d]; id<MTLRenderCommandEncoder> e1 = [pe renderCommandEncoder], e2 = [pe renderCommandEncoder]; NEED(e1 && e2); id<MTLRenderCommandEncoder> es[2] = { e2, e1 };
    for (unsigned i = 0; i < 2; i++) { id<MTLRenderCommandEncoder> e = es[i]; [e setRenderPipelineState:p]; [e setVertexBuffer:tri(0) offset:0 atIndex:0]; [e setVertexBuffer:i ? uni(1, 0, 0) : uni(0, 1, 0) offset:0 atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; } [pe endEncoding]; end(cb); is(a, 8, 8, 0, 255, 0, "the second sub-encoder is on top"); is(b, 8, 8, 255, 0, 255, "second target");
}
static void t_events(void)
{
    id<MTLSharedEvent> ev = [[dev newSharedEvent] autorelease]; NEED(ev); MTLSharedEventListener *ls = [[[MTLSharedEventListener alloc] initWithDispatchQueue:dispatch_get_global_queue(0, 0)] autorelease]; dispatch_semaphore_t s = dispatch_semaphore_create(0); __block uint64_t got = 0; [ev notifyListener:ls atValue:5 block:^(id<MTLSharedEvent> e, uint64_t v) { got = v; dispatch_semaphore_signal(s); }];
    id<MTLCommandBuffer> a = [queue commandBuffer]; [a encodeSignalEvent:ev value:4]; [a commit]; id<MTLCommandBuffer> b = [queue commandBuffer]; [b encodeWaitForEvent:ev value:4]; [b encodeSignalEvent:ev value:5]; const double t0 = now(); [b commit]; const double waited = now() - t0; [b waitUntilCompleted]; if (dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 2000000000)) || got != 5 || ev.signaledValue != 5) bad("listener got %llu, the event stands at %llu", got, ev.signaledValue); if (waited > .5) bad("commit waited %.1f s", waited);
}
static void t_library(void)
{
    NSError *e = nil; id<MTLLibrary> l = [dev newLibraryWithSource:@"this is not a shader" options:nil error:&e]; if (l || !e) bad("nonsense compiled"); MTLFunctionConstantValues *v = [[[MTLFunctionConstantValues alloc] init] autorelease]; bool red = true; [v setConstantValue:&red type:MTLDataTypeBool atIndex:0]; id<MTLFunction> f = [[lib newFunctionWithName:@"fk" constantValues:v error:&e] autorelease]; NEED(f);
    MTLRenderPipelineDescriptor *d = [[[MTLRenderPipelineDescriptor alloc] init] autorelease]; d.vertexFunction = fn(@"vs"); d.fragmentFunction = f; d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; id p = [[dev newRenderPipelineStateWithDescriptor:d error:&e] autorelease]; NEED(p); id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1); id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> en = [cb renderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 0, 0, 1))]; [en setRenderPipelineState:p]; [en setVertexBuffer:tri(0) offset:0 atIndex:0]; [en setVertexBuffer:uni(1, 1, 1) offset:0 atIndex:1]; [en drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [en endEncoding]; end(cb); is(t, 8, 8, 255, 0, 0, "function constant");
}
static void t_objects(void)
{
    MTLHeapDescriptor *h = [[[MTLHeapDescriptor alloc] init] autorelease]; h.size = 1 << 20; id<MTLHeap> heap = [[dev newHeapWithDescriptor:h] autorelease]; NEED(heap); NEED([[heap newBufferWithLength:1000 options:0] autorelease]); if (heap.usedSize == 0 || heap.usedSize > heap.size) bad("heap used %lu", (unsigned long)heap.usedSize); id<MTLFence> f = [[dev newFence] autorelease]; NEED(f);
    MTLTextureDescriptor *d = [[[MTLTextureDescriptor alloc] init] autorelease]; d.textureType = MTLTextureType3D; d.width = d.height = d.depth = 4; d.pixelFormat = MTLPixelFormatR8Unorm; id<MTLTexture> v = [[dev newTextureWithDescriptor:d] autorelease]; NEED(v); uint8_t in[4 * 32], out[64]; for (unsigned i = 0; i < sizeof in; i++) in[i] = (uint8_t)(i * 5); [v replaceRegion:MTLRegionMake3D(0, 0, 0, 4, 4, 4) mipmapLevel:0 slice:0 withBytes:in bytesPerRow:4 bytesPerImage:32]; [v getBytes:out bytesPerRow:4 bytesPerImage:16 fromRegion:MTLRegionMake3D(0, 0, 0, 4, 4, 4) mipmapLevel:0 slice:0]; for (unsigned z = 0; z < 4; z++) if (memcmp(out + z * 16, in + z * 32, 16)) { bad("3D plane %u", z); break; }
}
/* a lit, textured, turning scene of N cubes with depth and 4 samples: how many frames a second */
static void t_scene(void)
{
    enum { SIZE = 1024, CUBES = 400, FRAMES = 60 }; struct V { float p[3], uv[2], n[3]; } v[36]; unsigned k = 0; for (unsigned f = 0; f < 6; f++) { const unsigned ax = f / 2, b = (ax + 1) % 3, c = (ax + 2) % 3; const float s = f & 1 ? 1 : -1; const float q[6][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 } }; for (unsigned i = 0; i < 6; i++, k++) { v[k].p[ax] = s; v[k].p[b] = q[i][0]; v[k].p[c] = q[i][1]; v[k].uv[0] = q[i][0] * .5f + .5f; v[k].uv[1] = q[i][1] * .5f + .5f; v[k].n[ax] = s; v[k].n[b] = v[k].n[c] = 0; } }
    id<MTLTexture> ms = tex(MTLPixelFormatRGBA8Unorm, SIZE, 4, 1), z = tex(MTLPixelFormatDepth32Float, SIZE, 4, 1), t = tex(MTLPixelFormatRGBA8Unorm, SIZE, 1, 1), s = tex(MTLPixelFormatRGBA8Unorm, 64, 1, 7); uint32_t px[4096]; for (unsigned i = 0; i < 4096; i++) px[i] = ((i / 8 ^ i / 512) & 1) ? 0xffffffff : 0xff808080; [s replaceRegion:MTLRegionMake2D(0, 0, 64, 64) mipmapLevel:0 withBytes:px bytesPerRow:256];
    id p = mkpipe(@"vm", @"ft", ^(MTLRenderPipelineDescriptor *d) { d.sampleCount = 4; d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float; MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor]; vd.attributes[0].format = MTLVertexFormatFloat3; vd.attributes[0].bufferIndex = 0; vd.attributes[1].format = MTLVertexFormatFloat2; vd.attributes[1].offset = 12; vd.attributes[1].bufferIndex = 0; vd.attributes[2].format = MTLVertexFormatFloat3; vd.attributes[2].offset = 20; vd.attributes[2].bufferIndex = 0; vd.layouts[0].stride = sizeof v[0]; d.vertexDescriptor = vd; });
    MTLDepthStencilDescriptor *dd = [[[MTLDepthStencilDescriptor alloc] init] autorelease]; dd.depthCompareFunction = MTLCompareFunctionLess; dd.depthWriteEnabled = YES; id<MTLDepthStencilState> ds = [[dev newDepthStencilStateWithDescriptor:dd] autorelease]; MTLSamplerDescriptor *sd = [[[MTLSamplerDescriptor alloc] init] autorelease]; sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear; sd.mipFilter = MTLSamplerMipFilterLinear; id<MTLSamplerState> sm = [[dev newSamplerStateWithDescriptor:sd] autorelease]; id<MTLBuffer> vb = [[dev newBufferWithBytes:v length:sizeof v options:0] autorelease]; NEED(ms && z && t && s && p && ds && sm && vb);
    { id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder]; [b generateMipmapsForTexture:s]; [b endEncoding]; end(cb); } const double t0 = now(); double encode = 0; id<MTLCommandBuffer> last = nil;
    for (unsigned f = 0; f < FRAMES; f++) @autoreleasepool { const double e0 = now(); MTLRenderPassDescriptor *d = pass(ms, MTLClearColorMake(.05, .05, .1, 1)); d.colorAttachments[0].resolveTexture = t; d.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve; d.depthAttachment.texture = z; d.depthAttachment.loadAction = MTLLoadActionClear; d.depthAttachment.clearDepth = 1; d.depthAttachment.storeAction = MTLStoreActionDontCare; id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:d];
        [e setRenderPipelineState:p]; [e setDepthStencilState:ds]; [e setCullMode:MTLCullModeBack]; [e setFrontFacingWinding:MTLWindingCounterClockwise]; [e setVertexBuffer:vb offset:0 atIndex:0]; [e setFragmentTexture:s atIndex:0]; [e setFragmentSamplerState:sm atIndex:0];
        for (unsigned i = 0; i < CUBES; i++) { const float a = f * .05f + i, c = cosf(a), n = sinf(a), x = (i % 20) - 9.5f, y = (i / 20) - 9.5f, g = .35f; struct U u = { { g * c * .1f, g * n * n * .1f, g * n * c * .02f, 0, 0, g * c * .1f, -g * n * .02f, 0, -g * n * .1f, g * c * n * .1f, g * c * c * .02f, 0, x * .1f, y * .1f, .5f, 1 }, { .5f + .5f * sinf(i), .5f + .5f * sinf(i * 2.f), .8f, 1 } }; [e setVertexBytes:&u length:sizeof u atIndex:1]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:36]; }
        [e endEncoding]; [cb commit]; encode += now() - e0; [last waitUntilCompleted]; [last release]; last = [cb retain]; }
    [last waitUntilCompleted]; if (last.status != MTLCommandBufferStatusCompleted) bad("%s", last.error.localizedDescription.UTF8String); [last release]; const double dt = now() - t0; printf("     %u frames of %u cubes at %ux%u, 4 samples: %.1f frames/s, %.1f ms of processor time each\n", FRAMES, CUBES, SIZE, SIZE, FRAMES / dt, encode * 1000 / FRAMES);
    unsigned lit = 0; for (unsigned i = 0; i < 1024; i++) { uint8_t c[4]; [t getBytes:c bytesPerRow:4 fromRegion:MTLRegionMake2D((i % 32) * 32 + 16, (i / 32) * 32 + 16, 1, 1) mipmapLevel:0]; lit += c[0] > 40; } if (lit < 50) bad("only %u of 1024 points show a cube", lit);
    if (getenv("MTLTEST_RAW")) { NSMutableData *raw = [NSMutableData dataWithLength:SIZE * SIZE * 4]; [t getBytes:raw.mutableBytes bytesPerRow:SIZE * 4 fromRegion:MTLRegionMake2D(0, 0, SIZE, SIZE) mipmapLevel:0]; [raw writeToFile:@(getenv("MTLTEST_RAW")) atomically:NO]; }
}

/* what a pipeline says it takes: Unity and SceneKit find their buffers and textures by these names */
static MTLArgument *arg(NSArray *l, const char *n) { for (MTLArgument *x in l) if ([x.name isEqualToString:@(n)]) return x; return nil; }
static void t_reflection(void)
{
    NSError *e = nil; MTLRenderPipelineReflection *r = nil; MTLRenderPipelineDescriptor *d = [[[MTLRenderPipelineDescriptor alloc] init] autorelease]; d.vertexFunction = fn(@"vm"); d.fragmentFunction = fn(@"ft"); d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    MTLVertexDescriptor *v = [MTLVertexDescriptor vertexDescriptor]; const MTLVertexFormat f[3] = { MTLVertexFormatFloat3, MTLVertexFormatFloat2, MTLVertexFormatFloat3 }; for (unsigned i = 0; i < 3; i++) { v.attributes[i].format = f[i]; v.attributes[i].offset = i * 12; } v.layouts[0].stride = 32; d.vertexDescriptor = v;
    id p = [[dev newRenderPipelineStateWithDescriptor:d options:MTLPipelineOptionArgumentInfo | MTLPipelineOptionBufferTypeInfo reflection:&r error:&e] autorelease]; NEED(p && r);
    MTLArgument *u = arg(r.vertexArguments, "u"), *t = arg(r.fragmentArguments, "t"), *s = arg(r.fragmentArguments, "s"); NEED(u && t && s);
    if (u.type != MTLArgumentTypeBuffer || u.index != 1 || u.bufferDataSize != 80 || u.bufferDataType != MTLDataTypeStruct) bad("u: type %lu index %lu size %lu data %lu", (unsigned long)u.type, (unsigned long)u.index, (unsigned long)u.bufferDataSize, (unsigned long)u.bufferDataType);
    MTLStructMember *m = [u.bufferStructType memberByName:@"m"], *c = [u.bufferStructType memberByName:@"c"]; if (!m || !c || m.offset != 0 || c.offset != 64 || m.dataType != MTLDataTypeFloat4x4 || c.dataType != MTLDataTypeFloat4) bad("members of u: %s", u.bufferStructType.description.UTF8String);
    if (t.type != MTLArgumentTypeTexture || t.textureType != MTLTextureType2D || t.textureDataType != MTLDataTypeFloat || t.isDepthTexture || s.type != MTLArgumentTypeSampler) bad("texture and sampler: %s", r.fragmentArguments.description.UTF8String);
    if (!arg(r.vertexArguments, "vertexBuffer.0")) bad("the vertex buffer is missing: %s", r.vertexArguments.description.UTF8String);
    NSArray *at = d.vertexFunction.vertexAttributes; if (at.count != 3 || ![[at[1] name] isEqualToString:@"uv"] || [at[1] attributeIndex] != 1 || [(MTLVertexAttribute *)at[1] attributeType] != MTLDataTypeFloat2) bad("vertexAttributes: %lu", (unsigned long)at.count);
    MTLFunctionConstant *red = fn(@"fk").functionConstantsDictionary[@"red"]; if (!red || red.index != 0 || red.type != MTLDataTypeBool) bad("function constants: %s", fn(@"fk").functionConstantsDictionary.description.UTF8String);
    MTLComputePipelineReflection *k = nil; p = [[dev newComputePipelineStateWithFunction:fn(@"kf") options:MTLPipelineOptionArgumentInfo reflection:&k error:&e] autorelease]; NEED(p && k); MTLArgument *o = arg(k.arguments, "o"); NEED(o); if (o.index != 0 || o.bufferDataType != MTLDataTypeUInt || o.access == MTLArgumentAccessReadOnly) bad("o: %s", o.description.UTF8String);
    if (@available(iOS 16, *)) { if (r.vertexBindings.count != r.vertexArguments.count || k.bindings.count != 1 || ![k.bindings[0].name isEqualToString:@"o"]) bad("bindings"); }
}

/* every method Metal's protocols (the private ones too) ask of an object: the ones without an answer would stop the caller */
static void copy(id<MTLBuffer> a, NSUInteger ao, id<MTLBuffer> b, NSUInteger bo, NSUInteger n)
{
    @autoreleasepool { id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder]; [e copyFromBuffer:a sourceOffset:ao toBuffer:b destinationOffset:bo size:n]; [e endEncoding]; end(cb); }
}
/* Not Metal: objc_msgSend takes a {function, name} pair of 16 bytes for one access. Does this processor? And does the kernel go on when half of one was read (0143)? */
static _Alignas(64) volatile uint64_t half_pair[8], half_cache[8]; static volatile int half_end, half_go; static sigjmp_buf half_back;
static void half_signal(int n) { siglongjmp(half_back, n); }
static uint64_t half_there(void) { return 4711; }
static void *half_writer(void *a) { for (uint64_t n = 1; !half_end; n++) __asm__ volatile("stp %0, %0, [%1]" :: "r"(n), "r"(half_pair) : "memory"); return a; }
static void *half_later(void *a) { while (!half_go) ; const uint64_t t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); while (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t < 30000) ; half_cache[2] = (uint64_t)a; return a; }
static uint64_t half_send(uint64_t class, uint64_t name)
{   /* the registers as objc_msgSend has them when it jumps with the function read as 0 */
    uint64_t r; __asm__ volatile("mov x13, %1\n mov x1, %2\n mov x9, %2\n mov x16, %3\n mov x17, %3\n adr x30, 1f\n br x17\n 1: mov %0, x0" : "=r"(r) : "r"(half_cache), "r"(name), "r"(class)
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x30", "memory", "cc"); return r;
}
static void t_half_read(void)
{
    pthread_t t; half_end = 0; if (pthread_create(&t, NULL, half_writer, NULL)) { bad("no thread"); return; }
    uint64_t torn = 0, reads = 0; const uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    while (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0 < 3000000000ull) for (unsigned i = 0; i < 1000; i++, reads++) { uint64_t a, b; __asm__ volatile("ldp %0, %1, [%2]" : "=r"(a), "=r"(b) : "r"(half_pair) : "memory"); torn += a != b; }
    half_end = 1; pthread_join(t, NULL); printf("     %llu of %llu pairs read in halves\n", (unsigned long long)torn, (unsigned long long)reads);
    struct sigaction on = { .sa_handler = half_signal }, bus, segv; sigaction(SIGBUS, &on, &bus); sigaction(SIGSEGV, &on, &segv);
    static uint64_t class[4]; const uint64_t at = (uint64_t)class, name = (uint64_t)"name", there = (uint64_t)half_there ^ at; volatile unsigned round = 0;
    const int n = sigsetjmp(half_back, 1); if (n) bad("round %u: signal %d, the kernel does not go on", round, n);
    else {
        half_cache[3] = name; half_cache[2] = there; if (half_send(at, name) != 4711) bad("round 0: came back with something else");   /* complete by the time the kernel looks */
        round = 1; half_cache[2] = 0; half_go = 0; if (pthread_create(&t, NULL, half_later, (void *)there)) bad("no thread");
        else { usleep(2000); half_go = 1; if (half_send(at, name) != 4711) bad("round 1: came back with something else"); pthread_join(t, NULL); }   /* complete 0.03 ms later */
    }
    if (!sigsetjmp(half_back, 1)) { half_cache[2] = 0; half_send(at, name); bad("a pair that stays empty was gone on with"); }   /* never complete: ends as before */
    sigaction(SIGBUS, &bus, NULL); sigaction(SIGSEGV, &segv, NULL);
}
/* An app that frees its memory in the moment it lets go of the buffer over it: nothing may appear at the freed address, and what the app keeps must keep its bytes. */
static volatile int freed_go; static vm_address_t freed_at; static vm_size_t freed_n;
static void *freed_free(void *delay) { while (!freed_go) ; const uint64_t t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); while (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t < (uintptr_t)delay) ; vm_deallocate(mach_task_self(), freed_at, freed_n); return NULL; }
/* Is something there? 1 = these bytes, so the driver put them back; 2 = something else's (a new thread's stack for example gets a free address too). */
static int came_back(vm_address_t at, vm_size_t n, uint8_t byte)
{
    vm_address_t s = at; vm_size_t size = 0; natural_t depth = 64; struct vm_region_submap_info_64 i; mach_msg_type_number_t c = VM_REGION_SUBMAP_INFO_COUNT_64; uint8_t first[64]; vm_size_t got = 0; unsigned same = 0;
    if (vm_region_recurse_64(mach_task_self(), &s, &size, &depth, (vm_region_recurse_info_t)&i, &c) != KERN_SUCCESS || s >= at + n) return 0;
    const vm_address_t from = s > at ? s : at; if (vm_read_overwrite(mach_task_self(), from, sizeof first, (vm_address_t)first, &got) == KERN_SUCCESS) for (unsigned k = 0; k < sizeof first; k++) same += first[k] == byte;
    printf("     at the freed %#lx: a region at %#lx, %lu KB, tag %u, mode %u, protection %u, %u of 64 bytes are the old ones\n", (unsigned long)at, (unsigned long)s, (unsigned long)size / 1024, i.user_tag, i.share_mode, i.protection, same);
    return same == sizeof first ? 1 : 2;
}
static void t_freed(void)
{
    const vm_size_t n = 2u << 20, page = (vm_size_t)getpagesize(); enum { rounds = 120 }; vm_address_t base = 0; unsigned back = 0, lost = 0;
    /* addresses of our own that nobody else gets meanwhile: one big range, a piece a round */
    if (vm_allocate(mach_task_self(), &base, n * rounds, VM_FLAGS_ANYWHERE) || vm_deallocate(mach_task_self(), base, n * rounds)) { bad("no memory"); return; }
    for (unsigned r = 0; r < rounds; r++) @autoreleasepool {
        vm_address_t at = base + r * n; if (vm_allocate(mach_task_self(), &at, n, VM_FLAGS_FIXED)) { at = 0; if (vm_allocate(mach_task_self(), &at, n, VM_FLAGS_ANYWHERE)) { bad("no memory"); return; } }
        memset((void *)at, (int)r + 1, n); id<MTLBuffer> b = [dev newBufferWithBytesNoCopy:(void *)at length:n options:0 deallocator:nil]; NEED(b);
        const bool part = r % 3 == 2; freed_at = part ? at + n / 2 : at; freed_n = part ? n / 2 : n; freed_go = 0; pthread_t t;   /* every third round only the second half is freed */
        if (pthread_create(&t, NULL, freed_free, (void *)(uintptr_t)(r * 37 % 97 * 20000))) { bad("no thread"); return; }   /* 0 to 2 ms after */
        freed_go = 1; [b release]; pthread_join(t, NULL);
        if (r % 8 == 7) usleep(150000); if (part) { const uint8_t *m = (const uint8_t *)at; for (vm_size_t i = 0; i < n / 2; i += 997) if (m[i] != (uint8_t)(r + 1)) { lost++; break; } }
        if (r % 8 == 7 && came_back(freed_at, freed_n, (uint8_t)(r + 1)) == 1) back++;
        if (part) vm_deallocate(mach_task_self(), at, n / 2);
    }
    if (back || lost) bad("freed memory came back %u times, kept memory lost its bytes %u times", back, lost);
    /* a second buffer over the same memory right after the first, and memory the app keeps: ordinary again after a while */
    vm_address_t at = 0; if (vm_allocate(mach_task_self(), &at, n, VM_FLAGS_ANYWHERE)) { bad("no memory"); return; } memset((void *)at, 0x31, n);
    for (unsigned i = 0; i < 3; i++) { id<MTLBuffer> b = [dev newBufferWithBytesNoCopy:(void *)at length:n options:0 deallocator:nil]; if (!b) { bad("no buffer %u over the same memory", i); break; } ((uint8_t *)at)[i * page] = (uint8_t)(0x40 + i); [b release]; }
    usleep(200000); const uint8_t *m = (const uint8_t *)at; if (m[0] != 0x40 || m[page] != 0x41 || m[2 * page] != 0x42 || m[3 * page] != 0x31 || m[n - 1] != 0x31) bad("the kept memory: %02x %02x %02x %02x", m[0], m[page], m[2 * page], m[n - 1]);
    vm_deallocate(mach_task_self(), at, n);
}
/* The address an app frees goes to the next buffer that is made. When the driver then gives the app's memory back, that buffer must stay where it is:
 * what is written to it has to reach the GPU. And memory the app keeps has to become its own again, not stay a piece of graphics memory. */
static int share_mode(vm_address_t at) { vm_address_t s = at; vm_size_t n = 0; natural_t depth = 64; struct vm_region_submap_info_64 i; mach_msg_type_number_t c = VM_REGION_SUBMAP_INFO_COUNT_64; return vm_region_recurse_64(mach_task_self(), &s, &n, &depth, (vm_region_recurse_info_t)&i, &c) == KERN_SUCCESS && s <= at ? i.share_mode : -1; }
static bool private_mode(int m) { return m == SM_PRIVATE || m == SM_COW || m == SM_PRIVATE_ALIASED; }
static void t_reuse(void)
{
    const vm_size_t n = 5u << 20; enum { rounds = 10 }; id<MTLBuffer> kept[rounds]; unsigned there = 0, wrong = 0; id<MTLBuffer> o = [[dev newBufferWithLength:n options:0] autorelease]; NEED(o);
    for (unsigned r = 0; r < rounds; r++) @autoreleasepool {
        vm_address_t at = 0; if (vm_allocate(mach_task_self(), &at, n, VM_FLAGS_ANYWHERE)) { bad("no memory"); return; } memset((void *)at, 0x11, n);
        id<MTLBuffer> b = [dev newBufferWithBytesNoCopy:(void *)at length:n options:0 deallocator:nil]; NEED(b); [b release]; vm_deallocate(mach_task_self(), at, n);
        kept[r] = [dev newBufferWithLength:n options:0]; NEED(kept[r]); const vm_address_t c = (vm_address_t)[kept[r] contents]; there += c < at + n && c + n > at;
    }
    usleep(400000);
    for (unsigned r = 0; r < rounds; r++) @autoreleasepool {
        uint32_t *m = [kept[r] contents]; for (vm_size_t i = 0; i < n / 4; i++) m[i] = (uint32_t)(i * 31 + r); copy(kept[r], 0, o, 0, n); wrong += memcmp(o.contents, m, n) != 0; [kept[r] release];
    }
    printf("     %u of %u new buffers lay where memory had been freed\n", there, rounds);
    if (!there) bad("no new buffer came to lie where memory had been freed: nothing tested"); if (wrong) bad("the GPU does not see what is written to %u of %u buffers", wrong, rounds);
    vm_address_t at = 0; if (vm_allocate(mach_task_self(), &at, n, VM_FLAGS_ANYWHERE)) { bad("no memory"); return; } memset((void *)at, 0x22, n); const int before = share_mode(at);
    id<MTLBuffer> b = [dev newBufferWithBytesNoCopy:(void *)at length:n options:0 deallocator:nil]; NEED(b); const int during = share_mode(at); [b release]; usleep(300000); const int after = share_mode(at);
    if (!private_mode(before) || private_mode(during) || !private_mode(after)) bad("kept memory: mode %d before, %d with the buffer, %d after it", before, during, after);
    const uint8_t *m = (const uint8_t *)at; if (m[0] != 0x22 || m[n / 2] != 0x22 || m[n - 1] != 0x22) bad("kept memory lost its bytes"); vm_deallocate(mach_task_self(), at, n);
}
static void t_memory(void)
{   /* a buffer over memory of our own, and a texture made of a buffer's bytes: each side has to see what the other writes */
    const size_t n = 4 * (size_t)getpagesize(); id<MTLBuffer> o = [[dev newBufferWithLength:n options:0] autorelease]; NEED(o);
    for (unsigned round = 0; round < 2; round++) {   /* with a deallocator and without */
        vm_address_t at = 0; if (vm_allocate(mach_task_self(), &at, n, VM_FLAGS_ANYWHERE)) { bad("no memory"); return; }
        uint8_t *m = (uint8_t *)at; for (size_t i = 0; i < n; i++) m[i] = (uint8_t)(i * 7 + i / 256); __block int gone = 0, last = 0;
        id<MTLBuffer> b = [dev newBufferWithBytesNoCopy:m length:n options:0 deallocator:round ? nil : ^(void *p, NSUInteger l) { gone = p == m && l == n; last = m[4100]; }]; NEED(b); if (b.contents != m || b.length != n) bad("contents %p, not %p", b.contents, m);
        m[3] = 99; m[n - 1] = 77; copy(b, 0, o, 0, n); if (memcmp(o.contents, m, n) || m[3] != 99) bad("the GPU does not see what the app writes");
        memset(o.contents, 0x5a, n); copy(o, 0, b, 4096, 4096); if (m[4095] == 0x5a || m[4096] != 0x5a || m[8191] != 0x5a) bad("the app does not see what the GPU writes: %02x %02x", m[4096], m[8191]);
        [b release]; for (unsigned w = 0; w < 100 && !round && !gone; w++) usleep(5000); /* the driver lets go of it when it hears of the end */ if (!round && (!gone || last != 0x5a)) bad("the deallocator: %d, byte %02x", gone, last);
        copy(o, 0, o, 8192, 16); m[4097] = 1; if (m[4096] != 0x5a || m[3] != 99) bad("the memory lost its contents with the buffer"); vm_deallocate(mach_task_self(), at, n);
    }
    @autoreleasepool {
        id<MTLBuffer> c = [[dev newBufferWithLength:4096 options:0] autorelease]; NEED(c); uint8_t *m = c.contents; for (unsigned i = 0; i < 4096; i++) m[i] = (uint8_t)(i * 5 + i / 100);
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:12 height:16 mipmapped:NO]; d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        id<MTLTexture> t = [[c newTextureWithDescriptor:d offset:256 bytesPerRow:64] autorelease]; NEED(t); if (t.buffer != c || t.bufferOffset != 256 || t.bufferBytesPerRow != 64) bad("the texture does not name its buffer");
        for (unsigned round = 0; round < 2; round++) { m[256 + 5 * 64 + 9] ^= 0xff;
            id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder]; [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(12, 16, 1) toBuffer:o destinationOffset:0 destinationBytesPerRow:64 destinationBytesPerImage:0]; [e endEncoding]; end(cb);
            for (unsigned y = 0; y < 16; y++) if (memcmp((uint8_t *)o.contents + y * 64, m + 256 + y * 64, 48)) { bad("round %u: row %u of the texture is not the buffer's", round, y); break; } }
        const uint8_t beside = m[256 + 48]; id<MTLCommandBuffer> cb = [queue commandBuffer]; [[cb renderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 1, 0, 1))] endEncoding]; end(cb);
        if (m[256] != 0 || m[257] != 255 || m[256 + 15 * 64 + 45] != 255) bad("the buffer does not have what was drawn: %u %u %u", m[256], m[257], m[256 + 15 * 64 + 45]); if (m[256 + 48] != beside) printf("     (drawing also writes beside the rows)\n");
    }
}
static unsigned audit_methods(id o, Protocol *p, NSMutableSet *seen)
{
    unsigned n = 0, missing = 0, np = 0; if (!p || [seen containsObject:@(protocol_getName(p))] || !strcmp(protocol_getName(p), "NSObject")) return 0; [seen addObject:@(protocol_getName(p))];
    for (int required = 1; required >= 0; required--) { struct objc_method_description *m = protocol_copyMethodDescriptionList(p, required, YES, &n); for (unsigned i = 0; i < n; i++) if (![o respondsToSelector:m[i].name]) { printf("     %s %s: %s%s\n", object_getClassName(o), protocol_getName(p), sel_getName(m[i].name), required ? "" : " (optional)"); missing += required; } free(m); }
    Protocol **ps = (Protocol **)protocol_copyProtocolList(p, &np); for (unsigned i = 0; i < np; i++) missing += audit_methods(o, ps[i], seen); free(ps); return missing;
}
static void t_methods(void)
{
    id<MTLCommandBuffer> cb = [queue commandBuffer]; id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, 16, 1, 1); id<MTLBuffer> b = tri(0); id p = mkpipe(@"vs", @"fc", nil), k = [[dev newComputePipelineStateWithFunction:fn(@"ka") error:NULL] autorelease]; id<MTLRenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 0, 0, 1))]; [r endEncoding]; id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder]; [c endEncoding]; id<MTLBlitCommandEncoder> bl = [cb blitCommandEncoder]; [bl endEncoding]; id<MTLParallelRenderCommandEncoder> pe = [cb parallelRenderCommandEncoderWithDescriptor:pass(t, MTLClearColorMake(0, 0, 0, 1))]; [pe endEncoding]; end(cb);
    id sm = [[dev newSamplerStateWithDescriptor:[[[MTLSamplerDescriptor alloc] init] autorelease]] autorelease], ds = [[dev newDepthStencilStateWithDescriptor:[[[MTLDepthStencilDescriptor alloc] init] autorelease]] autorelease], ev = [[dev newSharedEvent] autorelease], fe = [[dev newFence] autorelease]; MTLHeapDescriptor *hd = [[[MTLHeapDescriptor alloc] init] autorelease]; hd.size = 65536; id he = [[dev newHeapWithDescriptor:hd] autorelease];
    const struct { id o; const char *p; } list[] = { { dev, "MTLDevice" }, { queue, "MTLCommandQueue" }, { cb, "MTLCommandBuffer" }, { r, "MTLRenderCommandEncoder" }, { c, "MTLComputeCommandEncoder" }, { bl, "MTLBlitCommandEncoder" }, { pe, "MTLParallelRenderCommandEncoder" }, { t, "MTLTexture" }, { b, "MTLBuffer" }, { p, "MTLRenderPipelineState" }, { k, "MTLComputePipelineState" }, { sm, "MTLSamplerState" }, { ds, "MTLDepthStencilState" }, { ev, "MTLSharedEvent" }, { fe, "MTLFence" }, { he, "MTLHeap" }, { lib, "MTLLibrary" }, { fn(@"vs"), "MTLFunction" } };
    unsigned missing = 0; for (unsigned i = 0; i < sizeof list / sizeof *list; i++) { if (!list[i].o) { bad("no object for %s", list[i].p); continue; } NSMutableSet *seen = [NSMutableSet set]; char spi[64]; missing += audit_methods(list[i].o, objc_getProtocol(list[i].p), seen); snprintf(spi, sizeof spi, "%sSPI", list[i].p); missing += audit_methods(list[i].o, objc_getProtocol(spi), seen); }
    printf("     %u required methods have no answer\n", missing);
}

/* What apps use on top of Metal: Apple's own shaders and engines, with this device handed to them */
static void t_surfaces(void)
{  /* images over IOSurfaces: the same size and smaller, written by the GPU, read by the GPU and by the processor */
    static const struct { MTLPixelFormat f; uint32_t code; unsigned bytes; } k[] = { { MTLPixelFormatRGBA16Float, 'RGhA', 8 }, { MTLPixelFormatBGRA8Unorm, 'BGRA', 4 }, { MTLPixelFormatRGBA8Unorm, 'BGRA', 4 }, { MTLPixelFormatR16Float, 'L00h', 2 }, { MTLPixelFormatR8Unorm, 'L008', 1 }, { MTLPixelFormatRGBA32Float, 'RGfA', 16 } };
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) for (unsigned small = 0; small < 2; small++) @autoreleasepool {
        const unsigned w = 128, h = 96, tw = small ? 90 : w, th = small ? 70 : h; char n[60]; snprintf(n, sizeof n, "format %lu %s", (unsigned long)k[i].f, small ? "smaller" : "whole");
        IOSurfaceRef s = IOSurfaceCreate((CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(w), (id)kIOSurfaceHeight: @(h), (id)kIOSurfaceBytesPerElement: @(k[i].bytes), (id)kIOSurfaceBytesPerRow: @(w * k[i].bytes), (id)kIOSurfacePixelFormat: @(k[i].code) }); NEED(s);
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:k[i].f width:tw height:th mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; id<MTLTexture> t = [[dev newTextureWithDescriptor:d iosurface:s plane:0] autorelease];
        if (!t) { bad("%s: no texture over the surface", n); CFRelease(s); continue; }
        MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor]; r.colorAttachments[0].texture = t; r.colorAttachments[0].loadAction = MTLLoadActionClear; r.colorAttachments[0].storeAction = MTLStoreActionStore; r.colorAttachments[0].clearColor = MTLClearColorMake(1, 0, 1, 1);
        id<MTLCommandBuffer> cb = [queue commandBuffer]; [[cb renderCommandEncoderWithDescriptor:r] endEncoding]; id<MTLBuffer> o = [[dev newBufferWithLength:w * h * 16 options:0] autorelease]; id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
        [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(tw, th, 1) toBuffer:o destinationOffset:0 destinationBytesPerRow:w * 16 destinationBytesPerImage:0]; [b endEncoding]; end(cb);
        uint8_t one[16] = { 0 }; const float f1 = 1; const uint16_t h1 = 0x3c00; switch (k[i].bytes) { case 8: memcpy(one, &h1, 2); memcpy(one + 4, &h1, 2); memcpy(one + 6, &h1, 2); break; case 4: one[0] = one[2] = one[3] = 255; break; case 2: memcpy(one, &h1, 2); break; case 1: one[0] = 255; break; default: memcpy(one, &f1, 4); memcpy(one + 8, &f1, 4); memcpy(one + 12, &f1, 4); }
        const uint8_t *g = o.contents; if (memcmp(g, one, k[i].bytes) || memcmp(g + (th - 1) * w * 16 + (tw - 1) * k[i].bytes, one, k[i].bytes)) bad("%s: the GPU reads %02x %02x %02x %02x", n, g[0], g[1], g[2], g[3]);
        IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL); const uint8_t *c = IOSurfaceGetBaseAddress(s); const size_t row = IOSurfaceGetBytesPerRow(s); if (memcmp(c, one, k[i].bytes) || memcmp(c + (th - 1) * row + (tw - 1) * k[i].bytes, one, k[i].bytes)) bad("%s: the processor reads %02x %02x %02x %02x", n, c[0], c[1], c[2], c[3]); if (small && !memcmp(c + (tw + 2) * k[i].bytes, one, k[i].bytes)) bad("%s: written beyond the image", n); IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL); CFRelease(s);
    }
}
static void t_mps(void)
{
    if (!MPSSupportsMTLDevice(dev)) { bad("MPS refuses this device"); return; }
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:32 height:32 mipmapped:NO]; d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    id<MTLTexture> s = [[dev newTextureWithDescriptor:d] autorelease], o = [[dev newTextureWithDescriptor:d] autorelease], z = [[dev newTextureWithDescriptor:d] autorelease]; uint32_t px[1024]; for (unsigned i = 0; i < 1024; i++) px[i] = i % 32 < 16 ? 0xffffffff : 0xff000000; NEED(s && o && z); [s replaceRegion:MTLRegionMake2D(0, 0, 32, 32) mipmapLevel:0 withBytes:px bytesPerRow:128];
    MPSImageGaussianBlur *b = [[[MPSImageGaussianBlur alloc] initWithDevice:dev sigma:3] autorelease]; b.edgeMode = MPSImageEdgeModeClamp; MPSImageBilinearScale *sc = [[[MPSImageBilinearScale alloc] initWithDevice:dev] autorelease]; NEED(b && sc);
    id<MTLCommandBuffer> cb = [queue commandBuffer]; [b encodeToCommandBuffer:cb sourceTexture:s destinationTexture:o]; [sc encodeToCommandBuffer:cb sourceTexture:s destinationTexture:z]; end(cb);
    is(o, 1, 16, 255, 255, 255, "blur, left"); is(o, 30, 16, 0, 0, 0, "blur, right"); uint8_t c[128]; [o getBytes:c bytesPerRow:128 fromRegion:MTLRegionMake2D(0, 16, 32, 1) mipmapLevel:0]; for (unsigned x = 1; x < 32; x++) if (c[x * 4] > c[x * 4 - 4]) { bad("the blur rises at %u", x); break; } if (c[60] < 110 || c[60] > 180 || c[64] < 75 || c[64] > 145) bad("the blur's middle: %u %u", c[60], c[64]);
    is(z, 4, 4, 255, 255, 255, "scale, left"); is(z, 28, 28, 0, 0, 0, "scale, right");
    const float a[4] = { 1, 2, 3, 4 }, e[4] = { 5, 6, 7, 8 }, want[4] = { 19, 22, 43, 50 }; MPSMatrixDescriptor *md = [MPSMatrixDescriptor matrixDescriptorWithRows:2 columns:2 rowBytes:[MPSMatrixDescriptor rowBytesFromColumns:2 dataType:MPSDataTypeFloat32] dataType:MPSDataTypeFloat32]; id<MTLBuffer> m[3];
    for (unsigned i = 0; i < 3; i++) { m[i] = [[dev newBufferWithLength:md.rowBytes * 2 options:0] autorelease]; NEED(m[i]); for (unsigned k = 0; k < 4 && i < 2; k++) ((float *)((char *)m[i].contents + k / 2 * md.rowBytes))[k % 2] = (i ? e : a)[k]; }
    MPSMatrixMultiplication *mm = [[[MPSMatrixMultiplication alloc] initWithDevice:dev resultRows:2 resultColumns:2 interiorColumns:2] autorelease]; NEED(mm); MPSMatrix *x[3]; for (unsigned i = 0; i < 3; i++) x[i] = [[[MPSMatrix alloc] initWithBuffer:m[i] descriptor:md] autorelease];
    cb = [queue commandBuffer]; [mm encodeToCommandBuffer:cb leftMatrix:x[0] rightMatrix:x[1] resultMatrix:x[2]]; end(cb); for (unsigned k = 0; k < 4; k++) { const float g = ((float *)((char *)m[2].contents + k / 2 * md.rowBytes))[k % 2]; if (fabsf(g - want[k]) > .01f) bad("matrix product %u: %g, wanted %g", k, g, want[k]); }
}
static void t_coreimage(void)
{
    CIContext *c = [CIContext contextWithMTLDevice:dev options:@{ kCIContextWorkingColorSpace: [NSNull null] }]; NEED(c); const CGRect all = CGRectMake(0, 0, 64, 64);
    CIImage *im = [[[CIImage imageWithColor:[CIColor colorWithRed:1 green:0 blue:0]] imageByCroppingToRect:CGRectMake(-64, -64, 96, 192)] imageByCompositingOverImage:[CIImage imageWithColor:[CIColor colorWithRed:0 green:0 blue:0]]];
    for (unsigned k = 0; k < 2; k++) {
        CIFilter *f = [CIFilter filterWithName:k ? @"CIColorInvert" : @"CIGaussianBlur"]; [f setValue:im forKey:kCIInputImageKey]; if (!k) [f setValue:@4 forKey:kCIInputRadiusKey]; NEED(f.outputImage); uint8_t px[64 * 64 * 4]; memset(px, 0x77, sizeof px);
        [c render:f.outputImage toBitmap:px rowBytes:256 bounds:all format:kCIFormatRGBA8 colorSpace:NULL]; const uint8_t *l = px + 32 * 256 + 4 * 4, *r = px + 32 * 256 + 60 * 4, *m = px + 32 * 256 + 32 * 4;
        if (k ? l[0] > 3 || l[1] < 252 || r[0] < 252 || r[2] < 252 : l[0] < 250 || l[1] > 3 || r[0] > 5 || m[0] < 90 || m[0] > 165) bad("%s: %u %u %u | %u | %u %u %u", k ? "invert" : "blur", l[0], l[1], l[2], m[0], r[0], r[1], r[2]);
    }
}
static void raw(id<MTLTexture> t, const char *name)
{
    const char *dir = getenv("MTLTEST_RAWDIR"); if (!dir) return; NSMutableData *d = [NSMutableData dataWithLength:t.width * t.height * 4]; [t getBytes:d.mutableBytes bytesPerRow:t.width * 4 fromRegion:MTLRegionMake2D(0, 0, t.width, t.height) mipmapLevel:0]; [d writeToFile:[NSString stringWithFormat:@"%s/%s-%lux%lu.rgba", dir, name, (unsigned long)t.width, (unsigned long)t.height] atomically:NO];
}
static unsigned shades(id<MTLTexture> t) { NSMutableSet *s = [NSMutableSet set]; for (NSUInteger i = 0; i < 4096; i++) { uint32_t c = 0; [t getBytes:&c bytesPerRow:4 fromRegion:MTLRegionMake2D((i % 64) * t.width / 64, (i / 64) * t.height / 64, 1, 1) mipmapLevel:0]; [s addObject:@(c & 0xf8f8f8)]; } return (unsigned)s.count; }
static CGColorRef colour(CGFloat r, CGFloat g, CGFloat b) { CGColorSpaceRef s = CGColorSpaceCreateDeviceRGB(); const CGFloat v[4] = { r, g, b, 1 }; CGColorRef c = CGColorCreate(s, v); CGColorSpaceRelease(s); return (CGColorRef)[(id)c autorelease]; }
static void t_scenekit(void)
{
    enum { SIZE = 512 }; SCNScene *sc = [SCNScene scene]; SCNNode *(^add)(SCNGeometry *, CGColorRef, float, float, float) = ^(SCNGeometry *g, CGColorRef c, float x, float y, float z) { g.firstMaterial.diffuse.contents = (id)c; SCNNode *n = [SCNNode nodeWithGeometry:g]; n.position = SCNVector3Make(x, y, z); [sc.rootNode addChildNode:n]; return n; };
    SCNNode *box = add([SCNBox boxWithWidth:2 height:2 length:2 chamferRadius:.2], colour(.9, .1, .1), 0, 1, 0); add([SCNSphere sphereWithRadius:.8], colour(.1, .3, .9), 2.2, .8, .5).geometry.firstMaterial.specular.contents = (id)colour(1, 1, 1); add([SCNTorus torusWithRingRadius:.8 pipeRadius:.25], colour(.1, .8, .2), -2.3, .6, .5).geometry.firstMaterial.lightingModelName = SCNLightingModelPhysicallyBased;
    SCNNode *floor = add([SCNPlane planeWithWidth:12 height:12], colour(.8, .8, .8), 0, 0, 0); floor.eulerAngles = SCNVector3Make(-M_PI_2, 0, 0); SCNNode *sun = [SCNNode node], *amb = [SCNNode node], *cam = [SCNNode node]; sun.light = [SCNLight light]; sun.light.type = SCNLightTypeDirectional; sun.light.castsShadow = YES; sun.position = SCNVector3Make(3, 8, 4); [sun lookAt:SCNVector3Make(0, 0, 0)]; [sc.rootNode addChildNode:sun]; amb.light = [SCNLight light]; amb.light.type = SCNLightTypeAmbient; amb.light.intensity = 250; [sc.rootNode addChildNode:amb]; cam.camera = [SCNCamera camera]; cam.position = SCNVector3Make(0, 4, 8); [cam lookAt:SCNVector3Make(0, .7, 0)]; [sc.rootNode addChildNode:cam];
    SCNRenderer *r = [SCNRenderer rendererWithDevice:dev options:nil]; NEED(r); r.scene = sc; r.pointOfView = cam; id<MTLTexture> t = tex(MTLPixelFormatRGBA8Unorm, SIZE, 1, 1), z = tex(MTLPixelFormatDepth32Float, SIZE, 1, 1); NEED(t && z); double t0 = now(), first = 0; enum { FRAMES = 60 };
    for (unsigned f = 0; f < FRAMES; f++) @autoreleasepool { box.eulerAngles = SCNVector3Make(0, .6 + f * .01, 0); MTLRenderPassDescriptor *d = pass(t, MTLClearColorMake(.2, .3, .4, 1)); d.depthAttachment.texture = z; d.depthAttachment.loadAction = MTLLoadActionClear; d.depthAttachment.clearDepth = 1; d.depthAttachment.storeAction = MTLStoreActionDontCare; id<MTLCommandBuffer> cb = [queue commandBuffer]; [r renderAtTime:f / 60. viewport:CGRectMake(0, 0, SIZE, SIZE) commandBuffer:cb passDescriptor:d]; end(cb); if (!f) { first = now() - t0; t0 = now(); } }
    printf("     first frame %.0f ms, then %.1f frames/s, %u shades\n", first * 1000, (FRAMES - 1) / (now() - t0), shades(t)); raw(t, "scenekit"); uint8_t c[4]; [t getBytes:c bytesPerRow:4 fromRegion:MTLRegionMake2D(SIZE / 2, SIZE / 2, 1, 1) mipmapLevel:0]; if (c[0] < 60 || c[0] < c[1] * 2 || c[0] < c[2] * 2) bad("the red box is %u %u %u", c[0], c[1], c[2]); if (shades(t) < 40) bad("only %u shades: no lighting", shades(t));
}
static void t_spritekit(void)
{
    enum { SIZE = 512 }; SKScene *sc = [SKScene sceneWithSize:CGSizeMake(SIZE, SIZE)]; Class col = objc_getClass("UIColor"); NEED(sc && col); id (^c)(CGFloat, CGFloat, CGFloat) = ^(CGFloat r, CGFloat g, CGFloat b) { return ((id (*)(id, SEL, CGFloat, CGFloat, CGFloat, CGFloat))objc_msgSend)(col, sel_registerName("colorWithRed:green:blue:alpha:"), r, g, b, 1.); };
    sc.backgroundColor = c(.1, .1, .3); SKSpriteNode *s = [SKSpriteNode spriteNodeWithColor:c(1, .5, 0) size:CGSizeMake(160, 160)]; s.position = CGPointMake(SIZE / 2, SIZE / 2); [sc addChild:s]; SKShapeNode *o = [SKShapeNode shapeNodeWithCircleOfRadius:60]; o.fillColor = c(0, 1, .4); o.lineWidth = 4; o.position = CGPointMake(110, 110); [sc addChild:o]; SKSpriteNode *h = [SKSpriteNode spriteNodeWithColor:c(1, 1, 1) size:CGSizeMake(120, 120)]; h.position = CGPointMake(400, 400); h.shader = [SKShader shaderWithSource:@"void main() { gl_FragColor = vec4(v_tex_coord.x, v_tex_coord.y, 0.5 + 0.5 * sin(v_tex_coord.x * 20.0), 1.0); }"]; [sc addChild:h];
    SKRenderer *r = [SKRenderer rendererWithDevice:dev]; NEED(r); r.scene = sc; id<MTLTexture> t = tex(MTLPixelFormatBGRA8Unorm, SIZE, 1, 1), z = tex(MTLPixelFormatDepth32Float_Stencil8, SIZE, 1, 1); NEED(t && z); double t0 = now(), first = 0; enum { FRAMES = 60 };
    for (unsigned f = 0; f < FRAMES; f++) @autoreleasepool { s.zRotation = f * .02; [r updateAtTime:f / 60.]; MTLRenderPassDescriptor *d = pass(t, MTLClearColorMake(0, 0, 0, 1)); d.depthAttachment.texture = z; d.stencilAttachment.texture = z; d.depthAttachment.loadAction = d.stencilAttachment.loadAction = MTLLoadActionClear; id<MTLCommandBuffer> cb = [queue commandBuffer]; [r renderWithViewport:CGRectMake(0, 0, SIZE, SIZE) commandBuffer:cb renderPassDescriptor:d]; end(cb); if (!f) { first = now() - t0; t0 = now(); } }
    printf("     first frame %.0f ms, then %.1f frames/s, %u shades\n", first * 1000, (FRAMES - 1) / (now() - t0), shades(t)); raw(t, "spritekit-bgra"); is(t, SIZE / 2, SIZE / 2, 0, 128, 255, "sprite (blue first)"); is(t, 110, SIZE - 110, 102, 255, 0, "circle (blue first)"); if (shades(t) < 20) bad("only %u shades: the sprite's own shader did not run", shades(t));
}

static const struct { const char *name; void (*run)(void); } tests[] = { { "library", t_library }, { "raster", t_raster }, { "samples", t_samples }, { "samples-ways", t_samples_ways }, { "slots", t_slots }, { "webgl", t_webgl }, { "text", t_text }, { "vertex-texture", t_vertex_texture }, { "depth", t_depth }, { "clears", t_clears }, { "behind", t_behind }, { "corners", t_corners }, { "late", t_late }, { "layers", t_layers }, { "hidden", t_hidden }, { "canvas", t_canvas }, { "copies", t_copies }, { "visibility", t_visibility }, { "indirect", t_indirect }, { "views", t_views }, { "targets", t_targets }, { "events", t_events }, { "objects", t_objects }, { "reflection", t_reflection }, { "memory", t_memory }, { "half-read", t_half_read }, { "freed", t_freed }, { "reuse", t_reuse }, { "scene", t_scene }, { "methods", t_methods }, { "surfaces", t_surfaces }, { "mps", t_mps }, { "coreimage", t_coreimage }, { "scenekit", t_scenekit }, { "spritekit", t_spritekit } };
@interface NSObject (Port)
- (id)initWithAcceleratorPort:(io_service_t)port;
@end
int main(int n, char **a)
{
    @autoreleasepool {
        setvbuf(stdout, NULL, _IOLBF, 0); const char *bundle = NULL; int at = 1; if (n > 2 && !strcmp(a[1], "-b")) { bundle = a[2]; at = 3; } const char *only = n > at ? a[at] : NULL;
        if (bundle) {
            char path[1024]; snprintf(path, sizeof path, "%s/SweetNativeMetal", bundle); if (!dlopen(path, RTLD_NOW)) { printf("%s\n", dlerror()); return 2; } Class c = objc_getClass("SweetNativeMetalDevice"); io_iterator_t it = 0; io_service_t s = 0; const char *plugin = getenv("MTLTEST_SERVICE") ?: "AGXAccelerator";
            IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(plugin), &it); if (it) s = IOIteratorNext(it); if (!c || !s) { printf("class %p, service %s %x\n", (void *)c, plugin, s); return 2; } dev = [[c alloc] initWithAcceleratorPort:s];
            // what Metal's _MTLAddDevice does with a device it found itself: without it the lists of limits and families are missing
            for (unsigned i = 0; dev && i < 2; i++) ((void (*)(id, SEL))objc_msgSend)(dev, sel_registerName(i ? "initFeatureQueries" : "initLimits"));
        } else dev = MTLCreateSystemDefaultDevice();
        if (!dev) { puts("no device"); return 2; } printf("device %s, Apple2 %d Apple3 %d Apple4 %d Apple5 %d\n", dev.name.UTF8String, [dev supportsFamily:MTLGPUFamilyApple2], [dev supportsFamily:MTLGPUFamilyApple3], [dev supportsFamily:MTLGPUFamilyApple4], [dev supportsFamily:MTLGPUFamilyApple5]);
        queue = [dev newCommandQueue]; NSError *e = nil; const double t0 = now(); lib = [dev newLibraryWithSource:source options:nil error:&e]; printf("shader text %s in %.0f ms%s%s\n", lib ? "compiled" : "NOT compiled", (now() - t0) * 1000, e ? ": " : "", e ? e.localizedDescription.UTF8String : ""); if (!queue || !lib) return 2;
        for (unsigned i = 0; i < sizeof tests / sizeof *tests; i++) @autoreleasepool { if (only && strcmp(only, tests[i].name)) continue; test = tests[i].name; const unsigned f0 = failed; tests[i].run(); if (failed == f0) { passed++; printf("ok   %s\n", test); } }
        printf("%u passed, %u failures\n", passed, failed); return failed != 0;
    }
}
