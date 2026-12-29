/*
 * rometal.so — the unix half of ROMetal: executes the command streams
 * d3d9.dll records, straight onto Metal.
 *
 * It runs inside the client's own unix calls, on the client's thread, so
 * there is no locking: one thread records, the same thread executes. Metal's
 * completion handlers are the only other thread, and all they touch is the
 * completed-serial counter.
 *
 * Built x86_64 like the rest of Wine's unix side, so this too runs under
 * Rosetta. That is why the protocol is shaped the way it is: one call per
 * frame rather than per D3D9 call, and no per-draw work here beyond the Metal
 * calls themselves.
 *
 * Manual retain/release throughout (no ARC), so Metal objects can sit in
 * plain C tables.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

/* What the present asks of Wine's Metal view, an NSView, and its window,
   without linking AppKit: AppKit is in the process already, through winemac. */
@protocol romtl_view_scale
- (id)window;
- (CGFloat)backingScaleFactor;
@end
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rometal_protocol.h"
#include "ffp_metallib.h"

#if __has_feature(objc_arc)
#error "rometal_unix.m is written for manual retain/release"
#endif

typedef int32_t NTSTATUS_T;
typedef NTSTATUS_T (*unixlib_entry_t)(void *args);

#define GUEST_PTR(a) ((void *)(uintptr_t)(uint32_t)(a))

/* ---- logging ---------------------------------------------------------------- */

static int log_level = 1; /* 0 quiet, 1 warnings, 2 info, 3 debug */
static int stats_enabled;
/* Keep fullscreen frame pacing consistent. ROMETAL_COMPOSITED=0 lets
 * macOS choose between direct and composited presentation again. */
static int composited;
static int sync_mode; /* ROMETAL_SYNC=1: execute streams on the client's thread, as before */
/* ROMETAL_FRAME_CAP=N: at most N frames a second. The client draws a frame on
 * every pass of its main loop, while its world only moves on a ~62.5 Hz tick,
 * so above that most frames repeat the last one's state; a cap at 60 saves
 * that CPU and GPU work. 0, unset, is no cap: the display paces as before. */
static uint32_t frame_cap;
static int rename_disabled; /* ROMETAL_NO_RENAME=1: the old in-pass uploads, for comparison */
static int sharp_disabled; /* ROMETAL_SHARP=0: plain bilinear at a fractional scale, as before */
/* ROMETAL_RENDER_SCALE=N: the backbuffer and the targets its size are drawn
 * at N times the client's resolution. Everything on the wire stays in the
 * client's pixels; the scale is applied where pixels meet Metal: viewports,
 * scissor rects, render-pass sizes, copies, uploads and readbacks. */
static uint32_t render_scale = 1;
/* ROMETAL_UPSCALER: how a frame shown at more pixels than it has (1x on a
 * Retina screen) is upscaled, instead of nearest's 2x2 blocks. xbr redraws
 * the diagonal and curved edges of pixel art, smoothly; mmpx and scale2x
 * move whole sub-pixels to a neighbour's colour, keeping the art's palette
 * and hard edges (MMPX with rules that protect outlines and text). */
enum { UPSCALE_NEAREST, UPSCALE_XBR, UPSCALE_MMPX, UPSCALE_SCALE2X };
static int upscaler = UPSCALE_NEAREST;
/* ROMETAL_SPRITES=mmpx|xbr: sprite upscaling. The client draws each
 * character's sprites into a render target of its own and that onto the
 * frame, scaled by the camera's zoom and filtered, so by the time there is a
 * frame a sprite's pixels are soft blobs no frame filter can find edges in.
 * Instead, every texture drawn into a render target other than the
 * backbuffer (a sprite) is drawn from a copy upscaled 2x with MMPX or xBR,
 * and those targets are drawn at render_scale like the backbuffer, so the
 * detail reaches the screen. Off at a render scale of 1, which has no pixels
 * to show the detail in. Text and the interface,
 * drawn straight onto the backbuffer, are left alone. */
enum { SPRITES_OFF, SPRITES_MMPX, SPRITES_XBR };
static int sprite_upscaler = SPRITES_OFF;
/* ROMETAL_AA=fxaa: FXAA on the 3D scene, not the interface. See
 * find_aa_point. */
static int scene_aa;
static int sharp_texels_disabled; /* ROMETAL_SHARP_TEXELS=0: sample the client's 2D art as it asks, even if it blurs */

static void rlog(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void rlog(int level, const char *fmt, ...)
{
    if (level > log_level) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fprintf(stderr, "rometal: %s\n", buf);
}

#define WARN(...)  rlog(1, __VA_ARGS__)
#define INFO(...)  rlog(2, __VA_ARGS__)
#define DEBUG(...) rlog(3, __VA_ARGS__)

/* Warn about something once per process, not once per draw. */
#define WARN_ONCE(...) do { static int once_; if (!once_) { once_ = 1; WARN(__VA_ARGS__); } } while (0)

/* ---- the device ------------------------------------------------------------ */

static id<MTLDevice> device;
static id<MTLCommandQueue> queue;
static id<MTLLibrary> library;
static id<MTLFunction> fn_ffp_vs, fn_ffp_fs, fn_blit_vs, fn_blit_fs, fn_clear_vs, fn_clear_fs, fn_present_sharp_fs, fn_present_xbr_fs, fn_xbr_analyze_fs,
                           fn_present_subpixel_fs, fn_mmpx_analyze_fs, fn_scale2x_analyze_fs,
                           fn_fxaa_fs;
static id<MTLTexture> dummy_texture;
static id<MTLSamplerState> blit_sampler_linear, blit_sampler_nearest;
static dispatch_semaphore_t frames_in_flight;

/* Serial of the command buffer being recorded; everything below it has been
 * committed, and completed_serial says how much of that the GPU has finished. */
static uint64_t current_serial = 1;
static _Atomic uint64_t completed_serial;

/* ---- resources ---------------------------------------------------------------- */

typedef struct texture_slot {
    id<MTLTexture> texture;   /* storage, what render passes and blits use */
    id<MTLTexture> sampled;   /* what shaders sample: a swizzled view where the format needs one */
    uint32_t format;          /* ROMTL_FMT_* as the PE side writes it */
    uint32_t flags;
    uint32_t width, height, levels; /* in the client's pixels */
    uint32_t scale;           /* storage pixels per client pixel: render_scale for DISPLAY_SCALED, else 1 */
    /* Sprite upscaling: the texture at 2x through MMPX or xBR, for draws into
     * a sprite target, and which contents it was made from: valid while
     * upscaled_version == content_version + 1. Every write bumps the
     * content version. */
    id<MTLTexture> upscaled;
    uint32_t content_version, upscaled_version;
    uint64_t last_used;
    /* Serial of the command buffer whose GPU work last wrote the texture —
     * the main one (mip generation, a staged upload) or the upload one that
     * runs ahead of it. A renamed texture's copy runs in the upload command
     * buffer, before the main one, so it must not read what the main one
     * writes later. */
    uint64_t main_write;
    uint64_t pending_gpu_write;
} texture_slot;

typedef struct buffer_slot {
    id<MTLBuffer> buffer;
    uint32_t size;
    uint64_t last_used;
} buffer_slot;

typedef struct swapchain_slot {
    CAMetalLayer *layer;
    void *metal_view;  /* macdrv_metal_view */
    uint32_t hwnd;
    uint32_t width, height;
    int sync;
    int nearest;          // -1 until the first present decides
    double pixel_scale;   // screen pixels per point at that decision
    double view_w, view_h; // the layer's size in points at that decision
    uint32_t bb_w, bb_h;  // the backbuffer's size at that decision
    uint32_t bb_scale;    // and its storage scale
    id<MTLTexture> xbr_corners; // an upscaler's per-pixel decisions, the backbuffer's size
} swapchain_slot;

static texture_slot *textures;
static uint32_t texture_cap;
static buffer_slot *buffers;
static uint32_t buffer_cap;
static swapchain_slot *swapchains;
static uint32_t swapchain_cap;

static void *grow(void *array, uint32_t *cap, uint32_t need, size_t elem)
{
    if (need < *cap) return array;
    uint32_t n = *cap ? *cap : 256;
    while (n <= need) n *= 2;
    array = realloc(array, n * elem);
    memset((char *)array + (size_t)*cap * elem, 0, (size_t)(n - *cap) * elem);
    *cap = n;
    return array;
}

static texture_slot *get_texture(uint32_t id)
{
    if (!id || id >= texture_cap || !textures[id].texture) return NULL;
    return &textures[id];
}

static buffer_slot *get_buffer(uint32_t id)
{
    if (!id || id >= buffer_cap || !buffers[id].buffer) return NULL;
    return &buffers[id];
}

static int in_use(uint64_t last_used)
{
    return last_used > atomic_load_explicit(&completed_serial, memory_order_acquire);
}

/* ---- formats ------------------------------------------------------------------ */

static MTLPixelFormat storage_format(uint32_t fmt)
{
    switch (fmt) {
    case ROMTL_FMT_BGRA8: case ROMTL_FMT_BGRX8:
    case ROMTL_FMT_B5G6R5: case ROMTL_FMT_B5G5R5A1: case ROMTL_FMT_B5G5R5X1:
    case ROMTL_FMT_B4G4R4A4: case ROMTL_FMT_B4G4R4X4:
        return MTLPixelFormatBGRA8Unorm;
    case ROMTL_FMT_RGBA8: case ROMTL_FMT_RGBX8: return MTLPixelFormatRGBA8Unorm;
    case ROMTL_FMT_A8: return MTLPixelFormatA8Unorm;
    case ROMTL_FMT_L8: return MTLPixelFormatR8Unorm;
    case ROMTL_FMT_A8L8: return MTLPixelFormatRG8Unorm;
    case ROMTL_FMT_DXT1: return MTLPixelFormatBC1_RGBA;
    case ROMTL_FMT_DXT3: return MTLPixelFormatBC2_RGBA;
    case ROMTL_FMT_DXT5: return MTLPixelFormatBC3_RGBA;
    case ROMTL_FMT_R32F: return MTLPixelFormatR32Float;
    case ROMTL_FMT_D16: return MTLPixelFormatDepth16Unorm;
    case ROMTL_FMT_D24S8: return MTLPixelFormatDepth32Float_Stencil8;
    case ROMTL_FMT_D32F: return MTLPixelFormatDepth32Float;
    default: return MTLPixelFormatInvalid;
    }
}

static int is_block_format(uint32_t fmt)
{
    return fmt == ROMTL_FMT_DXT1 || fmt == ROMTL_FMT_DXT3 || fmt == ROMTL_FMT_DXT5;
}

static int is_depth_format(uint32_t fmt)
{
    return fmt == ROMTL_FMT_D16 || fmt == ROMTL_FMT_D24S8 || fmt == ROMTL_FMT_D32F;
}

static int has_stencil(MTLPixelFormat f)
{
    return f == MTLPixelFormatDepth32Float_Stencil8 || f == MTLPixelFormatStencil8;
}

/* Bytes per pixel of the storage format, for uploads and readbacks;
 * for block formats, bytes per 4x4 block. */
static uint32_t storage_bpp(uint32_t fmt)
{
    switch (storage_format(fmt)) {
    case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatR32Float: return 4;
    case MTLPixelFormatA8Unorm: case MTLPixelFormatR8Unorm: return 1;
    case MTLPixelFormatRG8Unorm: return 2;
    case MTLPixelFormatBC1_RGBA: return 8;
    case MTLPixelFormatBC2_RGBA: case MTLPixelFormatBC3_RGBA: return 16;
    case MTLPixelFormatDepth16Unorm: return 2;
    case MTLPixelFormatDepth32Float: return 4;
    default: return 4;
    }
}

/* Bytes per pixel the PE side sends. */
static uint32_t wire_bpp(uint32_t fmt)
{
    switch (fmt) {
    case ROMTL_FMT_B5G6R5: case ROMTL_FMT_B5G5R5A1: case ROMTL_FMT_B5G5R5X1:
    case ROMTL_FMT_B4G4R4A4: case ROMTL_FMT_B4G4R4X4:
        return 2;
    default:
        return storage_bpp(fmt);
    }
}

static MTLTextureSwizzleChannels swizzle_for(uint32_t fmt, int *needs)
{
    MTLTextureSwizzleChannels s = MTLTextureSwizzleChannelsMake(
        MTLTextureSwizzleRed, MTLTextureSwizzleGreen, MTLTextureSwizzleBlue, MTLTextureSwizzleAlpha);
    *needs = 1;
    switch (fmt) {
    case ROMTL_FMT_BGRX8: case ROMTL_FMT_RGBX8: case ROMTL_FMT_B5G5R5X1: case ROMTL_FMT_B4G4R4X4:
        s.alpha = MTLTextureSwizzleOne; break;
    case ROMTL_FMT_L8:
        s = MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleRed,
                                          MTLTextureSwizzleRed, MTLTextureSwizzleOne); break;
    case ROMTL_FMT_A8L8:
        s = MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleRed,
                                          MTLTextureSwizzleRed, MTLTextureSwizzleGreen); break;
    case ROMTL_FMT_R32F:
        s = MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleOne,
                                          MTLTextureSwizzleOne, MTLTextureSwizzleOne); break;
    default:
        *needs = 0; break;
    }
    return s;
}

/* Widens one row of a 16-bit D3D format to BGRA8. */
static void convert_row_16(uint32_t fmt, const uint16_t *src, uint8_t *dst, uint32_t width)
{
    for (uint32_t x = 0; x < width; ++x) {
        uint16_t p = src[x];
        uint8_t r, g, b, a;
        switch (fmt) {
        case ROMTL_FMT_B5G6R5:
            r = (p >> 11) & 0x1f; g = (p >> 5) & 0x3f; b = p & 0x1f;
            r = (r << 3) | (r >> 2); g = (g << 2) | (g >> 4); b = (b << 3) | (b >> 2); a = 0xff;
            break;
        case ROMTL_FMT_B5G5R5A1: case ROMTL_FMT_B5G5R5X1:
            r = (p >> 10) & 0x1f; g = (p >> 5) & 0x1f; b = p & 0x1f;
            r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
            a = (fmt == ROMTL_FMT_B5G5R5X1 || (p & 0x8000)) ? 0xff : 0;
            break;
        default: /* 4444 */
            a = (p >> 12) & 0xf; r = (p >> 8) & 0xf; g = (p >> 4) & 0xf; b = p & 0xf;
            a = (a << 4) | a; r = (r << 4) | r; g = (g << 4) | g; b = (b << 4) | b;
            if (fmt == ROMTL_FMT_B4G4R4X4) a = 0xff;
            break;
        }
        dst[x * 4 + 0] = b; dst[x * 4 + 1] = g; dst[x * 4 + 2] = r; dst[x * 4 + 3] = a;
    }
}

/* ---- the upload ring ---------------------------------------------------------- */

/*
 * Transient GPU-visible memory: UP vertices, generated indices, staging for
 * uploads into textures and buffers the GPU may still be reading. Chunks are
 * reused once the last command buffer that took memory from them completes.
 */
#define RING_CHUNK_SIZE (8u << 20)

typedef struct ring_chunk {
    id<MTLBuffer> buffer;
    uint8_t *base;
    uint32_t used;
    uint64_t last_serial;
} ring_chunk;

static ring_chunk *ring_chunks;
static uint32_t ring_count, ring_cap;
static int ring_current = -1;

typedef struct ring_alloc {
    id<MTLBuffer> buffer;
    uint8_t *cpu;
    uint32_t offset;
} ring_alloc;

static ring_alloc ring_allocate(uint32_t size, uint32_t align)
{
    ring_alloc r = { nil, NULL, 0 };
    if (size > RING_CHUNK_SIZE / 2) {
        /* Too big to share a chunk: a buffer of its own, kept alive by the
         * command buffer that uses it. */
        id<MTLBuffer> b = [device newBufferWithLength:size options:MTLResourceStorageModeShared];
        [b autorelease];
        r.buffer = b;
        r.cpu = (uint8_t *)[b contents];
        return r;
    }
    if (ring_current >= 0) {
        ring_chunk *c = &ring_chunks[ring_current];
        uint32_t off = (c->used + align - 1) & ~(align - 1);
        if (off + size <= RING_CHUNK_SIZE) {
            c->used = off + size;
            c->last_serial = current_serial;
            r.buffer = c->buffer; r.cpu = c->base + off; r.offset = off;
            return r;
        }
    }
    uint64_t done = atomic_load_explicit(&completed_serial, memory_order_acquire);
    int pick = -1;
    for (uint32_t i = 0; i < ring_count; ++i) {
        if ((int)i != ring_current && ring_chunks[i].last_serial <= done) { pick = (int)i; break; }
    }
    if (pick < 0) {
        ring_chunks = grow(ring_chunks, &ring_cap, ring_count, sizeof(*ring_chunks));
        ring_chunk *c = &ring_chunks[ring_count];
        c->buffer = [device newBufferWithLength:RING_CHUNK_SIZE options:MTLResourceStorageModeShared];
        c->base = (uint8_t *)[c->buffer contents];
        pick = (int)ring_count++;
        DEBUG("upload ring grew to %u chunks", ring_count);
    }
    ring_current = pick;
    ring_chunk *c = &ring_chunks[pick];
    c->used = size;
    c->last_serial = current_serial;
    r.buffer = c->buffer; r.cpu = c->base; r.offset = 0;
    return r;
}

/* ---- pipeline caches ------------------------------------------------------------ */

typedef struct pso_key {
    uint32_t kind;          /* 0 ffp, 1 clear, 2 blit, 3 sharp present, 4 xBR present, 5 xBR corners,
                               6 sub-pixel present, 7 MMPX analysis, 8 Scale2x analysis, 9 FXAA */
    uint32_t color_format;  /* MTLPixelFormat */
    uint32_t depth_format;
    uint32_t blend_enable;
    uint32_t src_rgb, dst_rgb, op_rgb, src_alpha, dst_alpha, op_alpha;
    uint32_t write_mask;
} pso_key;

typedef struct pso_entry {
    pso_key key;
    id<MTLRenderPipelineState> state;
} pso_entry;

static pso_entry *pso_cache;
static uint32_t pso_count, pso_cap;

static MTLBlendFactor blend_factor(uint32_t d3d, int alpha)
{
    switch (d3d) {
    case 1: return MTLBlendFactorZero;
    case 2: return MTLBlendFactorOne;
    case 3: return alpha ? MTLBlendFactorSourceAlpha : MTLBlendFactorSourceColor;
    case 4: return alpha ? MTLBlendFactorOneMinusSourceAlpha : MTLBlendFactorOneMinusSourceColor;
    case 5: return MTLBlendFactorSourceAlpha;
    case 6: return MTLBlendFactorOneMinusSourceAlpha;
    case 7: return MTLBlendFactorDestinationAlpha;
    case 8: return MTLBlendFactorOneMinusDestinationAlpha;
    case 9: return alpha ? MTLBlendFactorDestinationAlpha : MTLBlendFactorDestinationColor;
    case 10: return alpha ? MTLBlendFactorOneMinusDestinationAlpha : MTLBlendFactorOneMinusDestinationColor;
    case 11: return MTLBlendFactorSourceAlphaSaturated;
    case 12: return MTLBlendFactorSourceAlpha;           /* BOTHSRCALPHA, fixed up by the PE side */
    case 13: return MTLBlendFactorOneMinusSourceAlpha;   /* BOTHINVSRCALPHA */
    case 14: return alpha ? MTLBlendFactorBlendAlpha : MTLBlendFactorBlendColor;
    case 15: return alpha ? MTLBlendFactorOneMinusBlendAlpha : MTLBlendFactorOneMinusBlendColor;
    default: return MTLBlendFactorZero; /* invalid values, the client's 0 among them: ZERO, as DXVK does */
    }
}

static MTLBlendOperation blend_op(uint32_t d3d)
{
    switch (d3d) {
    case 2: return MTLBlendOperationSubtract;
    case 3: return MTLBlendOperationReverseSubtract;
    case 4: return MTLBlendOperationMin;
    case 5: return MTLBlendOperationMax;
    default: return MTLBlendOperationAdd;
    }
}

static MTLColorWriteMask write_mask(uint32_t d3d)
{
    MTLColorWriteMask m = MTLColorWriteMaskNone;
    if (d3d & 1) m |= MTLColorWriteMaskRed;
    if (d3d & 2) m |= MTLColorWriteMaskGreen;
    if (d3d & 4) m |= MTLColorWriteMaskBlue;
    if (d3d & 8) m |= MTLColorWriteMaskAlpha;
    return m;
}

static id<MTLRenderPipelineState> get_pso(const pso_key *key)
{
    static uint32_t last = UINT32_MAX;
    if (last < pso_count && !memcmp(&pso_cache[last].key, key, sizeof(*key))) return pso_cache[last].state;
    for (uint32_t i = 0; i < pso_count; ++i) {
        if (!memcmp(&pso_cache[i].key, key, sizeof(*key))) { last = i; return pso_cache[i].state; }
    }

    MTLRenderPipelineDescriptor *d = [[MTLRenderPipelineDescriptor alloc] init];
    switch (key->kind) {
    case 0: d.vertexFunction = fn_ffp_vs; d.fragmentFunction = fn_ffp_fs; break;
    case 1: d.vertexFunction = fn_clear_vs; d.fragmentFunction = fn_clear_fs; break;
    case 3: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_present_sharp_fs; break;
    case 4: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_present_xbr_fs; break;
    case 5: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_xbr_analyze_fs; break;
    case 6: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_present_subpixel_fs; break;
    case 7: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_mmpx_analyze_fs; break;
    case 8: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_scale2x_analyze_fs; break;
    case 9: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_fxaa_fs; break;
    default: d.vertexFunction = fn_blit_vs; d.fragmentFunction = fn_blit_fs; break;
    }
    MTLRenderPipelineColorAttachmentDescriptor *ca = d.colorAttachments[0];
    ca.pixelFormat = (MTLPixelFormat)key->color_format;
    if (key->color_format != MTLPixelFormatInvalid) {
        ca.writeMask = write_mask(key->write_mask);
        ca.blendingEnabled = key->blend_enable ? YES : NO;
        if (key->blend_enable) {
            ca.sourceRGBBlendFactor = blend_factor(key->src_rgb, 0);
            ca.destinationRGBBlendFactor = blend_factor(key->dst_rgb, 0);
            ca.rgbBlendOperation = blend_op(key->op_rgb);
            ca.sourceAlphaBlendFactor = blend_factor(key->src_alpha, 1);
            ca.destinationAlphaBlendFactor = blend_factor(key->dst_alpha, 1);
            ca.alphaBlendOperation = blend_op(key->op_alpha);
        }
    }
    MTLPixelFormat df = (MTLPixelFormat)key->depth_format;
    if (df != MTLPixelFormatInvalid) {
        d.depthAttachmentPixelFormat = df;
        if (has_stencil(df)) d.stencilAttachmentPixelFormat = df;
    }
    d.inputPrimitiveTopology = MTLPrimitiveTopologyClassUnspecified;

    NSError *err = nil;
    id<MTLRenderPipelineState> state = [device newRenderPipelineStateWithDescriptor:d error:&err];
    [d release];
    if (!state) {
        WARN("pipeline creation failed: %s", err ? [[err localizedDescription] UTF8String] : "?");
        return nil;
    }
    pso_cache = grow(pso_cache, &pso_cap, pso_count, sizeof(*pso_cache));
    pso_cache[pso_count].key = *key;
    pso_cache[pso_count].state = state;
    last = pso_count++;
    INFO("pipeline %u: kind %u color %u depth %u blend %u (%u,%u,%u)", pso_count, key->kind,
         key->color_format, key->depth_format, key->blend_enable, key->src_rgb, key->dst_rgb, key->op_rgb);
    return state;
}

typedef struct dss_entry {
    romtl_cmd_set_depth_stencil key; /* header zeroed */
    uint32_t has_depth, has_stencil;
    id<MTLDepthStencilState> state;
} dss_entry;

static dss_entry *dss_cache;
static uint32_t dss_count, dss_cap;

static MTLCompareFunction compare_func(uint32_t d3d)
{
    switch (d3d) {
    case 1: return MTLCompareFunctionNever;
    case 2: return MTLCompareFunctionLess;
    case 3: return MTLCompareFunctionEqual;
    case 4: return MTLCompareFunctionLessEqual;
    case 5: return MTLCompareFunctionGreater;
    case 6: return MTLCompareFunctionNotEqual;
    case 7: return MTLCompareFunctionGreaterEqual;
    default: return MTLCompareFunctionAlways;
    }
}

static MTLStencilOperation stencil_op(uint32_t d3d)
{
    switch (d3d) {
    case 2: return MTLStencilOperationZero;
    case 3: return MTLStencilOperationReplace;
    case 4: return MTLStencilOperationIncrementClamp;
    case 5: return MTLStencilOperationDecrementClamp;
    case 6: return MTLStencilOperationInvert;
    case 7: return MTLStencilOperationIncrementWrap;
    case 8: return MTLStencilOperationDecrementWrap;
    default: return MTLStencilOperationKeep;
    }
}

static id<MTLDepthStencilState> get_dss(const romtl_cmd_set_depth_stencil *in, int has_depth, int has_stencil_)
{
    romtl_cmd_set_depth_stencil key = *in;
    memset(&key.hdr, 0, sizeof(key.hdr));
    key.stencil_ref = 0; /* dynamic state, not part of the object */
    if (!has_depth) { key.depth_enable = 0; key.depth_write = 0; key.depth_func = 0; }
    if (!has_stencil_) {
        key.stencil_enable = 0;
        key.two_sided = key.stencil_read_mask = key.stencil_write_mask = 0;
        key.front_func = key.front_fail = key.front_depth_fail = key.front_pass = 0;
        key.back_func = key.back_fail = key.back_depth_fail = key.back_pass = 0;
    }
    for (uint32_t i = 0; i < dss_count; ++i) {
        if (!memcmp(&dss_cache[i].key, &key, sizeof(key))) return dss_cache[i].state;
    }
    MTLDepthStencilDescriptor *d = [[MTLDepthStencilDescriptor alloc] init];
    if (key.depth_enable) {
        d.depthCompareFunction = compare_func(key.depth_func);
        d.depthWriteEnabled = key.depth_write ? YES : NO;
    } else {
        d.depthCompareFunction = MTLCompareFunctionAlways;
        d.depthWriteEnabled = NO;
    }
    if (key.stencil_enable) {
        MTLStencilDescriptor *f = [[MTLStencilDescriptor alloc] init];
        f.stencilCompareFunction = compare_func(key.front_func);
        f.stencilFailureOperation = stencil_op(key.front_fail);
        f.depthFailureOperation = stencil_op(key.front_depth_fail);
        f.depthStencilPassOperation = stencil_op(key.front_pass);
        f.readMask = key.stencil_read_mask;
        f.writeMask = key.stencil_write_mask;
        MTLStencilDescriptor *b = f;
        if (key.two_sided) {
            b = [[MTLStencilDescriptor alloc] init];
            b.stencilCompareFunction = compare_func(key.back_func);
            b.stencilFailureOperation = stencil_op(key.back_fail);
            b.depthFailureOperation = stencil_op(key.back_depth_fail);
            b.depthStencilPassOperation = stencil_op(key.back_pass);
            b.readMask = key.stencil_read_mask;
            b.writeMask = key.stencil_write_mask;
        }
        /* D3D9's front face is clockwise; the encoder's winding is set to
         * clockwise too, so Metal's front is D3D's front. */
        d.frontFaceStencil = f;
        d.backFaceStencil = b;
        if (b != f) [b release];
        [f release];
    }
    id<MTLDepthStencilState> state = [device newDepthStencilStateWithDescriptor:d];
    [d release];
    dss_cache = grow(dss_cache, &dss_cap, dss_count, sizeof(*dss_cache));
    dss_cache[dss_count].key = key;
    dss_cache[dss_count].state = state;
    dss_count++;
    return state;
}

typedef struct sampler_entry {
    romtl_cmd_set_sampler key; /* header and stage zeroed */
    id<MTLSamplerState> state;
} sampler_entry;

static sampler_entry *sampler_cache;
static uint32_t sampler_count, sampler_cap;

static MTLSamplerAddressMode address_mode(uint32_t d3d)
{
    switch (d3d) {
    case 2: return MTLSamplerAddressModeMirrorRepeat;
    case 3: return MTLSamplerAddressModeClampToEdge;
    case 4: return MTLSamplerAddressModeClampToBorderColor;
    case 5: return MTLSamplerAddressModeMirrorClampToEdge;
    default: return MTLSamplerAddressModeRepeat;
    }
}

static id<MTLSamplerState> get_sampler(const romtl_cmd_set_sampler *in)
{
    romtl_cmd_set_sampler key = *in;
    memset(&key.hdr, 0, sizeof(key.hdr));
    key.stage = 0;
    key.lod_bias = 0.0f; /* Metal samplers have no LOD bias */
    if (key.address_u != 4 && key.address_v != 4 && key.address_w != 4) key.border_color = 0;
    for (uint32_t i = 0; i < sampler_count; ++i) {
        if (!memcmp(&sampler_cache[i].key, &key, sizeof(key))) return sampler_cache[i].state;
    }
    MTLSamplerDescriptor *d = [[MTLSamplerDescriptor alloc] init];
    int aniso = key.min_filter == 3 || key.mag_filter == 3;
    d.minFilter = key.min_filter >= 2 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.magFilter = key.mag_filter >= 2 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    switch (key.mip_filter) {
    case 0: d.mipFilter = MTLSamplerMipFilterNotMipmapped; break;
    case 1: d.mipFilter = MTLSamplerMipFilterNearest; break;
    default: d.mipFilter = MTLSamplerMipFilterLinear; break;
    }
    if (aniso && key.max_anisotropy > 1) d.maxAnisotropy = key.max_anisotropy > 16 ? 16 : key.max_anisotropy;
    d.sAddressMode = address_mode(key.address_u);
    d.tAddressMode = address_mode(key.address_v);
    d.rAddressMode = address_mode(key.address_w);
    uint32_t bc = key.border_color;
    if ((bc >> 24) < 0x80) d.borderColor = MTLSamplerBorderColorTransparentBlack;
    else if ((bc & 0xffffff) >= 0x808080) d.borderColor = MTLSamplerBorderColorOpaqueWhite;
    else d.borderColor = MTLSamplerBorderColorOpaqueBlack;
    d.lodMinClamp = (float)key.max_mip_level;
    id<MTLSamplerState> state = [device newSamplerStateWithDescriptor:d];
    [d release];
    sampler_cache = grow(sampler_cache, &sampler_cap, sampler_count, sizeof(*sampler_cache));
    sampler_cache[sampler_count].key = key;
    sampler_cache[sampler_count].state = state;
    sampler_count++;
    return state;
}

/* ---- recording state ------------------------------------------------------------- */

static id<MTLCommandBuffer> cmdbuf;
static id<MTLRenderCommandEncoder> render;
static id<MTLBlitCommandEncoder> blit;
static int frame_slot_taken; /* holds a frames_in_flight slot for cmdbuf */

static uint32_t target_color, target_depth;  /* ids, as SET_TARGETS last named them */
static int depth_detached;                   /* the client unbound target_depth; see cmd_set_targets */
static uint32_t target_width, target_height; /* in the client's pixels */
static uint32_t target_scale = 1;            /* storage pixels per client pixel of the bound targets */
static MTLPixelFormat target_color_format, target_depth_format;

/* A clear that has not happened yet: the next pass on these targets starts
 * with it as its load action. */
static int pending_clear;
static uint32_t pending_clear_flags;
static MTLClearColor pending_clear_color;
static double pending_clear_depth;
static uint32_t pending_clear_stencil;

/* State as the PE side last set it. */
static romtl_cmd_set_blend st_blend;
static romtl_cmd_set_depth_stencil st_ds;
static romtl_cmd_set_raster st_raster;
static romtl_cmd_set_viewport st_viewport;
static romtl_cmd_set_scissor st_scissor;
static romtl_vs_transform st_xf;
static romtl_vs_fixed st_fixed;
static romtl_vs_lights st_lights;
static romtl_ps_constants st_ps;
static uint32_t st_texture[8];
static romtl_cmd_set_sampler st_sampler[8];
static uint32_t st_vb, st_vb_offset;
static uint32_t st_ib, st_ib_size;

/* What the open render encoder has been given, so unchanged state is not
 * sent again. Reset whenever a new encoder starts. */
enum {
    DIRTY_PSO = 1 << 0, DIRTY_DSS = 1 << 1, DIRTY_RASTER = 1 << 2, DIRTY_VIEWPORT = 1 << 3,
    DIRTY_SCISSOR = 1 << 4, DIRTY_XF = 1 << 5, DIRTY_FIXED = 1 << 6, DIRTY_LIGHTS = 1 << 7,
    DIRTY_PS = 1 << 8, DIRTY_TEXTURES = 1 << 9, DIRTY_SAMPLERS = 1 << 10, DIRTY_VB = 1 << 11,
    DIRTY_ALL = 0xfff
};
static uint32_t dirty = DIRTY_ALL;
static uint32_t dirty_texture_mask = 0xff, dirty_sampler_mask = 0xff;
static id<MTLRenderPipelineState> bound_pso;
static id<MTLBuffer> bound_vb_buffer;
static uint32_t bound_vb_offset;
static int encoder_has_draws;
static uint32_t bound_sharp_texels; /* what the encoder's pixel constants carry in sharp_texels */

/* Statistics, for ROMETAL_STATS. */
static struct {
    uint64_t draws, up_draws, frames, uploads_bytes, submits, encoders, ring_bytes;
    uint64_t up_direct, up_rename_whole, up_rename_copy, up_in_pass, up_new_textures;
    uint64_t breaks[8];
    uint64_t rt_versions;
    uint64_t depth_stores_skipped;
    uint64_t sprite_upscales;
    uint64_t aa_frames, aa_applied;
    double submit_seconds, wait_seconds; /* executing streams, and of that time blocked */
    double client_blocked_seconds;       /* the client's thread waiting inside submits */
    double capped_seconds;               /* of that, held back by the frame cap */
    double last_report;
} stats;

static double now_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

/* What render passes on each colour target look like, for ROMETAL_STATS:
 * how they start, how much they draw, and how much of the target they touch. */
typedef struct target_profile {
    uint32_t color_id;
    uint64_t passes, draws, full_clears, depth_clears, no_clear, partial_clears;
    int32_t min_x, min_y, max_x, max_y;
} target_profile;
static target_profile profiles[8];
static target_profile *current_profile;

static target_profile *profile_for(uint32_t color_id)
{
    int least = 0;
    for (int i = 0; i < 8; ++i) {
        if (profiles[i].passes && profiles[i].color_id == color_id) return &profiles[i];
        if (profiles[i].passes < profiles[least].passes) least = i;
    }
    target_profile *p = &profiles[least];
    memset(p, 0, sizeof(*p));
    p->color_id = color_id;
    p->min_x = p->min_y = INT32_MAX;
    p->max_x = p->max_y = INT32_MIN;
    return p;
}

static void profile_touch(int32_t l, int32_t t, int32_t r, int32_t b)
{
    target_profile *p = current_profile;
    if (!p) return;
    if (l < p->min_x) p->min_x = l;
    if (t < p->min_y) p->min_y = t;
    if (r > p->max_x) p->max_x = r;
    if (b > p->max_y) p->max_y = b;
}

/* Why the open render pass was ended, for ROMETAL_STATS: a pass costs a
 * load and a store of every attachment, so the reasons are what to chase. */
enum { BREAK_FRAME, BREAK_BLIT, BREAK_TARGETS, BREAK_CLEAR, BREAK_TEMP_TARGET, BREAK_COUNT };
static const char *const break_names[BREAK_COUNT] = { "frame end", "blit", "target change", "clear", "copy/fill" };

/*
 * Render-target passes moved ahead of the frame. The client draws each
 * character into one 1024x1024 target and then onto the backbuffer, about a
 * hundred times a frame, and every use starts with a full clear. Done in
 * place, that is two render passes per use, each storing and reloading the
 * backbuffer. Instead the backbuffer's pass is parked — left open — while
 * each use renders into a fresh copy of the target in the upload command
 * buffer, which runs before the frame's own; switching back resumes the
 * parked pass. Draws that came before a use keep the copy they sampled.
 */
static id<MTLCommandBuffer> upload_cmdbuf;
static id<MTLBlitCommandEncoder> upload_blit;
static id<MTLRenderCommandEncoder> rt_encoder; /* on upload_cmdbuf; active or idle-open */
static uint32_t rt_encoder_depth;               /* depth id it has attached, 0 for none */
static int rt_encoder_stencil;
/* Off unless ROMETAL_RT_VERSIONS=1. Measured on an M4 Max it takes the
 * client-shaped benchmark from 201 render passes a frame to 3 and leaves GPU
 * time where it was (3.67 ms in place, 3.86 ms moved ahead): each use costs
 * its fixed ~13 us either way, and the backbuffer reloads it saves are cheap
 * there. What it does cost is memory — a 1024x1024 copy per use, about a
 * hundred a frame, kept until the frame completes. Kept for measuring on
 * other GPUs, not on by default. */
static int rt_versions_disabled = 1;
static _Atomic uint64_t gpu_time_us;            /* GPU time of committed work, for ROMETAL_STATS */

static struct {
    id<MTLRenderCommandEncoder> encoder;
    uint32_t color, depth;
    MTLPixelFormat color_format, depth_format;
    uint32_t width, height, scale;
    int depth_detached, has_draws;
    uint32_t depth_id_attached;
    int stencil_attached;
} parked;

static void close_rt(int keep_depth, int keep_stencil)
{
    if (!rt_encoder) return;
    /* The depth buffer's store action was left open; now the next use, or
     * the lack of one, says whether its contents matter. */
    if (rt_encoder_depth) {
        [rt_encoder setDepthStoreAction:keep_depth ? MTLStoreActionStore : MTLStoreActionDontCare];
        if (rt_encoder_stencil)
            [rt_encoder setStencilStoreAction:keep_stencil ? MTLStoreActionStore : MTLStoreActionDontCare];
    }
    [rt_encoder endEncoding];
    if (render == rt_encoder) render = nil;
    [rt_encoder release];
    rt_encoder = nil;
    rt_encoder_depth = 0;
}

/*
 * Looking ahead in the stream being executed. A pass ending does not know
 * whether its depth buffer will be wanted again, but the rest of the frame
 * is usually right there in the stream: if the next use of that depth buffer
 * starts with a full clear, its contents never need writing out. The client
 * clears its character target's depth at every use, about a hundred times a
 * frame, and each skipped store is several megabytes not written.
 */
static const uint8_t *stream_next, *stream_end; /* NULL outside execute_stream */
static uint32_t render_depth_id;   /* depth attached to the open main encoder */
static int render_has_stencil;

static texture_slot *get_texture(uint32_t id);

/* Whether the next use of depth_id clears it whole before drawing:
 * bit 0 for depth, bit 1 for stencil. 0 when unknown. */
static int next_use_clears(uint32_t depth_id)
{
    const uint8_t *p = stream_next, *end = stream_end;
    if (!p || !depth_id) return 0;
    texture_slot *dt = get_texture(depth_id);
    if (!dt) return 0;
    int using_it = 0;
    while (p + sizeof(romtl_cmd) <= end) {
        const romtl_cmd *h = (const romtl_cmd *)p;
        if (h->size < sizeof(romtl_cmd) || p + h->size > end) return 0;
        switch (h->op) {
        case ROMTL_OP_SET_TARGETS:
            using_it = ((const romtl_cmd_set_targets *)h)->depth_id == depth_id;
            break;
        case ROMTL_OP_CLEAR:
            if (using_it) {
                const romtl_cmd_clear *c = (const void *)h;
                const int32_t *r = (const int32_t *)(c + 1);
                int whole = c->rect_count == 1 && r[0] <= 0 && r[1] <= 0 &&
                            r[2] >= (int32_t)dt->width && r[3] >= (int32_t)dt->height;
                if (!whole) return 0;
                return ((c->flags & ROMTL_CLEAR_DEPTH) ? 1 : 0) | ((c->flags & ROMTL_CLEAR_STENCIL) ? 2 : 0);
            }
            break;
        case ROMTL_OP_DRAW: case ROMTL_OP_DRAW_INDEXED: case ROMTL_OP_DRAW_UP: case ROMTL_OP_DRAW_INDEXED_UP:
            if (using_it) return 0;
            break;
        case ROMTL_OP_PRESENT:
            return 0; /* the next frame is not in this stream */
        default:
            break;
        }
        p += h->size;
    }
    return 0;
}

static void finish_main_encoder(id<MTLRenderCommandEncoder> e, uint32_t depth_id, int stencil)
{
    if (depth_id) {
        int clears = next_use_clears(depth_id);
        if (clears & 1) stats.depth_stores_skipped++;
        [e setDepthStoreAction:(clears & 1) ? MTLStoreActionDontCare : MTLStoreActionStore];
        if (stencil) [e setStencilStoreAction:(clears & 2) ? MTLStoreActionDontCare : MTLStoreActionStore];
    }
    [e endEncoding];
}

static void end_parked(int reason)
{
    if (!parked.encoder) return;
    stats.breaks[reason]++;
    finish_main_encoder(parked.encoder, parked.depth_id_attached, parked.stencil_attached);
    [parked.encoder release];
    parked.encoder = nil;
}

static void end_render_for(int reason)
{
    current_profile = NULL;
    if (render && render == rt_encoder) {
        close_rt(1, 1);
    } else if (render) {
        stats.breaks[reason]++;
        finish_main_encoder(render, render_depth_id, render_has_stencil);
        [render release];
        render = nil;
    }
    end_parked(reason);
}

static void end_blit(void)
{
    if (blit) {
        [blit endEncoding];
        [blit release];
        blit = nil;
    }
}

static void end_render(void) { end_render_for(BREAK_FRAME); }

static void end_encoders(void)
{
    end_render();
    end_blit();
}

static void ensure_cmdbuf(void)
{
    if (cmdbuf) return;
    if (!frame_slot_taken) {
        double w0 = stats_enabled ? now_seconds() : 0;
        dispatch_semaphore_wait(frames_in_flight, DISPATCH_TIME_FOREVER);
        if (stats_enabled) stats.wait_seconds += now_seconds() - w0;
        frame_slot_taken = 1;
    }
    /* Retained references, deliberately: a texture the client destroys
     * mid-frame has to outlive the GPU work that still reads it. */
    cmdbuf = [[queue commandBuffer] retain];
}

/*
 * Uploads into textures the GPU may still be reading, done without breaking
 * the frame's render pass: the texture gets new storage, filled here in a
 * command buffer of its own that is committed just ahead of the frame's.
 * Queue order puts its copies before every draw of the frame, and the draws
 * that came before the upload still hold the old storage.
 */
static void ensure_upload_cmdbuf(void)
{
    if (upload_cmdbuf) return;
    upload_cmdbuf = [[queue commandBuffer] retain];
    [upload_cmdbuf addCompletedHandler:^(id<MTLCommandBuffer> cb) {
        double t = cb.GPUEndTime - cb.GPUStartTime;
        if (t > 0) atomic_fetch_add(&gpu_time_us, (uint64_t)(t * 1e6));
    }];
}

static void end_upload_blit(void)
{
    if (!upload_blit) return;
    [upload_blit endEncoding];
    [upload_blit release];
    upload_blit = nil;
}

static id<MTLBlitCommandEncoder> ensure_upload_blit(void)
{
    if (!upload_blit) {
        /* One encoder at a time per command buffer: a render-target pass
         * waiting there ends here, keeping what it drew. */
        close_rt(1, 1);
        ensure_upload_cmdbuf();
        upload_blit = [[upload_cmdbuf blitCommandEncoder] retain];
    }
    return upload_blit;
}

static void commit_uploads(void)
{
    close_rt(1, 1);
    end_upload_blit();
    if (!upload_cmdbuf) return;
    [upload_cmdbuf commit];
    [upload_cmdbuf release];
    upload_cmdbuf = nil;
}

static void commit(int wait)
{
    end_encoders();
    /* Ahead of the frame's own command buffer, never after it. */
    commit_uploads();
    if (!cmdbuf) {
        if (wait) {
            /* Nothing recorded, but earlier frames may still be running. */
            id<MTLCommandBuffer> cb = [queue commandBuffer];
            [cb commit];
            [cb waitUntilCompleted];
        }
        return;
    }
    uint64_t serial = current_serial++;
    dispatch_semaphore_t sem = frames_in_flight;
    int release_slot = frame_slot_taken;
    frame_slot_taken = 0;
    [cmdbuf addCompletedHandler:^(id<MTLCommandBuffer> cb) {
        double t = cb.GPUEndTime - cb.GPUStartTime;
        if (t > 0) atomic_fetch_add(&gpu_time_us, (uint64_t)(t * 1e6));
        uint64_t prev = atomic_load(&completed_serial);
        while (prev < serial && !atomic_compare_exchange_weak(&completed_serial, &prev, serial)) {}
        if (release_slot) dispatch_semaphore_signal(sem);
    }];
    [cmdbuf commit];
    if (wait) [cmdbuf waitUntilCompleted];
    if (cmdbuf.status == MTLCommandBufferStatusError) {
        WARN("command buffer failed: %s", [[cmdbuf.error localizedDescription] UTF8String]);
    }
    [cmdbuf release];
    cmdbuf = nil;
    ring_current = -1; /* the next command buffer starts a fresh chunk */
}

static id<MTLBlitCommandEncoder> ensure_blit(void)
{
    if (blit) return blit;
    end_render_for(BREAK_BLIT);
    ensure_cmdbuf();
    blit = [[cmdbuf blitCommandEncoder] retain];
    return blit;
}

static void mark_used_texture(texture_slot *t) { if (t) t->last_used = current_serial; }

static texture_slot *get_texture(uint32_t id);
static id<MTLTexture> texture_like(const texture_slot *t);
static void retire_texture(const texture_slot *t, id<MTLTexture> tex, uint64_t free_after);
static void rebind_texture(uint32_t id);

/* Opens this use of a render target as a pass of its own on the upload
 * command buffer, into a fresh copy of the colour texture. */
static int open_versioned_target(texture_slot *ct, texture_slot *dt)
{
    if (rt_encoder) {
        /* The previous use's depth only has to be kept if this one reads it. */
        int same = dt && rt_encoder_depth == target_depth;
        close_rt(!(same && (pending_clear_flags & ROMTL_CLEAR_DEPTH)),
                 !(same && (pending_clear_flags & ROMTL_CLEAR_STENCIL)));
    }
    end_upload_blit();
    ensure_upload_cmdbuf();

    id<MTLTexture> fresh = texture_like(ct);
    if (!fresh) return 0;
    id<MTLTexture> old = ct->texture;
    uint64_t busy_until = ct->last_used > current_serial ? ct->last_used : current_serial;
    if (ct->sampled != old) {
        int swz;
        MTLTextureSwizzleChannels sw = swizzle_for(ct->format, &swz);
        [ct->sampled release];
        ct->sampled = [fresh newTextureViewWithPixelFormat:fresh.pixelFormat textureType:fresh.textureType
                       levels:NSMakeRange(0, fresh.mipmapLevelCount) slices:NSMakeRange(0, 1) swizzle:sw];
    } else {
        [ct->sampled release]; /* the second reference to old */
        ct->sampled = [fresh retain];
    }
    ct->texture = fresh;
    retire_texture(ct, old, busy_until);
    rebind_texture(target_color);
    ct->main_write = 0;
    ct->pending_gpu_write = current_serial;

    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = fresh;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].clearColor = pending_clear_color;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rt_encoder_depth = 0;
    rt_encoder_stencil = 0;
    if (dt) {
        MTLPixelFormat df = dt->texture.pixelFormat;
        rp.depthAttachment.texture = dt->texture;
        rp.depthAttachment.loadAction = (pending_clear_flags & ROMTL_CLEAR_DEPTH) ? MTLLoadActionClear : MTLLoadActionLoad;
        rp.depthAttachment.clearDepth = pending_clear_depth;
        rp.depthAttachment.storeAction = MTLStoreActionUnknown;
        if (has_stencil(df)) {
            rp.stencilAttachment.texture = dt->texture;
            rp.stencilAttachment.loadAction = (pending_clear_flags & ROMTL_CLEAR_STENCIL) ? MTLLoadActionClear : MTLLoadActionLoad;
            rp.stencilAttachment.clearStencil = pending_clear_stencil;
            rp.stencilAttachment.storeAction = MTLStoreActionUnknown;
            rt_encoder_stencil = 1;
        }
        rt_encoder_depth = target_depth;
        mark_used_texture(dt);
    }
    mark_used_texture(ct);
    if (stats_enabled) {
        current_profile = profile_for(target_color);
        current_profile->passes++;
        current_profile->full_clears++;
        if (pending_clear_flags & ROMTL_CLEAR_DEPTH) current_profile->depth_clears++;
    }
    pending_clear = 0;
    rp.renderTargetWidth = target_width * target_scale;
    rp.renderTargetHeight = target_height * target_scale;

    rt_encoder = [[upload_cmdbuf renderCommandEncoderWithDescriptor:rp] retain];
    [rt_encoder setFrontFacingWinding:MTLWindingClockwise];
    render = rt_encoder;
    dirty = DIRTY_ALL;
    dirty_texture_mask = dirty_sampler_mask = 0xff;
    bound_pso = nil;
    bound_vb_buffer = nil;
    encoder_has_draws = 0;
    stats.rt_versions++;
    return 1;
}

static int ensure_render(void)
{
    if (render) return 1;
    texture_slot *ct = get_texture(target_color);
    texture_slot *dt = depth_detached ? NULL : get_texture(target_depth);
    if (!ct && !dt) return 0;

    if (parked.encoder) {
        /* The backbuffer's pass is waiting. This use can go ahead of it if
         * it owes nothing to earlier contents (a full colour clear) and
         * touches nothing the parked pass uses. */
        int eligible = ct && (ct->flags & ROMTL_TEX_RENDER_TARGET) && target_color != parked.color &&
                       pending_clear && (pending_clear_flags & ROMTL_CLEAR_COLOR) &&
                       (!dt || target_depth != parked.depth);
        if (eligible && open_versioned_target(ct, dt)) return 1;
        end_parked(BREAK_TARGETS);
    }
    dt = get_texture(target_depth);

    end_blit();
    ensure_cmdbuf();

    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    if (ct) {
        rp.colorAttachments[0].texture = ct->texture;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        if (pending_clear && (pending_clear_flags & ROMTL_CLEAR_COLOR)) {
            rp.colorAttachments[0].loadAction = MTLLoadActionClear;
            rp.colorAttachments[0].clearColor = pending_clear_color;
        } else {
            rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
        }
        mark_used_texture(ct);
    }
    if (dt) {
        MTLPixelFormat df = dt->texture.pixelFormat;
        rp.depthAttachment.texture = dt->texture;
        /* Decided when the pass ends, from what comes next: finish_main_encoder. */
        rp.depthAttachment.storeAction = MTLStoreActionUnknown;
        if (pending_clear && (pending_clear_flags & ROMTL_CLEAR_DEPTH)) {
            rp.depthAttachment.loadAction = MTLLoadActionClear;
            rp.depthAttachment.clearDepth = pending_clear_depth;
        } else {
            rp.depthAttachment.loadAction = MTLLoadActionLoad;
        }
        if (has_stencil(df)) {
            rp.stencilAttachment.texture = dt->texture;
            rp.stencilAttachment.storeAction = MTLStoreActionUnknown;
            if (pending_clear && (pending_clear_flags & ROMTL_CLEAR_STENCIL)) {
                rp.stencilAttachment.loadAction = MTLLoadActionClear;
                rp.stencilAttachment.clearStencil = pending_clear_stencil;
            } else {
                rp.stencilAttachment.loadAction = MTLLoadActionLoad;
            }
        }
        mark_used_texture(dt);
    }
    if (stats_enabled) {
        current_profile = profile_for(target_color);
        current_profile->passes++;
        if (pending_clear && (pending_clear_flags & ROMTL_CLEAR_COLOR)) current_profile->full_clears++;
        else current_profile->no_clear++;
        if (pending_clear && (pending_clear_flags & ROMTL_CLEAR_DEPTH)) current_profile->depth_clears++;
    }
    pending_clear = 0;
    rp.renderTargetWidth = target_width * target_scale;
    rp.renderTargetHeight = target_height * target_scale;

    render = [[cmdbuf renderCommandEncoderWithDescriptor:rp] retain];
    [render setFrontFacingWinding:MTLWindingClockwise];
    render_depth_id = dt ? target_depth : 0;
    render_has_stencil = dt && has_stencil(dt->texture.pixelFormat);
    dirty = DIRTY_ALL;
    dirty_texture_mask = dirty_sampler_mask = 0xff;
    bound_pso = nil;
    bound_vb_buffer = nil;
    encoder_has_draws = 0;
    stats.encoders++;
    return 1;
}

/* ---- per-draw state application ------------------------------------------------ */

static void apply_viewport_scissor(void)
{
    if (dirty & DIRTY_VIEWPORT) {
        double k = target_scale;
        MTLViewport vp = { st_viewport.x * k, st_viewport.y * k, st_viewport.width * k, st_viewport.height * k,
                           st_viewport.min_z, st_viewport.max_z };
        if (vp.width <= 0 || vp.height <= 0) { vp.width = target_width * k; vp.height = target_height * k; }
        [render setViewport:vp];
    }
    if (dirty & DIRTY_SCISSOR) {
        int32_t l = st_scissor.left, t = st_scissor.top, r = st_scissor.right, b = st_scissor.bottom;
        if (l < 0) l = 0;
        if (t < 0) t = 0;
        if (r > (int32_t)target_width) r = target_width;
        if (b > (int32_t)target_height) b = target_height;
        MTLScissorRect sr;
        if (r <= l || b <= t) { sr.x = 0; sr.y = 0; sr.width = 0; sr.height = 0; }
        else { sr.x = l * target_scale; sr.y = t * target_scale; sr.width = (r - l) * target_scale; sr.height = (b - t) * target_scale; }
        [render setScissorRect:sr];
    }
    dirty &= ~(DIRTY_VIEWPORT | DIRTY_SCISSOR);
}

/* Whether the targets are one sprites are drawn into: a render target that
 * is not the backbuffer or its size. */
static int sprite_target(void)
{
    if (!sprite_upscaler) return 0;
    texture_slot *ct = get_texture(target_color);
    return ct && (ct->flags & ROMTL_TEX_RENDER_TARGET) && !(ct->flags & ROMTL_TEX_DISPLAY_SCALED);
}

static int sprite_upscalable(const texture_slot *t)
{
    return t && t->texture.textureType == MTLTextureType2D &&
           !(t->flags & (ROMTL_TEX_RENDER_TARGET | ROMTL_TEX_DEPTH_STENCIL)) &&
           !is_block_format(t->format) && !is_depth_format(t->format) &&
           t->width * 2 <= 16384 && t->height * 2 <= 16384;
}

/*
 * Makes t's upscaled copy from its current contents, on the upload command
 * buffer, which the GPU runs before the frame's own: an analysis pass into a
 * texture of choices, then the 2x draw. Always into new storage, since draws
 * already encoded may hold the previous copy.
 */
static void upscale_sprite_texture(texture_slot *t)
{
    close_rt(1, 1);
    end_upload_blit();
    ensure_upload_cmdbuf();
    uint32_t w = t->width, h = t->height;
    int xbr = sprite_upscaler == SPRITES_XBR;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR16Uint
                                                                                  width:w height:h mipmapped:NO];
    d.storageMode = MTLStorageModePrivate;
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> choices = [device newTextureWithDescriptor:d];
    MTLTextureDescriptor *ud = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                   width:w * 2 height:h * 2 mipmapped:NO];
    ud.storageMode = MTLStorageModePrivate;
    ud.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> up = [device newTextureWithDescriptor:ud];
    pso_key key;
    memset(&key, 0, sizeof(key));
    key.kind = xbr ? 5 : 7;
    key.color_format = MTLPixelFormatR16Uint;
    key.depth_format = MTLPixelFormatInvalid;
    key.write_mask = 0xf;
    id<MTLRenderPipelineState> analyze = get_pso(&key);
    key.kind = xbr ? 4 : 6;
    key.color_format = MTLPixelFormatBGRA8Unorm;
    id<MTLRenderPipelineState> draw = get_pso(&key);
    if (!choices || !up || !analyze || !draw) {
        [choices release];
        [up release];
        WARN_ONCE("sprite upscaling: could not make a %ux%u copy", w * 2, h * 2);
        t->upscaled_version = t->content_version + 1; /* do not retry every draw */
        [t->upscaled release];
        t->upscaled = nil;
        return;
    }
    float bc[8] = { -1, 1, 1, -1, 0, 0, 1, 1 };
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = choices;
    rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [upload_cmdbuf renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:analyze];
    [e setVertexBytes:bc length:sizeof(bc) atIndex:0];
    [e setFragmentTexture:t->sampled atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [e endEncoding];
    rp.colorAttachments[0].texture = up;
    e = [upload_cmdbuf renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:draw];
    [e setVertexBytes:bc length:sizeof(bc) atIndex:0];
    [e setFragmentTexture:t->sampled atIndex:0];
    [e setFragmentTexture:choices atIndex:1];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [e endEncoding];
    [choices release]; /* the command buffer holds it until it has run */
    [t->upscaled release];
    t->upscaled = up;
    t->upscaled_version = t->content_version + 1;
    mark_used_texture(t);
    static int logged_first;
    if (!logged_first++)
        INFO("sprite upscaling: %s, first texture %ux%u", xbr ? "xBR" : "MMPX", w, h);
    stats.sprite_upscales++;
}

/* Before a draw into a sprite target: brings the upscaled copies of the
 * textures about to be bound up to date. Not for contents the frame's own
 * command buffer wrote on the GPU, which the upload command buffer runs
 * ahead of: those draw from the original this time. */
static void prepare_sprite_textures(void)
{
    if (!(dirty & DIRTY_TEXTURES) || !sprite_target()) return;
    for (uint32_t s = 0; s < 8; ++s) {
        if (!(dirty_texture_mask & (1u << s))) continue;
        texture_slot *t = get_texture(st_texture[s]);
        if (sprite_upscalable(t) && t->upscaled_version != t->content_version + 1 && t->main_write != current_serial)
            upscale_sprite_texture(t);
    }
}

static int apply_draw_state(void)
{
    prepare_sprite_textures();
    if (!ensure_render()) return 0;

    if (dirty & DIRTY_PSO) {
        pso_key key;
        memset(&key, 0, sizeof(key));
        key.kind = 0;
        key.color_format = target_color_format;
        key.depth_format = target_depth_format;
        if (target_color_format != MTLPixelFormatInvalid) {
            key.blend_enable = st_blend.enable;
            if (st_blend.enable) {
                key.src_rgb = st_blend.src_rgb; key.dst_rgb = st_blend.dst_rgb; key.op_rgb = st_blend.op_rgb;
                key.src_alpha = st_blend.src_alpha; key.dst_alpha = st_blend.dst_alpha; key.op_alpha = st_blend.op_alpha;
            }
            key.write_mask = st_blend.write_mask;
        }
        id<MTLRenderPipelineState> pso = get_pso(&key);
        if (!pso) return 0;
        if (pso != bound_pso) { [render setRenderPipelineState:pso]; bound_pso = pso; }
        if (st_blend.enable) {
            uint32_t c = st_blend.blend_factor;
            [render setBlendColorRed:((c >> 16) & 0xff) / 255.0f green:((c >> 8) & 0xff) / 255.0f
                                blue:(c & 0xff) / 255.0f alpha:(c >> 24) / 255.0f];
        }
    }
    if (dirty & DIRTY_DSS) {
        int hd = target_depth_format != MTLPixelFormatInvalid && !depth_detached;
        int hs = has_stencil(target_depth_format) && !depth_detached;
        [render setDepthStencilState:get_dss(&st_ds, hd, hs)];
        if (hs) [render setStencilReferenceValue:st_ds.stencil_ref];
    }
    if (dirty & DIRTY_RASTER) {
        /* Front faces are clockwise, as in D3D9. CULL_CW culls clockwise
         * triangles, so it culls front faces here. */
        MTLCullMode cm = st_raster.cull == ROMTL_CULL_CW ? MTLCullModeFront
                       : st_raster.cull == ROMTL_CULL_CCW ? MTLCullModeBack : MTLCullModeNone;
        [render setCullMode:cm];
        [render setTriangleFillMode:st_raster.wireframe ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];
        [render setDepthBias:st_raster.depth_bias slopeScale:st_raster.slope_scale_bias clamp:0.0f];
    }
    apply_viewport_scissor();
    if (dirty & DIRTY_XF) {
        romtl_vs_transform xf = st_xf;
        xf.target_scale = (float)target_scale;
        [render setVertexBytes:&xf length:sizeof(xf) atIndex:1];
        /* Whether the pixel stage snaps 1:1 texels follows the RHW flag. */
        uint32_t sharp = (target_scale > 1 && (st_xf.flags & ROMTL_XF_RHW) && !sharp_texels_disabled) ? target_scale : 0;
        if (sharp != bound_sharp_texels) { bound_sharp_texels = sharp; dirty |= DIRTY_PS; }
    }
    if (dirty & DIRTY_FIXED) [render setVertexBytes:&st_fixed length:sizeof(st_fixed) atIndex:2];
    if (dirty & DIRTY_LIGHTS) [render setVertexBytes:&st_lights length:sizeof(st_lights) atIndex:3];
    if (dirty & DIRTY_PS) {
        romtl_ps_constants ps = st_ps;
        ps.sharp_texels = bound_sharp_texels;
        [render setFragmentBytes:&ps length:sizeof(ps) atIndex:0];
    }
    if (dirty & DIRTY_TEXTURES) {
        int sprites = sprite_target();
        for (uint32_t s = 0; s < 8; ++s) {
            if (!(dirty_texture_mask & (1u << s))) continue;
            texture_slot *t = get_texture(st_texture[s]);
            if (t && t->texture.textureType != MTLTextureType2D) t = NULL; /* cube maps: not sampled */
            id<MTLTexture> tex = t ? t->sampled : dummy_texture;
            if (sprites && t && t->upscaled && t->upscaled_version == t->content_version + 1) tex = t->upscaled;
            [render setFragmentTexture:tex atIndex:s];
            mark_used_texture(t);
        }
        dirty_texture_mask = 0;
    }
    if (dirty & DIRTY_SAMPLERS) {
        for (uint32_t s = 0; s < 8; ++s) {
            if (!(dirty_sampler_mask & (1u << s))) continue;
            [render setFragmentSamplerState:get_sampler(&st_sampler[s]) atIndex:s];
        }
        dirty_sampler_mask = 0;
    }
    dirty &= ~(DIRTY_PSO | DIRTY_DSS | DIRTY_RASTER | DIRTY_XF | DIRTY_FIXED | DIRTY_LIGHTS |
               DIRTY_PS | DIRTY_TEXTURES | DIRTY_SAMPLERS);
    if (current_profile) {
        current_profile->draws++;
        int32_t l = (int32_t)st_viewport.x, t = (int32_t)st_viewport.y;
        int32_t r = l + (int32_t)st_viewport.width, b = t + (int32_t)st_viewport.height;
        if (st_scissor.left > l) l = st_scissor.left;
        if (st_scissor.top > t) t = st_scissor.top;
        if (st_scissor.right < r) r = st_scissor.right;
        if (st_scissor.bottom < b) b = st_scissor.bottom;
        profile_touch(l, t, r, b);
    }
    return 1;
}

static void bind_vertex_buffer(id<MTLBuffer> buffer, uint32_t offset)
{
    if (buffer == bound_vb_buffer) {
        if (offset != bound_vb_offset) [render setVertexBufferOffset:offset atIndex:0];
    } else {
        [render setVertexBuffer:buffer offset:offset atIndex:0];
        bound_vb_buffer = buffer;
    }
    bound_vb_offset = offset;
}

static int metal_primitive(uint32_t d3d, MTLPrimitiveType *out)
{
    switch (d3d) {
    case 1: *out = MTLPrimitiveTypePoint; return 1;
    case 2: *out = MTLPrimitiveTypeLine; return 1;
    case 3: *out = MTLPrimitiveTypeLineStrip; return 1;
    case 4: *out = MTLPrimitiveTypeTriangle; return 1;
    case 5: *out = MTLPrimitiveTypeTriangleStrip; return 1;
    case 6: *out = MTLPrimitiveTypeTriangle; return 1; /* fans become lists */
    default: return 0;
    }
}

/* A fan of `count` vertices as a triangle list of 32-bit indices into the ring. */
static ring_alloc fan_indices(uint32_t count, const uint32_t *src_indices, uint32_t first, uint32_t *out_count)
{
    uint32_t tris = count >= 3 ? count - 2 : 0;
    ring_alloc r = ring_allocate(tris * 3 * 4 + 4, 4);
    uint32_t *dst = (uint32_t *)r.cpu;
    for (uint32_t i = 0; i < tris; ++i) {
        if (src_indices) {
            dst[i * 3 + 0] = src_indices[0];
            dst[i * 3 + 1] = src_indices[i + 1];
            dst[i * 3 + 2] = src_indices[i + 2];
        } else {
            dst[i * 3 + 0] = first;
            dst[i * 3 + 1] = first + i + 1;
            dst[i * 3 + 2] = first + i + 2;
        }
    }
    *out_count = tris * 3;
    return r;
}

/* ---- commands ---------------------------------------------------------------------- */

static void cmd_create_texture(const romtl_cmd_create_texture *c)
{
    textures = grow(textures, &texture_cap, c->id, sizeof(*textures));
    texture_slot *t = &textures[c->id];
    if (t->texture) { [t->sampled release]; [t->texture release]; [t->upscaled release]; memset(t, 0, sizeof(*t)); }

    MTLPixelFormat pf = storage_format(c->format);
    if (pf == MTLPixelFormatInvalid) { WARN("texture %u: unsupported format %u", c->id, c->format); return; }

    MTLTextureDescriptor *d = [[MTLTextureDescriptor alloc] init];
    d.textureType = (c->flags & ROMTL_TEX_CUBE) ? MTLTextureTypeCube : MTLTextureType2D;
    d.pixelFormat = pf;
    uint32_t scale = 1;
    if (!(c->flags & ROMTL_TEX_CUBE)) {
        if (c->flags & ROMTL_TEX_DISPLAY_SCALED) scale = render_scale;
        /* With sprite upscaling, the targets sprites are drawn into too —
         * every render target and depth buffer, so the ones the client pairs
         * still match. */
        else if (sprite_upscaler && (c->flags & (ROMTL_TEX_RENDER_TARGET | ROMTL_TEX_DEPTH_STENCIL))) scale = render_scale;
    }
    /* No bigger than Metal allows. The scale follows from the size alone, so
     * a backbuffer and its depth buffer still come out at the same one. */
    while (scale > 1 && ((c->width * scale) > 16384 || (c->height * scale) > 16384)) scale--;
    d.width = (c->width ? c->width : 1) * scale;
    d.height = (c->height ? c->height : 1) * scale;
    d.mipmapLevelCount = c->levels ? c->levels : 1;
    d.usage = MTLTextureUsageShaderRead;
    int swz;
    MTLTextureSwizzleChannels sw = swizzle_for(c->format, &swz);
    if (c->flags & (ROMTL_TEX_RENDER_TARGET | ROMTL_TEX_DEPTH_STENCIL)) {
        d.usage |= MTLTextureUsageRenderTarget;
        d.storageMode = MTLStorageModePrivate;
        if (swz) d.usage |= MTLTextureUsagePixelFormatView;
    } else {
        d.storageMode = MTLStorageModeShared;
        /* Mip generation renders into the levels. */
        if (!is_block_format(c->format)) d.usage |= MTLTextureUsageRenderTarget;
        if (swz) d.swizzle = sw;
    }
    t->texture = [device newTextureWithDescriptor:d];
    [d release];
    if (!t->texture) { WARN("texture %u: allocation failed (%ux%u)", c->id, c->width, c->height); return; }

    if (swz && (c->flags & (ROMTL_TEX_RENDER_TARGET | ROMTL_TEX_DEPTH_STENCIL))) {
        /* Render targets cannot carry a swizzle; a view of them can. */
        t->sampled = [t->texture newTextureViewWithPixelFormat:pf textureType:t->texture.textureType
                      levels:NSMakeRange(0, t->texture.mipmapLevelCount)
                      slices:NSMakeRange(0, t->texture.textureType == MTLTextureTypeCube ? 6 : 1) swizzle:sw];
    } else {
        t->sampled = [t->texture retain];
    }
    t->format = c->format;
    t->flags = c->flags;
    t->width = c->width ? c->width : 1;
    t->height = c->height ? c->height : 1;
    t->scale = scale;
    t->levels = (uint32_t)t->texture.mipmapLevelCount;
    t->last_used = 0;
    DEBUG("texture %u: %ux%u at %ux fmt %u levels %u flags %x", c->id, t->width, t->height, scale, c->format, t->levels, c->flags);
}

static void cmd_destroy_texture(uint32_t id)
{
    texture_slot *t = get_texture(id);
    if (!t) return;
    /* The command buffer retains what it uses, so releasing here is safe even
     * if the GPU has not got to it yet. */
    [t->sampled release];
    [t->texture release];
    [t->upscaled release];
    memset(t, 0, sizeof(*t));
    for (int s = 0; s < 8; ++s) if (st_texture[s] == id) { st_texture[s] = 0; dirty |= DIRTY_TEXTURES; dirty_texture_mask |= 1u << s; }
    if (target_color == id) target_color = 0;
    if (target_depth == id) target_depth = 0;
}

/* Retired texture storage, reused once the GPU is done with it, so renaming
 * a texture is not an allocation every time. */
#define TEXTURE_POOL_SIZE 1024

/* What makes two textures interchangeable, as plain data: comparing Metal
 * properties would be a message send each, and under Rosetta a pool lookup
 * made of hundreds of those cost more than the upload itself. */
typedef struct texture_shape {
    uint32_t format, flags, width, height, levels, scale;
} texture_shape;

typedef struct pooled_texture {
    id<MTLTexture> texture;
    texture_shape shape;
    uint64_t free_after; /* serial the GPU must have completed */
} pooled_texture;

static pooled_texture texture_pool[TEXTURE_POOL_SIZE];

static texture_shape shape_of(const texture_slot *t)
{
    texture_shape s = { t->format, t->flags, t->width, t->height, t->levels, t->scale };
    return s;
}

static id<MTLTexture> texture_like(const texture_slot *t)
{
    texture_shape want = shape_of(t);
    uint64_t done = atomic_load_explicit(&completed_serial, memory_order_acquire);
    for (int i = 0; i < TEXTURE_POOL_SIZE; ++i) {
        pooled_texture *p = &texture_pool[i];
        if (p->texture && p->free_after <= done && !memcmp(&p->shape, &want, sizeof(want))) {
            id<MTLTexture> tex = p->texture;
            p->texture = nil;
            return tex; /* the pool's reference becomes the caller's */
        }
    }
    id<MTLTexture> like = t->texture;
    stats.up_new_textures++;
    MTLTextureDescriptor *d = [[MTLTextureDescriptor alloc] init];
    d.textureType = like.textureType;
    d.pixelFormat = like.pixelFormat;
    d.width = like.width;
    d.height = like.height;
    d.mipmapLevelCount = like.mipmapLevelCount;
    d.usage = like.usage;
    d.storageMode = like.storageMode;
    d.swizzle = like.swizzle;
    id<MTLTexture> tex = [device newTextureWithDescriptor:d];
    [d release];
    return tex;
}

static void retire_texture(const texture_slot *t, id<MTLTexture> tex, uint64_t free_after)
{
    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < TEXTURE_POOL_SIZE; ++i) {
        if (!texture_pool[i].texture) { slot = i; break; }
        if (texture_pool[i].free_after < oldest) { oldest = texture_pool[i].free_after; slot = i; }
    }
    [texture_pool[slot].texture release];
    texture_pool[slot].texture = tex;
    texture_pool[slot].shape = shape_of(t);
    texture_pool[slot].free_after = free_after;
}

static void rebind_texture(uint32_t id)
{
    for (int s = 0; s < 8; ++s)
        if (st_texture[s] == id) { dirty |= DIRTY_TEXTURES; dirty_texture_mask |= 1u << s; }
}

static void blit_quad(texture_slot *src, uint32_t src_level, const int32_t *sr, uint32_t dw, uint32_t dh,
                      const int32_t *dr, int linear);
static void with_temporary_target(texture_slot *dst, uint32_t level, uint32_t face, MTLLoadAction load,
                                  MTLClearColor clear, void (^body)(uint32_t w, uint32_t h));

/* A texture slot for a one-off texture of the client's pixels, to blit from or into. */
static texture_slot temporary_slot(id<MTLTexture> tex)
{
    texture_slot t;
    memset(&t, 0, sizeof(t));
    t.texture = tex;
    t.sampled = tex;
    t.width = (uint32_t)tex.width;
    t.height = (uint32_t)tex.height;
    t.levels = 1;
    t.scale = 1;
    return t;
}

/* An upload into a target stored at render_scale (the client locking its
 * backbuffer): the client's pixels go into a texture of their own and are
 * drawn up into the rect they cover. */
static void upload_scaled(texture_slot *t, const romtl_cmd_upload_texture *c, const uint8_t *src,
                          uint32_t w, uint32_t h, int convert, uint32_t row_bytes)
{
    if (is_depth_format(t->format) || is_block_format(t->format)) {
        WARN_ONCE("upload into a scaled depth or compressed surface is not supported");
        return;
    }
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:t->texture.pixelFormat
                                                                                  width:w height:h mipmapped:NO];
    d.storageMode = MTLStorageModeShared;
    d.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> tmp = [device newTextureWithDescriptor:d];
    if (!tmp) return;
    if (convert) {
        uint8_t *buf = malloc((size_t)row_bytes * h);
        for (uint32_t y = 0; y < h; ++y)
            convert_row_16(t->format, (const uint16_t *)(src + (size_t)y * c->pitch), buf + (size_t)y * row_bytes, w);
        [tmp replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:buf bytesPerRow:row_bytes];
        free(buf);
    } else {
        [tmp replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:src bytesPerRow:c->pitch];
    }
    /* The block runs before with_temporary_target returns, so pointers to these are fine. */
    texture_slot from = temporary_slot(tmp), *fromp = &from;
    int32_t sr[4] = { 0, 0, (int32_t)w, (int32_t)h }, *srp = sr;
    int32_t dr[4] = { (int32_t)c->x, (int32_t)c->y, (int32_t)(c->x + w), (int32_t)(c->y + h) }, *drp = dr;
    with_temporary_target(t, c->level, c->face, MTLLoadActionLoad, MTLClearColorMake(0, 0, 0, 0),
                          ^(uint32_t tw, uint32_t th) { blit_quad(fromp, 0, srp, tw, th, drp, 0); });
    [tmp release]; /* the command buffer holds it until it has run */
    t->main_write = current_serial;
    t->pending_gpu_write = current_serial;
    stats.up_in_pass++;
}

static void cmd_upload_texture(const romtl_cmd_upload_texture *c)
{
    texture_slot *t = get_texture(c->id);
    if (!t) { WARN("upload to unknown texture %u", c->id); return; }
    if (c->level >= t->levels) return;
    t->content_version++;
    const uint8_t *src = (const uint8_t *)(c + 1);
    uint32_t lw = t->width >> c->level, lh = t->height >> c->level;
    if (!lw) lw = 1;
    if (!lh) lh = 1;
    uint32_t w = c->width, h = c->height;
    if (c->x + w > lw) w = lw > c->x ? lw - c->x : 0;
    if (c->y + h > lh) h = lh > c->y ? lh - c->y : 0;
    if (!w || !h) return;

    uint32_t sbpp = storage_bpp(t->format);
    uint32_t row_bytes, rows;
    if (is_block_format(t->format)) {
        row_bytes = ((w + 3) / 4) * sbpp;
        rows = (h + 3) / 4;
    } else {
        row_bytes = w * sbpp;
        rows = h;
    }
    if (rows > c->rows) rows = c->rows;
    int convert = wire_bpp(t->format) != sbpp && !is_block_format(t->format);
    if (t->scale > 1) { upload_scaled(t, c, src, w, rows < h ? rows : h, convert, row_bytes); return; }

    MTLRegion region = MTLRegionMake2D(c->x, c->y, w, h);
    stats.uploads_bytes += (uint64_t)row_bytes * rows;

    /* Render targets and depth buffers are the private ones; everything else
     * is shared. From the flags, not the texture: a Metal property read is
     * a message send, and this runs for every upload. */
    int shared = !(t->flags & (ROMTL_TEX_RENDER_TARGET | ROMTL_TEX_DEPTH_STENCIL));
    int gpu_writes_pending = in_use(t->pending_gpu_write) || t->pending_gpu_write == current_serial;
    int direct = shared && !in_use(t->last_used) && t->last_used != current_serial && !gpu_writes_pending;
    int whole = t->levels == 1 && !(t->flags & ROMTL_TEX_CUBE) &&
                c->x == 0 && c->y == 0 && w == lw && h == lh;

    int renamed = 0;
    if (!direct && !rename_disabled && shared && t->sampled == t->texture && (whole || t->main_write != current_serial)) {
        /* Rename: earlier draws keep the storage they were encoded with,
         * which their command buffer retains; everything from here on gets
         * new storage. A whole-level rewrite fills it from the CPU, since
         * nothing else can be reading it. Anything less copies the old
         * contents first, in the upload command buffer. */
        id<MTLTexture> old = t->texture;
        id<MTLTexture> fresh = texture_like(t);
        if (fresh) {
            uint64_t old_busy_until = t->last_used > current_serial ? t->last_used : current_serial;
            renamed = 1;
            if (whole) {
                stats.up_rename_whole++;
                t->pending_gpu_write = 0;
            } else {
                stats.up_rename_copy++;
                [ensure_upload_blit() copyFromTexture:old toTexture:fresh];
                t->pending_gpu_write = current_serial;
            }
            t->texture = fresh;
            t->sampled = [fresh retain];
            [old release]; /* t->sampled's reference */
            retire_texture(t, old, old_busy_until);
            t->last_used = 0;
            rebind_texture(c->id);
            if (!t->pending_gpu_write) {
                direct = 1; /* write it like an idle texture */
            } else {
                ring_alloc r = ring_allocate(row_bytes * rows, 16);
                for (uint32_t y = 0; y < rows; ++y) {
                    if (convert) convert_row_16(t->format, (const uint16_t *)(src + (size_t)y * c->pitch), r.cpu + (size_t)y * row_bytes, w);
                    else memcpy(r.cpu + (size_t)y * row_bytes, src + (size_t)y * c->pitch, row_bytes);
                }
                [ensure_upload_blit() copyFromBuffer:r.buffer sourceOffset:r.offset sourceBytesPerRow:row_bytes
                                  sourceBytesPerImage:row_bytes * rows sourceSize:MTLSizeMake(w, h, 1)
                                            toTexture:fresh destinationSlice:c->face destinationLevel:c->level
                                    destinationOrigin:MTLOriginMake(c->x, c->y, 0)];
                return;
            }
        }
    }

    if (direct) {
        if (!renamed) stats.up_direct++;
        if (!convert) {
            [t->texture replaceRegion:region mipmapLevel:c->level slice:c->face
                        withBytes:src bytesPerRow:c->pitch bytesPerImage:0];
        } else {
            uint8_t *tmp = malloc((size_t)row_bytes * rows);
            for (uint32_t y = 0; y < rows; ++y)
                convert_row_16(t->format, (const uint16_t *)(src + (size_t)y * c->pitch), tmp + (size_t)y * row_bytes, w);
            [t->texture replaceRegion:region mipmapLevel:c->level slice:c->face
                        withBytes:tmp bytesPerRow:row_bytes bytesPerImage:0];
            free(tmp);
        }
        return;
    }

    /* What renaming cannot take — a render target, or a texture the frame's
     * own command buffer wrote on the GPU: stage the new contents and copy on
     * the GPU timeline, inside the frame, at the cost of the render pass. */
    stats.up_in_pass++;
    ring_alloc r = ring_allocate(row_bytes * rows, 16);
    for (uint32_t y = 0; y < rows; ++y) {
        if (convert) convert_row_16(t->format, (const uint16_t *)(src + (size_t)y * c->pitch), r.cpu + (size_t)y * row_bytes, w);
        else memcpy(r.cpu + (size_t)y * row_bytes, src + (size_t)y * c->pitch, row_bytes);
    }
    id<MTLBlitCommandEncoder> b = ensure_blit();
    [b copyFromBuffer:r.buffer sourceOffset:r.offset sourceBytesPerRow:row_bytes sourceBytesPerImage:row_bytes * rows
           sourceSize:MTLSizeMake(w, h, 1) toTexture:t->texture destinationSlice:c->face
     destinationLevel:c->level destinationOrigin:MTLOriginMake(c->x, c->y, 0)];
    mark_used_texture(t);
    t->main_write = current_serial;
    t->pending_gpu_write = current_serial;
}

static void cmd_generate_mips(uint32_t id)
{
    texture_slot *t = get_texture(id);
    if (!t || t->levels < 2 || is_block_format(t->format)) return;
    t->content_version++;
    [ensure_blit() generateMipmapsForTexture:t->texture];
    mark_used_texture(t);
    t->main_write = current_serial;
    t->pending_gpu_write = current_serial;
}

static void cmd_create_buffer(const romtl_cmd_create_buffer *c)
{
    buffers = grow(buffers, &buffer_cap, c->id, sizeof(*buffers));
    buffer_slot *b = &buffers[c->id];
    [b->buffer release];
    uint32_t size = (c->size + 15) & ~15u;
    if (!size) size = 16;
    b->buffer = [device newBufferWithLength:size options:MTLResourceStorageModeShared];
    b->size = c->size;
    b->last_used = 0;
}

static void cmd_destroy_buffer(uint32_t id)
{
    buffer_slot *b = get_buffer(id);
    if (!b) return;
    [b->buffer release];
    memset(b, 0, sizeof(*b));
    if (st_vb == id) st_vb = 0;
    if (st_ib == id) st_ib = 0;
}

static void cmd_upload_buffer(const romtl_cmd_upload_buffer *c)
{
    buffer_slot *b = get_buffer(c->id);
    if (!b) { WARN("upload to unknown buffer %u", c->id); return; }
    if (c->offset >= b->size) return;
    uint32_t size = c->size;
    if (c->offset + size > b->size) size = b->size - c->offset;
    stats.uploads_bytes += size;

    int busy = in_use(b->last_used) || b->last_used == current_serial;
    if (busy && !(c->flags & ROMTL_UPLOAD_NOOVERWRITE)) {
        /* Renaming: the GPU keeps the buffer it has, which the command buffer
         * retains, and everything from here on sees a new one. Without
         * DISCARD the bytes outside this upload have to come along. */
        id<MTLBuffer> fresh = [device newBufferWithLength:[b->buffer length] options:MTLResourceStorageModeShared];
        if (!(c->flags & ROMTL_UPLOAD_DISCARD)) memcpy([fresh contents], [b->buffer contents], b->size);
        if (bound_vb_buffer == b->buffer) bound_vb_buffer = nil;
        [b->buffer release];
        b->buffer = fresh;
        b->last_used = 0;
        if (st_vb == c->id) dirty |= DIRTY_VB;
    }
    memcpy((uint8_t *)[b->buffer contents] + c->offset, c + 1, size);
}

/* The client turns depth off for its 2D sprites and UI by unbinding the
 * depth buffer, and back on for 3D, many times a frame. Taken literally that
 * is a new render pass each time. Instead the depth buffer stays attached
 * and "no depth buffer" is depth-stencil state: no test, no write, no
 * stencil, and clears skip it — which is all D3D9 can observe. Declared
 * with the rest of the recording state. */

/* Which target switches end passes, for ROMETAL_STATS: the most frequent
 * from -> to pairs, with what the targets are. */
typedef struct transition { uint32_t from_color, from_depth, to_color, to_depth; uint64_t count; } transition;
static transition transitions[32];

static void note_transition(uint32_t fc, uint32_t fd, uint32_t tc, uint32_t td)
{
    int empty = -1, least = 0;
    for (int i = 0; i < 32; ++i) {
        transition *t = &transitions[i];
        if (t->count && t->from_color == fc && t->from_depth == fd && t->to_color == tc && t->to_depth == td) { t->count++; return; }
        if (!t->count && empty < 0) empty = i;
        if (t->count < transitions[least].count) least = i;
    }
    int slot = empty >= 0 ? empty : least;
    transitions[slot] = (transition){ fc, fd, tc, td, 1 };
}

static void describe_target(char *out, size_t n, uint32_t id)
{
    texture_slot *t = get_texture(id);
    if (!id) snprintf(out, n, "none");
    else if (!t) snprintf(out, n, "#%u(gone)", id);
    else snprintf(out, n, "#%u %ux%u%s fmt%u%s", id, t->width, t->height, t->scale > 1 ? " scaled" : "", t->format,
                  (t->flags & ROMTL_TEX_DEPTH_STENCIL) ? " depth" : "");
}

static int rescale_texture(uint32_t tid, uint32_t ds);

static void cmd_set_targets(const romtl_cmd_set_targets *c)
{
    if (c->color_id == target_color && (render || !pending_clear)) {
        if (c->depth_id == target_depth) {
            if (depth_detached) { depth_detached = 0; dirty |= DIRTY_DSS; }
            return;
        }
        if (c->depth_id == 0 && target_depth != 0) {
            if (!depth_detached) { depth_detached = 1; dirty |= DIRTY_DSS; }
            return;
        }
    }
    if (render && stats_enabled) note_transition(target_color, target_depth, c->color_id, c->depth_id);
    /* Back to the targets of the parked pass: resume it. A versioned use
     * that is still open stays open, idle, until the next one decides what
     * its depth buffer needs. */
    if (parked.encoder && c->color_id == parked.color && c->depth_id == parked.depth) {
        if (pending_clear && !render) ensure_render(); /* a clear with no draw after it still happens */
        if (render == rt_encoder) render = nil;
        else if (render) { finish_main_encoder(render, render_depth_id, render_has_stencil); [render release]; render = nil; }
        target_color = parked.color;
        target_depth = parked.depth;
        target_color_format = parked.color_format;
        target_depth_format = parked.depth_format;
        target_width = parked.width;
        target_height = parked.height;
        target_scale = parked.scale;
        depth_detached = parked.depth_detached;
        render = parked.encoder;
        encoder_has_draws = parked.has_draws;
        render_depth_id = parked.depth_id_attached;
        render_has_stencil = parked.stencil_attached;
        parked.encoder = nil;
        dirty = DIRTY_ALL;
        dirty_texture_mask = dirty_sampler_mask = 0xff;
        bound_pso = nil;
        bound_vb_buffer = nil;
        current_profile = stats_enabled ? profile_for(target_color) : NULL;
        return;
    }
    /* Leaving a pass for a render target: park it rather than end it, and
     * let ensure_render decide, once it sees how the target's use starts. */
    {
        texture_slot *next = get_texture(c->color_id);
        if (!rt_versions_disabled && render && render != rt_encoder && !parked.encoder &&
            next && (next->flags & ROMTL_TEX_RENDER_TARGET) && c->color_id != target_color) {
            parked.encoder = render;
            parked.color = target_color;
            parked.depth = target_depth;
            parked.color_format = target_color_format;
            parked.depth_format = target_depth_format;
            parked.width = target_width;
            parked.height = target_height;
            parked.scale = target_scale;
            parked.depth_detached = depth_detached;
            parked.has_draws = encoder_has_draws;
            parked.depth_id_attached = render_depth_id;
            parked.stencil_attached = render_has_stencil;
            render = nil;
            current_profile = NULL;
            goto retarget;
        }
    }
    if (render && render == rt_encoder) render = nil; /* idle-open; ends when next decided */
    end_render_for(BREAK_TARGETS);
    if (pending_clear && (c->color_id != target_color || c->depth_id != target_depth)) {
        /* A clear nobody drew after still has to happen. */
        ensure_render();
        end_render_for(BREAK_TARGETS);
    }
retarget:
    depth_detached = 0;
    target_color = c->color_id;
    target_depth = c->depth_id;
    texture_slot *ct = get_texture(target_color), *dt = get_texture(target_depth);
    if (ct && dt && dt->scale > ct->scale && (ct->flags & ROMTL_TEX_RENDER_TARGET) &&
        ct->texture.textureType == MTLTextureType2D) {
        /* A render target smaller than the backbuffer drawn with the
         * backbuffer's depth buffer, which D3D9 allows: at a render scale
         * their pixels would not line up, so the target is promoted to the
         * depth buffer's scale, for good, contents carried over. */
        INFO("render target %u (%ux%u) drawn with depth buffer %u: drawn at %ux from now on",
             target_color, ct->width, ct->height, target_depth, dt->scale);
        rescale_texture(target_color, dt->scale);
    }
    target_color_format = ct ? ct->texture.pixelFormat : MTLPixelFormatInvalid;
    target_depth_format = dt ? dt->texture.pixelFormat : MTLPixelFormatInvalid;
    target_width = ct ? ct->width : (dt ? dt->width : 0);
    target_height = ct ? ct->height : (dt ? dt->height : 0);
    target_scale = ct ? ct->scale : (dt ? dt->scale : 1);
    if (ct && dt && (dt->width * dt->scale < ct->width * ct->scale || dt->height * dt->scale < ct->height * ct->scale ||
                     dt->scale != ct->scale)) {
        /* D3D9 allows a depth buffer larger than the target, which Metal
         * handles through renderTargetWidth; a smaller one it does not. Nor
         * one drawn at another scale, whose pixels would not line up. */
        WARN_ONCE("depth buffer %ux%u at %ux unusable with render target %ux%u at %ux; drawing without depth",
                  dt->width, dt->height, dt->scale, ct->width, ct->height, ct->scale);
        target_depth = 0;
        target_depth_format = MTLPixelFormatInvalid;
    }
    dirty |= DIRTY_PSO | DIRTY_DSS;
}

static void clear_quad(uint32_t flags, uint32_t color, float depth, uint32_t stencil,
                       int32_t l, int32_t t, int32_t r, int32_t b)
{
    if (!ensure_render()) return;
    pso_key key;
    memset(&key, 0, sizeof(key));
    key.kind = 1;
    key.color_format = target_color_format;
    key.depth_format = target_depth_format;
    key.write_mask = (flags & ROMTL_CLEAR_COLOR) ? 0xf : 0;
    id<MTLRenderPipelineState> pso = get_pso(&key);
    if (!pso) return;
    [render setRenderPipelineState:pso];
    bound_pso = pso;

    romtl_cmd_set_depth_stencil ds;
    memset(&ds, 0, sizeof(ds));
    ds.depth_enable = 1;
    ds.depth_func = 8; /* ALWAYS */
    ds.depth_write = (flags & ROMTL_CLEAR_DEPTH) ? 1 : 0;
    if (flags & ROMTL_CLEAR_STENCIL) {
        ds.stencil_enable = 1;
        ds.stencil_read_mask = 0xff;
        ds.stencil_write_mask = 0xff;
        ds.front_func = ds.back_func = 8;
        ds.front_pass = ds.back_pass = 3; /* REPLACE */
        ds.front_fail = ds.back_fail = ds.front_depth_fail = ds.back_depth_fail = 3;
    }
    int hd = target_depth_format != MTLPixelFormatInvalid, hs = has_stencil(target_depth_format);
    [render setDepthStencilState:get_dss(&ds, hd, hs)];
    if (hs) [render setStencilReferenceValue:stencil & 0xff];
    [render setCullMode:MTLCullModeNone];
    [render setTriangleFillMode:MTLTriangleFillModeFill];
    [render setDepthBias:0 slopeScale:0 clamp:0];
    MTLViewport vp = { 0, 0, target_width * target_scale, target_height * target_scale, 0, 1 };
    [render setViewport:vp];
    MTLScissorRect sr = { 0, 0, target_width * target_scale, target_height * target_scale };
    [render setScissorRect:sr];

    struct { float dst_ndc[4]; float color[4]; float depth; float pad[3]; } cc;
    cc.dst_ndc[0] = (float)l / target_width * 2.0f - 1.0f;
    cc.dst_ndc[1] = 1.0f - (float)t / target_height * 2.0f;
    cc.dst_ndc[2] = (float)r / target_width * 2.0f - 1.0f;
    cc.dst_ndc[3] = 1.0f - (float)b / target_height * 2.0f;
    cc.color[0] = ((color >> 16) & 0xff) / 255.0f;
    cc.color[1] = ((color >> 8) & 0xff) / 255.0f;
    cc.color[2] = (color & 0xff) / 255.0f;
    cc.color[3] = (color >> 24) / 255.0f;
    cc.depth = depth;
    [render setVertexBytes:&cc length:sizeof(cc) atIndex:0];
    [render setFragmentBytes:&cc length:sizeof(cc) atIndex:0];
    [render drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];

    /* Everything the quad touched has to be re-sent before the next draw;
     * buffer 0 of the vertex stage is the vertex buffer slot. */
    dirty |= DIRTY_PSO | DIRTY_DSS | DIRTY_RASTER | DIRTY_VIEWPORT | DIRTY_SCISSOR | DIRTY_PS;
    bound_vb_buffer = nil;
    encoder_has_draws = 1;
}

static void cmd_clear(const romtl_cmd_clear *c)
{
    texture_slot *ct = get_texture(target_color), *dt = depth_detached ? NULL : get_texture(target_depth);
    uint32_t flags = c->flags;
    if (!ct) flags &= ~ROMTL_CLEAR_COLOR;
    if (!dt) flags &= ~(ROMTL_CLEAR_DEPTH | ROMTL_CLEAR_STENCIL);
    if (dt && !has_stencil(dt->texture.pixelFormat)) flags &= ~ROMTL_CLEAR_STENCIL;
    if (!flags) return;

    const int32_t *rects = (const int32_t *)(c + 1);
    for (uint32_t i = 0; i < c->rect_count; ++i) {
        int32_t l = rects[i * 4 + 0], t = rects[i * 4 + 1], r = rects[i * 4 + 2], b = rects[i * 4 + 3];
        if (l < 0) l = 0;
        if (t < 0) t = 0;
        if (r > (int32_t)target_width) r = target_width;
        if (b > (int32_t)target_height) b = target_height;
        if (r <= l || b <= t) continue;
        int whole = l == 0 && t == 0 && r == (int32_t)target_width && b == (int32_t)target_height;
        /* What the targets hold that this clear does not touch must be kept,
         * so a load-action clear only works when it covers every attachment
         * there is — or the pass has not started and the rest just loads. */
        if (whole && (!render || !encoder_has_draws)) {
            /* nothing drawn yet: restart it as a clear */
            if (render && render == rt_encoder) close_rt(1, 1);
            else if (render) end_render_for(BREAK_CLEAR);
            if (!pending_clear) { pending_clear = 1; pending_clear_flags = 0; }
            pending_clear_flags |= flags;
            if (flags & ROMTL_CLEAR_COLOR)
                pending_clear_color = MTLClearColorMake(((c->color >> 16) & 0xff) / 255.0, ((c->color >> 8) & 0xff) / 255.0,
                                                        (c->color & 0xff) / 255.0, (c->color >> 24) / 255.0);
            if (flags & ROMTL_CLEAR_DEPTH) pending_clear_depth = c->depth;
            if (flags & ROMTL_CLEAR_STENCIL) pending_clear_stencil = c->stencil & 0xff;
        } else {
            if (current_profile && render) { current_profile->partial_clears++; profile_touch(l, t, r, b); }
            clear_quad(flags, c->color, c->depth, c->stencil, l, t, r, b);
        }
    }
}

static void execute_draw(uint32_t prim, MTLPrimitiveType mp, id<MTLBuffer> vbuf, uint32_t voff,
                         uint32_t start, uint32_t count)
{
    bind_vertex_buffer(vbuf, voff);
    if (prim == 6) {
        uint32_t n;
        ring_alloc ix = fan_indices(count, NULL, start, &n);
        if (n) [render drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:n indexType:MTLIndexTypeUInt32
                                 indexBuffer:ix.buffer indexBufferOffset:ix.offset];
    } else {
        [render drawPrimitives:mp vertexStart:start vertexCount:count];
    }
    encoder_has_draws = 1;
    stats.draws++;
}

static void cmd_draw(const romtl_cmd_draw *c)
{
    MTLPrimitiveType mp;
    if (!c->vertex_count || !metal_primitive(c->primitive, &mp)) return;
    buffer_slot *b = get_buffer(st_vb);
    if (!b) { WARN_ONCE("draw without a vertex buffer"); return; }
    if (!apply_draw_state()) return;
    b->last_used = current_serial;
    execute_draw(c->primitive, mp, b->buffer, st_vb_offset, c->start_vertex, c->vertex_count);
}

static void cmd_draw_up(const romtl_cmd_draw_up *c)
{
    MTLPrimitiveType mp;
    if (!c->vertex_count || !metal_primitive(c->primitive, &mp)) return;
    if (!apply_draw_state()) return;
    uint32_t bytes = c->vertex_count * c->stride;
    ring_alloc r = ring_allocate(bytes, 16);
    memcpy(r.cpu, c + 1, bytes);
    stats.ring_bytes += bytes;
    stats.up_draws++;
    execute_draw(c->primitive, mp, r.buffer, r.offset, 0, c->vertex_count);
}

static void draw_indexed(uint32_t prim, MTLPrimitiveType mp, id<MTLBuffer> ibuf, uint32_t ioff,
                         uint32_t isize, const void *icpu, uint32_t count, int32_t base_vertex)
{
    MTLIndexType it = isize == 4 ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16;
    if (prim == 6) {
        /* Expand the fan from the index data itself. */
        uint32_t *tmp = malloc(count * 4);
        for (uint32_t i = 0; i < count; ++i)
            tmp[i] = isize == 4 ? ((const uint32_t *)icpu)[i] : ((const uint16_t *)icpu)[i];
        uint32_t n;
        ring_alloc ix = fan_indices(count, tmp, 0, &n);
        free(tmp);
        if (n) [render drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:n indexType:MTLIndexTypeUInt32
                                 indexBuffer:ix.buffer indexBufferOffset:ix.offset instanceCount:1
                                  baseVertex:base_vertex baseInstance:0];
    } else {
        if (ioff & 3) {
            ring_alloc r = ring_allocate(count * isize + 4, 4);
            memcpy(r.cpu, icpu, count * isize);
            ibuf = r.buffer;
            ioff = r.offset;
        }
        [render drawIndexedPrimitives:mp indexCount:count indexType:it indexBuffer:ibuf indexBufferOffset:ioff
                        instanceCount:1 baseVertex:base_vertex baseInstance:0];
    }
    encoder_has_draws = 1;
    stats.draws++;
}

static void cmd_draw_indexed(const romtl_cmd_draw_indexed *c)
{
    MTLPrimitiveType mp;
    if (!c->index_count || !metal_primitive(c->primitive, &mp)) return;
    buffer_slot *vb = get_buffer(st_vb), *ib = get_buffer(st_ib);
    if (!vb || !ib) { WARN_ONCE("indexed draw without vertex or index buffer"); return; }
    uint32_t ioff = c->start_index * st_ib_size;
    if (ioff + c->index_count * st_ib_size > ib->size) { WARN_ONCE("indexed draw past the index buffer"); return; }
    if (!apply_draw_state()) return;
    vb->last_used = ib->last_used = current_serial;
    bind_vertex_buffer(vb->buffer, st_vb_offset);
    draw_indexed(c->primitive, mp, ib->buffer, ioff, st_ib_size,
                 (const uint8_t *)[ib->buffer contents] + ioff, c->index_count, c->base_vertex);
}

static void cmd_draw_indexed_up(const romtl_cmd_draw_indexed_up *c)
{
    MTLPrimitiveType mp;
    if (!c->index_count || !c->vertex_count || !metal_primitive(c->primitive, &mp)) return;
    if (!apply_draw_state()) return;
    uint32_t vbytes = c->vertex_count * c->stride;
    uint32_t ibytes = c->index_count * c->index_size;
    const uint8_t *vsrc = (const uint8_t *)(c + 1);
    const uint8_t *isrc = vsrc + vbytes;
    ring_alloc v = ring_allocate(vbytes, 16);
    memcpy(v.cpu, vsrc, vbytes);
    ring_alloc i = ring_allocate(ibytes + 4, 4);
    memcpy(i.cpu, isrc, ibytes);
    stats.ring_bytes += vbytes + ibytes;
    stats.up_draws++;
    bind_vertex_buffer(v.buffer, v.offset);
    /* The vertices start at MinVertexIndex, so the indices are moved back by it. */
    draw_indexed(c->primitive, mp, i.buffer, i.offset, c->index_size, i.cpu, c->index_count, -(int32_t)c->min_index);
}

/* Draws src's rect into whatever pass is open on dst's rect. `linear`: 0
 * nearest, 1 bilinear, 2 present_sharp_fs (an area average when shrinking). */
static void blit_quad(texture_slot *src, uint32_t src_level, const int32_t *sr, uint32_t dw, uint32_t dh,
                      const int32_t *dr, int linear)
{
    pso_key key;
    memset(&key, 0, sizeof(key));
    key.kind = linear == 2 ? 3 : 2;
    key.color_format = target_color_format;
    key.depth_format = target_depth_format;
    key.write_mask = 0xf;
    id<MTLRenderPipelineState> pso = get_pso(&key);
    if (!pso) return;
    [render setRenderPipelineState:pso];
    bound_pso = pso;
    int hd = target_depth_format != MTLPixelFormatInvalid;
    romtl_cmd_set_depth_stencil ds;
    memset(&ds, 0, sizeof(ds));
    [render setDepthStencilState:get_dss(&ds, hd, has_stencil(target_depth_format))];
    [render setCullMode:MTLCullModeNone];
    [render setTriangleFillMode:MTLTriangleFillModeFill];
    MTLViewport vp = { 0, 0, dw * target_scale, dh * target_scale, 0, 1 };
    [render setViewport:vp];
    MTLScissorRect sc = { 0, 0, dw * target_scale, dh * target_scale };
    [render setScissorRect:sc];
    uint32_t sw = src->width >> src_level, sh = src->height >> src_level;
    if (!sw) sw = 1;
    if (!sh) sh = 1;
    float bc[8] = {
        (float)dr[0] / dw * 2.0f - 1.0f, 1.0f - (float)dr[1] / dh * 2.0f,
        (float)dr[2] / dw * 2.0f - 1.0f, 1.0f - (float)dr[3] / dh * 2.0f,
        (float)sr[0] / sw, (float)sr[1] / sh, (float)sr[2] / sw, (float)sr[3] / sh,
    };
    [render setVertexBytes:bc length:sizeof(bc) atIndex:0];
    id<MTLTexture> view = src->sampled;
    if (src->levels > 1) {
        view = [[src->sampled newTextureViewWithPixelFormat:src->sampled.pixelFormat textureType:MTLTextureType2D
                 levels:NSMakeRange(src_level, 1) slices:NSMakeRange(0, 1)] autorelease];
    }
    [render setFragmentTexture:view atIndex:0];
    [render setFragmentSamplerState:linear ? blit_sampler_linear : blit_sampler_nearest atIndex:0];
    [render drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    mark_used_texture(src);
    dirty |= DIRTY_PSO | DIRTY_DSS | DIRTY_RASTER | DIRTY_VIEWPORT | DIRTY_SCISSOR;
    dirty |= DIRTY_TEXTURES | DIRTY_SAMPLERS;
    dirty_texture_mask |= 1;
    dirty_sampler_mask |= 1;
    bound_vb_buffer = nil;
    encoder_has_draws = 1;
}

/* Runs `body` inside a pass whose only target is (dst, level), then puts the
 * client's targets back. */
static void with_temporary_target(texture_slot *dst, uint32_t level, uint32_t face, MTLLoadAction load,
                                  MTLClearColor clear, void (^body)(uint32_t w, uint32_t h))
{
    end_render_for(BREAK_TEMP_TARGET);
    end_blit();
    if (pending_clear) { ensure_render(); end_render_for(BREAK_TEMP_TARGET); }
    ensure_cmdbuf();
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = dst->texture;
    rp.colorAttachments[0].level = level;
    rp.colorAttachments[0].slice = face;
    rp.colorAttachments[0].loadAction = load;
    rp.colorAttachments[0].clearColor = clear;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    uint32_t saved_color = target_color, saved_depth = target_depth;
    MTLPixelFormat saved_cf = target_color_format, saved_df = target_depth_format;
    uint32_t saved_w = target_width, saved_h = target_height, saved_scale = target_scale;
    uint32_t w = dst->width >> level, h = dst->height >> level;
    if (!w) w = 1;
    if (!h) h = 1;
    render = [[cmdbuf renderCommandEncoderWithDescriptor:rp] retain];
    [render setFrontFacingWinding:MTLWindingClockwise];
    target_color_format = dst->texture.pixelFormat;
    target_depth_format = MTLPixelFormatInvalid;
    target_width = w;
    target_height = h;
    target_scale = dst->scale;
    body(w, h);
    /* Its own pass, not the client's: not a break worth counting. */
    [render endEncoding];
    [render release];
    render = nil;
    mark_used_texture(dst);
    target_color = saved_color; target_depth = saved_depth;
    target_color_format = saved_cf; target_depth_format = saved_df;
    target_width = saved_w; target_height = saved_h; target_scale = saved_scale;
    dirty = DIRTY_ALL;
}

static void cmd_stretch_rect(const romtl_cmd_stretch_rect *c)
{
    texture_slot *src = get_texture(c->src_id), *dst = get_texture(c->dst_id);
    if (!src || !dst) return;
    if (is_depth_format(src->format) || is_depth_format(dst->format)) {
        WARN_ONCE("StretchRect between depth surfaces is not supported");
        return;
    }
    int32_t sw = c->src_rect[2] - c->src_rect[0], sh = c->src_rect[3] - c->src_rect[1];
    int32_t dw = c->dst_rect[2] - c->dst_rect[0], dh = c->dst_rect[3] - c->dst_rect[1];
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    dst->content_version++;
    if (sw == dw && sh == dh && src->scale == dst->scale && src->texture.pixelFormat == dst->texture.pixelFormat) {
        /* A clear still waiting for the target's next pass would land after
         * the copy and wipe it (or be missing from the source): run it first. */
        if (pending_clear) { ensure_render(); end_render_for(BREAK_BLIT); }
        id<MTLBlitCommandEncoder> b = ensure_blit();
        uint32_t k = src->scale;
        [b copyFromTexture:src->texture sourceSlice:c->src_face sourceLevel:c->src_level
              sourceOrigin:MTLOriginMake(c->src_rect[0] * k, c->src_rect[1] * k, 0) sourceSize:MTLSizeMake(sw * k, sh * k, 1)
                 toTexture:dst->texture destinationSlice:c->dst_face destinationLevel:c->dst_level
         destinationOrigin:MTLOriginMake(c->dst_rect[0] * k, c->dst_rect[1] * k, 0)];
        mark_used_texture(src);
        mark_used_texture(dst);
        return;
    }
    if (!(dst->texture.usage & MTLTextureUsageRenderTarget)) {
        WARN_ONCE("StretchRect with scaling into a texture that cannot be rendered to");
        return;
    }
    with_temporary_target(dst, c->dst_level, c->dst_face, MTLLoadActionLoad, MTLClearColorMake(0, 0, 0, 0),
                          ^(uint32_t w, uint32_t h) {
        blit_quad(src, c->src_level, c->src_rect, w, h, c->dst_rect, c->linear);
    });
}

static void cmd_color_fill(const romtl_cmd_color_fill *c)
{
    texture_slot *dst = get_texture(c->id);
    if (!dst) return;
    uint32_t col = c->color;
    dst->content_version++;
    if (!(dst->texture.usage & MTLTextureUsageRenderTarget)) {
        WARN_ONCE("ColorFill on a texture that cannot be rendered to");
        return;
    }
    uint32_t w = dst->width >> c->level, h = dst->height >> c->level;
    int whole = c->rect[0] <= 0 && c->rect[1] <= 0 && c->rect[2] >= (int32_t)w && c->rect[3] >= (int32_t)h;
    MTLClearColor cc = MTLClearColorMake(((col >> 16) & 0xff) / 255.0, ((col >> 8) & 0xff) / 255.0,
                                         (col & 0xff) / 255.0, (col >> 24) / 255.0);
    int32_t l = c->rect[0], t = c->rect[1], r = c->rect[2], b = c->rect[3];
    with_temporary_target(dst, c->level, c->face, whole ? MTLLoadActionClear : MTLLoadActionLoad, cc,
                          ^(uint32_t tw, uint32_t th) {
        (void)tw; (void)th;
        if (!whole) clear_quad(ROMTL_CLEAR_COLOR, col, 0, 0, l, t, r, b);
    });
}

/* ---- windows and presentation ----------------------------------------------------- */

/* Wine's Mac driver, as the WineAndAqua runtime exports it for DXMT. */
typedef struct macdrv_win_data_dxmt {
    void *hwnd;
    void *cocoa_window;
    void *cocoa_view;
    void *client_cocoa_view;
} macdrv_win_data_dxmt;

struct macdrv_functions_t {
    void (*macdrv_init_display_devices)(int);
    macdrv_win_data_dxmt *(*get_win_data)(void *hwnd);
    void (*release_win_data)(macdrv_win_data_dxmt *data);
    void *(*macdrv_get_cocoa_window)(void *hwnd, int require_on_screen);
    void *(*macdrv_create_metal_device)(void);
    void (*macdrv_release_metal_device)(void *d);
    void *(*macdrv_view_create_metal_view)(void *v, void *d);
    void *(*macdrv_view_get_metal_layer)(void *v);
    void (*macdrv_view_release_metal_view)(void *v);
    void (*on_main_thread)(dispatch_block_t b);
};

static struct macdrv_functions_t *macdrv(void)
{
    static struct macdrv_functions_t *fns;
    static int looked;
    if (!looked) {
        looked = 1;
        fns = dlsym(RTLD_DEFAULT, "macdrv_functions");
        if (!fns) WARN("winemac.drv exports no macdrv_functions; this Wine cannot host ROMetal");
    }
    return fns;
}

static void detach_window(uint32_t id)
{
    if (id >= swapchain_cap) return;
    swapchain_slot *s = &swapchains[id];
    if (!s->layer) return;
    struct macdrv_functions_t *m = macdrv();
    if (m && s->metal_view) m->macdrv_view_release_metal_view(s->metal_view);
    [s->layer release];
    [s->xbr_corners release];
    memset(s, 0, sizeof(*s));
}

static void drain(void);

static NTSTATUS_T call_attach_window(void *args)
{
    romtl_attach_window_params *p = args;
    drain();
    struct macdrv_functions_t *m = macdrv();
    p->status = ROMTL_ERR_NO_WINDOW;
    if (!device || !m) return 0;
    swapchains = grow(swapchains, &swapchain_cap, p->swapchain_id, sizeof(*swapchains));
    detach_window(p->swapchain_id);

    void *hwnd = (void *)(uintptr_t)p->hwnd;
    macdrv_win_data_dxmt *data = m->get_win_data(hwnd);
    if (!data) { WARN("no Mac window for hwnd %#x", p->hwnd); return 0; }
    void *view = m->macdrv_view_create_metal_view(data->client_cocoa_view, (void *)device);
    m->release_win_data(data);
    if (!view) { WARN("could not create a Metal view for hwnd %#x", p->hwnd); return 0; }
    CAMetalLayer *layer = (CAMetalLayer *)m->macdrv_view_get_metal_layer(view);
    if (!layer) { m->macdrv_view_release_metal_view(view); return 0; }

    layer.device = device;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.framebufferOnly = YES;
    layer.maximumDrawableCount = 3;
    layer.opaque = !composited;
    if (composited) layer.backgroundColor = NULL;
    swapchain_slot *s = &swapchains[p->swapchain_id];
    s->layer = [layer retain];
    s->metal_view = view;
    s->hwnd = p->hwnd;
    s->sync = -1;
    s->nearest = -1;
    p->status = ROMTL_OK;
    INFO("attached swapchain %u to hwnd %#x", p->swapchain_id, p->hwnd);
    return 0;
}

static void report_stats(void)
{
    double t = now_seconds();
    if (!stats.last_report) { stats.last_report = t; return; }
    double dt = t - stats.last_report;
    if (dt < 5.0) return;
    double f = stats.frames ? (double)stats.frames : 1.0;
    fprintf(stderr, "rometal: %.1f fps | per frame: %.0f draws (%.0f UP), %.0f passes, %.0f KB uploaded, %.0f KB UP data, %.1f submits | texture uploads: %.0f direct, %.0f renamed whole, %.0f renamed+copied, %.0f in-pass, %.0f new storage | %u PSOs, %u ring chunks\n",
            stats.frames / dt, stats.draws / f, stats.up_draws / f, stats.encoders / f,
            stats.uploads_bytes / f / 1024.0, stats.ring_bytes / f / 1024.0, stats.submits / f,
            stats.up_direct / f, stats.up_rename_whole / f, stats.up_rename_copy / f, stats.up_in_pass / f, stats.up_new_textures / f,
            pso_count, ring_count);
    if (sprite_upscaler)
        fprintf(stderr, "rometal:   sprite textures upscaled: %.1f per frame\n", stats.sprite_upscales / f);
    if (scene_aa)
        fprintf(stderr, "rometal:   scene FXAA applied in %.0f%% of frames\n",
                stats.aa_frames ? 100.0 * stats.aa_applied / stats.aa_frames : 0.0);
    {
        /* Where a frame's CPU time goes: the frame interval is all of it;
         * rometal.so's share is the submits, less what it spent blocked on a
         * drawable or a free frame slot; the rest is the client and the
         * recording in d3d9.dll. */
        double interval = dt * 1000.0 / f;
        double encode = stats.submit_seconds * 1000.0 / f, blocked = stats.wait_seconds * 1000.0 / f;
        double client_wait = stats.client_blocked_seconds * 1000.0 / f;
        double capped = stats.capped_seconds * 1000.0 / f;
        if (sync_mode) client_wait = encode + capped;
        fprintf(stderr, "rometal:   CPU per frame: %.2f ms interval; client thread waits %.2f ms in rometal.so (%.2f ms of it the frame cap); encoding %.2f ms (%.2f ms of it blocked on display/GPU) on the %s thread\n",
                interval, client_wait, capped, encode, blocked, sync_mode ? "client's" : "encoding");
    }
    fprintf(stderr, "rometal:   GPU %.2f ms/frame; render-target uses moved ahead of the frame: %.1f/frame; depth stores skipped: %.1f/frame\n",
            atomic_exchange(&gpu_time_us, 0) / 1000.0 / f, stats.rt_versions / f, stats.depth_stores_skipped / f);
    fprintf(stderr, "rometal:   pass breaks per frame:");
    for (int i = 0; i < BREAK_COUNT; ++i) fprintf(stderr, " %s %.1f%s", break_names[i], stats.breaks[i] / f, i + 1 < BREAK_COUNT ? "," : "\n");
    for (int shown = 0; shown < 4; ++shown) {
        int best = -1;
        for (int i = 0; i < 32; ++i)
            if (transitions[i].count && (best < 0 || transitions[i].count > transitions[best].count)) best = i;
        if (best < 0) break;
        transition *t = &transitions[best];
        char a[64], b[64], c2[64], d2[64];
        describe_target(a, sizeof(a), t->from_color); describe_target(b, sizeof(b), t->from_depth);
        describe_target(c2, sizeof(c2), t->to_color); describe_target(d2, sizeof(d2), t->to_depth);
        fprintf(stderr, "rometal:   %.1f/frame: color %s + depth %s  ->  color %s + depth %s\n",
                t->count / f, a, b, c2, d2);
        t->count = 0;
    }
    memset(transitions, 0, sizeof(transitions));
    for (int i = 0; i < 8; ++i) {
        target_profile *p = &profiles[i];
        if (p->passes < (uint64_t)f) continue; /* under one pass a frame: not worth a line */
        char name[64];
        describe_target(name, sizeof(name), p->color_id);
        fprintf(stderr, "rometal:   target %s: %.1f passes/frame, %.1f draws/pass; starts: %.0f%% full clear, %.0f%% depth clear, %.0f%% load; %.1f partial clears/pass; touched x %d..%d y %d..%d\n",
                name, p->passes / f, (double)p->draws / p->passes,
                100.0 * p->full_clears / p->passes, 100.0 * p->depth_clears / p->passes,
                100.0 * p->no_clear / p->passes, (double)p->partial_clears / p->passes,
                p->min_x, p->max_x, p->min_y, p->max_y);
    }
    memset(profiles, 0, sizeof(profiles));
    current_profile = NULL;
    memset(&stats, 0, sizeof(stats));
    stats.last_report = t;
}


/* Gives render target or depth buffer tid new storage at scale ds, its
 * colour carried over (averaged down or drawn up); depth starts over. Used to
 * promote a render target the client draws with a depth buffer stored at a
 * larger scale (see cmd_set_targets). */
static int rescale_texture(uint32_t tid, uint32_t ds)
{
        texture_slot *t = &textures[tid];
        id<MTLTexture> old = t->texture;
        MTLTextureDescriptor *d = [[MTLTextureDescriptor alloc] init];
        d.textureType = old.textureType;
        d.pixelFormat = old.pixelFormat;
        d.width = t->width * ds;
        d.height = t->height * ds;
        d.mipmapLevelCount = old.mipmapLevelCount;
        d.usage = old.usage;
        d.storageMode = old.storageMode;
        id<MTLTexture> fresh = [device newTextureWithDescriptor:d];
        [d release];
        if (!fresh) { WARN("could not rescale texture %u to %ux", tid, ds); return 0; }
        id<MTLTexture> view = fresh;
        if (t->sampled != old) {
            int swz;
            MTLTextureSwizzleChannels sw = swizzle_for(t->format, &swz);
            view = [fresh newTextureViewWithPixelFormat:fresh.pixelFormat textureType:fresh.textureType
                    levels:NSMakeRange(0, fresh.mipmapLevelCount) slices:NSMakeRange(0, 1) swizzle:sw];
        } else {
            [view retain];
        }
        if (!is_depth_format(t->format)) {
            texture_slot from = *t, into = *t, *fromp = &from;
            into.texture = fresh;
            into.sampled = view;
            into.scale = ds;
            int32_t r[4] = { 0, 0, (int32_t)t->width, (int32_t)t->height }, *rp = r;
            with_temporary_target(&into, 0, 0, MTLLoadActionDontCare, MTLClearColorMake(0, 0, 0, 0),
                                  ^(uint32_t tw, uint32_t th) { blit_quad(fromp, 0, rp, tw, th, rp, 2); });
        }
        [t->sampled release]; /* command buffers hold what they use */
        [t->texture release];
        t->texture = fresh;
        t->sampled = view;
        t->scale = ds;
        t->content_version++;
        rebind_texture(tid);
        return 1;
}

/* An upscaler's first pass: every backbuffer pixel's decisions made once,
 * into the swapchain's 16-bit texture, ahead of the present that draws them.
 * `kind` is the analysis pipeline. */
static int xbr_corners_pass(swapchain_slot *s, texture_slot *bb, uint32_t pw, uint32_t ph, uint32_t kind)
{
    if (!s->xbr_corners || s->xbr_corners.width != pw || s->xbr_corners.height != ph) {
        [s->xbr_corners release];
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR16Uint
                                                                                      width:pw height:ph mipmapped:NO];
        d.storageMode = MTLStorageModePrivate;
        d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        s->xbr_corners = [device newTextureWithDescriptor:d];
        if (!s->xbr_corners) return 0;
    }
    pso_key key;
    memset(&key, 0, sizeof(key));
    key.kind = kind;
    key.color_format = MTLPixelFormatR16Uint;
    key.depth_format = MTLPixelFormatInvalid;
    key.write_mask = 0xf;
    id<MTLRenderPipelineState> pso = get_pso(&key);
    if (!pso) return 0;
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = s->xbr_corners;
    rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cmdbuf renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:pso];
    float bc[8] = { -1, 1, 1, -1, 0, 0, 1, 1 };
    [e setVertexBytes:bc length:sizeof(bc) atIndex:0];
    [e setFragmentTexture:bb->sampled atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [e endEncoding];
    return 1;
}

static void cmd_present(const romtl_cmd_present *c)
{
    texture_slot *bb = get_texture(c->backbuffer_id);
    swapchain_slot *s = c->swapchain_id < swapchain_cap ? &swapchains[c->swapchain_id] : NULL;
    if (pending_clear) { ensure_render(); }
    end_encoders();
    stats.frames++;
    if (bb && s && s->layer) {

        // How the compositor scales the drawable onto the screen. A whole
        // number of points per backbuffer pixel (fullscreen, and a window
        // the client sized to its backbuffer) is a whole number of screen
        // pixels too, so nearest keeps the client's pixels sharp where
        // bilinear blurs them. Any other scale (a window dragged to an odd
        // size, a display at a "looks like" resolution) is drawn at the
        // screen's pixel size too, with present_sharp_fs: flat pixels that
        // blend only along their seams, where nearest would make them uneven
        // and the compositor's bilinear would blur them all.
        //
        // Nearest is done here, not left to the layer's filter: once the
        // window covers the screen in the game's mode, macOS may hand the
        // drawable straight to the display, whose scaler smooths whatever the
        // layer says. So at a whole-number scale the drawable is the screen's
        // own pixel size and the present's nearest copy does the upscale,
        // leaving nothing for the compositor or the display to scale.
        CGSize view = s->layer.bounds.size;
        id<romtl_view_scale> window = s->metal_view ? [(id<romtl_view_scale>)s->metal_view window] : nil;
        double scale = window ? [window backingScaleFactor] : s->layer.contentsScale;
        if (scale < 1) scale = 1;
        if (view.width != s->view_w || view.height != s->view_h || scale != s->pixel_scale || s->nearest < 0 ||
            s->bb_w != bb->width || s->bb_h != bb->height || s->bb_scale != bb->scale) {
            double sx = view.width / bb->width, sy = view.height / bb->height;
            int nearest = sx >= 1 && sy >= 1 && fabs(sx - round(sx)) < 0.01 && fabs(sy - round(sy)) < 0.01;
            uint32_t dw = bb->width, dh = bb->height;
            if (nearest) {
                dw = (uint32_t)(bb->width * round(sx) * scale + 0.5);
                dh = (uint32_t)(bb->height * round(sy) * scale + 0.5);
            } else if (!sharp_disabled && view.width >= 1 && view.height >= 1) {
                dw = (uint32_t)(view.width * scale + 0.5);
                dh = (uint32_t)(view.height * scale + 0.5);
            }
            if (nearest != s->nearest || dw != s->width || dh != s->height)
                INFO("swapchain %u: %s scaling (%gx%g points at %gx for %ux%u drawn at %ux; drawable %ux%u)", c->swapchain_id,
                     dw < bb->width * bb->scale || dh < bb->height * bb->scale ? "averaged-down" :
                     upscaler != UPSCALE_NEAREST && dw > bb->width * bb->scale && dh > bb->height * bb->scale ?
                         (upscaler == UPSCALE_XBR ? "xBR" : upscaler == UPSCALE_MMPX ? "MMPX" : "Scale2x") :
                     nearest ? "nearest" : sharp_disabled ? "bilinear" : "sharp bilinear",
                     view.width, view.height, scale, bb->width, bb->height, bb->scale, dw, dh);
            s->layer.magnificationFilter = nearest ? kCAFilterNearest : kCAFilterLinear;
            if (dw != s->width || dh != s->height) {
                s->layer.drawableSize = CGSizeMake(dw, dh);
                s->width = dw;
                s->height = dh;
            }
            s->nearest = nearest;
            s->pixel_scale = scale;
            s->view_w = view.width;
            s->view_h = view.height;
            s->bb_w = bb->width;
            s->bb_scale = bb->scale;
            s->bb_h = bb->height;
        }
        int sync = c->sync_interval != 0;
        if (sync != s->sync) {
            s->layer.displaySyncEnabled = sync ? YES : NO;
            s->sync = sync;
        }
        double w0 = stats_enabled ? now_seconds() : 0;
        id<CAMetalDrawable> drawable = [s->layer nextDrawable];
        if (stats_enabled) stats.wait_seconds += now_seconds() - w0;
        if (drawable) {
            ensure_cmdbuf();
            /* A drawable a whole number of times the backbuffer's storage is
             * a nearest copy; anything else, smaller (a backbuffer drawn at
             * more than the screen shows) or a fractional scale, is sharp
             * bilinear, which below 1x is plain bilinear. Growing, xBR when
             * asked for. */
            uint32_t pw = bb->width * bb->scale, ph = bb->height * bb->scale;
            int whole = s->width >= pw && s->height >= ph && s->width % pw == 0 && s->height % ph == 0;
            int shrinking = s->width < pw || s->height < ph;
            int growing = s->width > pw && s->height > ph;
            uint32_t analysis = upscaler == UPSCALE_XBR ? 5 : upscaler == UPSCALE_MMPX ? 7 : upscaler == UPSCALE_SCALE2X ? 8 : 0;
            int xbr = analysis && growing && xbr_corners_pass(s, bb, pw, ph, analysis);
            int sharp = !xbr && !whole && (!sharp_disabled || shrinking);
            MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
            rp.colorAttachments[0].texture = drawable.texture;
            // The compositor reads alpha. Keep it at 1 even if the game's
            // backbuffer has unused alpha bits. Mask alpha only on this final pass.
            rp.colorAttachments[0].loadAction = composited ? MTLLoadActionClear : MTLLoadActionDontCare;
            if (composited) rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
            rp.colorAttachments[0].storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> e = [cmdbuf renderCommandEncoderWithDescriptor:rp];
            pso_key key;
            memset(&key, 0, sizeof(key));
            key.kind = xbr ? (upscaler == UPSCALE_XBR ? 4 : 6) : sharp ? 3 : 2;
            key.color_format = MTLPixelFormatBGRA8Unorm;
            key.depth_format = MTLPixelFormatInvalid;
            key.write_mask = composited ? 0x7 : 0xf;
            id<MTLRenderPipelineState> pso = get_pso(&key);
            if (pso) {
                [e setRenderPipelineState:pso];
                float bc[8] = { -1, 1, 1, -1, 0, 0, 1, 1 };
                [e setVertexBytes:bc length:sizeof(bc) atIndex:0];
                [e setFragmentTexture:bb->sampled atIndex:0];
                if (xbr) [e setFragmentTexture:s->xbr_corners atIndex:1];
                [e setFragmentSamplerState:whole ? blit_sampler_nearest : blit_sampler_linear atIndex:0];
                [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            }
            [e endEncoding];
            [cmdbuf presentDrawable:drawable];
            mark_used_texture(bb);
        } else {
            WARN_ONCE("no drawable to present into");
        }
    }
    commit(0);
    if (stats_enabled) report_stats();
}

/* ---- the stream ------------------------------------------------------------------- */

/* ---- scene anti-aliasing ---------------------------------------------------------
 *
 * FXAA blurs text, so it is not run on the finished frame. The client draws
 * its world first — ground, models, characters, effects, depth-tested — and
 * its interface over it, without the depth test. The whole frame is in the
 * stream before it is executed, so the end of the world can be found: the
 * last draw into the backbuffer being presented with the depth test on. Once
 * that has executed, the backbuffer goes through FXAA into fresh storage,
 * and everything after it — the interface — is drawn onto that, untouched.
 * A frame split across streams by an early submit is only seen from its
 * last one; ROMETAL_STATS says how often AA found its point.
 */
static const uint8_t *aa_after;   /* apply once this command has executed */
static uint32_t aa_target;        /* the backbuffer it applies to */

static void find_aa_point(const uint8_t *from, const uint8_t *end)
{
    aa_after = NULL;
    if (!from) return;
    /* Which backbuffer this frame presents. */
    uint32_t bb = 0;
    const uint8_t *present = NULL;
    for (const uint8_t *p = from; p + sizeof(romtl_cmd) <= end;) {
        const romtl_cmd *h = (const romtl_cmd *)p;
        if (h->size < sizeof(romtl_cmd) || p + h->size > end) return;
        if (h->op == ROMTL_OP_PRESENT) { bb = ((const romtl_cmd_present *)h)->backbuffer_id; present = p; break; }
        p += h->size;
    }
    if (!present || !bb) return;
    /* The last depth-tested draw into it, from the state in force now. */
    uint32_t color = target_color, depth = depth_detached ? 0 : target_depth;
    int z = st_ds.depth_enable != 0;
    for (const uint8_t *p = from; p < present;) {
        const romtl_cmd *h = (const romtl_cmd *)p;
        switch (h->op) {
        case ROMTL_OP_SET_TARGETS: {
            const romtl_cmd_set_targets *c = (const void *)h;
            color = c->color_id;
            depth = c->depth_id;
            break;
        }
        case ROMTL_OP_SET_DEPTH_STENCIL: z = ((const romtl_cmd_set_depth_stencil *)h)->depth_enable != 0; break;
        case ROMTL_OP_DRAW: case ROMTL_OP_DRAW_INDEXED: case ROMTL_OP_DRAW_UP: case ROMTL_OP_DRAW_INDEXED_UP:
            if (z && depth && color == bb) aa_after = p;
            break;
        default:
            break;
        }
        p += h->size;
    }
    aa_target = bb;
}

static void apply_scene_aa(void)
{
    texture_slot *t = get_texture(aa_target);
    if (!t || !(t->flags & ROMTL_TEX_RENDER_TARGET) || t->texture.textureType != MTLTextureType2D) return;
    pso_key key;
    memset(&key, 0, sizeof(key));
    key.kind = 9;
    key.color_format = t->texture.pixelFormat;
    key.depth_format = MTLPixelFormatInvalid;
    key.write_mask = 0xf;
    id<MTLRenderPipelineState> pso = get_pso(&key);
    if (!pso) return;
    if (pending_clear) ensure_render();
    end_render_for(BREAK_TEMP_TARGET);
    end_blit();
    ensure_cmdbuf();
    id<MTLTexture> fresh = texture_like(t);
    if (!fresh) return;
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = fresh;
    rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cmdbuf renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:pso];
    float bc[8] = { -1, 1, 1, -1, 0, 0, 1, 1 };
    [e setVertexBytes:bc length:sizeof(bc) atIndex:0];
    [e setFragmentTexture:t->sampled atIndex:0];
    [e setFragmentSamplerState:blit_sampler_linear atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [e endEncoding];
    /* The backbuffer is the new storage from here on; draws already encoded
     * keep the old, which the pool takes back once they have run. */
    id<MTLTexture> old = t->texture;
    uint64_t busy_until = t->last_used > current_serial ? t->last_used : current_serial;
    if (t->sampled != old) {
        int swz;
        MTLTextureSwizzleChannels sw = swizzle_for(t->format, &swz);
        [t->sampled release];
        t->sampled = [fresh newTextureViewWithPixelFormat:fresh.pixelFormat textureType:fresh.textureType
                      levels:NSMakeRange(0, fresh.mipmapLevelCount) slices:NSMakeRange(0, 1) swizzle:sw];
    } else {
        [t->sampled release]; /* the second reference to old */
        t->sampled = [fresh retain];
    }
    t->texture = fresh;
    retire_texture(t, old, busy_until);
    rebind_texture(aa_target);
    mark_used_texture(t);
    t->content_version++;
    t->main_write = current_serial;
    t->pending_gpu_write = current_serial;
    dirty = DIRTY_ALL;
    static int logged_first;
    if (!logged_first++) INFO("scene FXAA: applied to backbuffer %u before the interface", aa_target);
    stats.aa_applied++;
}

static uint32_t execute_stream(const uint8_t *data, uint32_t size)
{
    const uint8_t *p = data, *end = data + size;
    if (scene_aa) find_aa_point(data, end);
    while (p + sizeof(romtl_cmd) <= end) {
        const romtl_cmd *h = (const romtl_cmd *)p;
        if (h->size < sizeof(romtl_cmd) || p + h->size > end || (h->size & 3)) {
            WARN("corrupt command stream at offset %u (op %u size %u)", (uint32_t)(p - data), h->op, h->size);
            stream_next = stream_end = NULL;
            return ROMTL_ERR_STREAM;
        }
        stream_next = p + h->size;
        stream_end = end;
        switch (h->op) {
        case ROMTL_OP_NOP: break;
        case ROMTL_OP_CREATE_TEXTURE: cmd_create_texture((const void *)h); break;
        case ROMTL_OP_DESTROY_TEXTURE: cmd_destroy_texture(((const romtl_cmd_id *)h)->id); break;
        case ROMTL_OP_UPLOAD_TEXTURE: cmd_upload_texture((const void *)h); break;
        case ROMTL_OP_GENERATE_MIPS: cmd_generate_mips(((const romtl_cmd_id *)h)->id); break;
        case ROMTL_OP_CREATE_BUFFER: cmd_create_buffer((const void *)h); break;
        case ROMTL_OP_DESTROY_BUFFER: cmd_destroy_buffer(((const romtl_cmd_id *)h)->id); break;
        case ROMTL_OP_UPLOAD_BUFFER: cmd_upload_buffer((const void *)h); break;
        case ROMTL_OP_SET_TARGETS: cmd_set_targets((const void *)h); break;
        case ROMTL_OP_CLEAR: cmd_clear((const void *)h); break;
        case ROMTL_OP_SET_VIEWPORT: st_viewport = *(const romtl_cmd_set_viewport *)h; dirty |= DIRTY_VIEWPORT; break;
        case ROMTL_OP_SET_SCISSOR: st_scissor = *(const romtl_cmd_set_scissor *)h; dirty |= DIRTY_SCISSOR; break;
        case ROMTL_OP_SET_BLEND: st_blend = *(const romtl_cmd_set_blend *)h; dirty |= DIRTY_PSO; break;
        case ROMTL_OP_SET_DEPTH_STENCIL: st_ds = *(const romtl_cmd_set_depth_stencil *)h; dirty |= DIRTY_DSS; break;
        case ROMTL_OP_SET_RASTER: st_raster = *(const romtl_cmd_set_raster *)h; dirty |= DIRTY_RASTER; break;
        case ROMTL_OP_SET_TEXTURE: {
            const romtl_cmd_set_texture *c = (const void *)h;
            if (c->stage < 8) { st_texture[c->stage] = c->id; dirty |= DIRTY_TEXTURES; dirty_texture_mask |= 1u << c->stage; }
            break;
        }
        case ROMTL_OP_SET_SAMPLER: {
            const romtl_cmd_set_sampler *c = (const void *)h;
            if (c->stage < 8) { st_sampler[c->stage] = *c; dirty |= DIRTY_SAMPLERS; dirty_sampler_mask |= 1u << c->stage; }
            break;
        }
        case ROMTL_OP_SET_VS_TRANSFORM: st_xf = ((const romtl_cmd_set_vs_transform *)h)->data; dirty |= DIRTY_XF; break;
        case ROMTL_OP_SET_VS_FIXED: st_fixed = ((const romtl_cmd_set_vs_fixed *)h)->data; dirty |= DIRTY_FIXED; break;
        case ROMTL_OP_SET_VS_LIGHTS: st_lights = ((const romtl_cmd_set_vs_lights *)h)->data; dirty |= DIRTY_LIGHTS; break;
        case ROMTL_OP_SET_PS_CONSTANTS: st_ps = ((const romtl_cmd_set_ps_constants *)h)->data; dirty |= DIRTY_PS; break;
        case ROMTL_OP_SET_VERTEX_BUFFER: {
            const romtl_cmd_set_vertex_buffer *c = (const void *)h;
            st_vb = c->id; st_vb_offset = c->offset;
            break;
        }
        case ROMTL_OP_SET_INDEX_BUFFER: {
            const romtl_cmd_set_index_buffer *c = (const void *)h;
            st_ib = c->id; st_ib_size = c->index_size == 4 ? 4 : 2;
            break;
        }
        case ROMTL_OP_DRAW: cmd_draw((const void *)h); break;
        case ROMTL_OP_DRAW_INDEXED: cmd_draw_indexed((const void *)h); break;
        case ROMTL_OP_DRAW_UP: cmd_draw_up((const void *)h); break;
        case ROMTL_OP_DRAW_INDEXED_UP: cmd_draw_indexed_up((const void *)h); break;
        case ROMTL_OP_STRETCH_RECT: cmd_stretch_rect((const void *)h); break;
        case ROMTL_OP_COLOR_FILL: cmd_color_fill((const void *)h); break;
        case ROMTL_OP_PRESENT:
            cmd_present((const void *)h);
            if (scene_aa) { stats.aa_frames++; find_aa_point(stream_next, end); }
            break;
        case ROMTL_OP_DETACH_WINDOW: end_encoders(); detach_window(((const romtl_cmd_id *)h)->id); break;
        default:
            WARN("unknown command %u", h->op);
            break;
        }
        if ((const uint8_t *)h == aa_after) { aa_after = NULL; apply_scene_aa(); }
        p += h->size;
    }
    stream_next = stream_end = NULL;
    aa_after = NULL;
    return ROMTL_OK;
}

/* ---- unix calls ----------------------------------------------------------------- */

static NTSTATUS_T call_init(void *args)
{
    romtl_init_params *p = args;
    @autoreleasepool {
        const char *lvl = getenv("ROMETAL_LOG");
        if (lvl) log_level = atoi(lvl);
        const char *st = getenv("ROMETAL_STATS");
        stats_enabled = st && *st && *st != '0';
        const char *comp = getenv("ROMETAL_COMPOSITED");
        composited = !comp || strcmp(comp, "0") != 0;
        const char *nr = getenv("ROMETAL_NO_RENAME");
        rename_disabled = nr && *nr && *nr != '0';
        const char *sh = getenv("ROMETAL_SHARP");
        sharp_disabled = sh && *sh == '0';
        const char *up = getenv("ROMETAL_UPSCALER");
        if (up && !strcasecmp(up, "xbr")) upscaler = UPSCALE_XBR;
        else if (up && !strcasecmp(up, "mmpx")) upscaler = UPSCALE_MMPX;
        else if (up && !strcasecmp(up, "scale2x")) upscaler = UPSCALE_SCALE2X;
        const char *sp = getenv("ROMETAL_SPRITES");
        const char *aa = getenv("ROMETAL_AA");
        scene_aa = aa && !strcasecmp(aa, "fxaa");
        if (sp && !strcasecmp(sp, "mmpx")) sprite_upscaler = SPRITES_MMPX;
        else if (sp && !strcasecmp(sp, "xbr")) sprite_upscaler = SPRITES_XBR;
        const char *rs = getenv("ROMETAL_RENDER_SCALE");
        if (rs && atoi(rs) >= 1) render_scale = atoi(rs) > 4 ? 4 : (uint32_t)atoi(rs);
        /* Upscaled sprites need a target with the pixels to show them: at 1x
         * there is none, and sprite upscaling is off. */
        if (sprite_upscaler && render_scale < 2) {
            INFO("sprite upscaling needs ROMETAL_RENDER_SCALE of 2 or more; off at 1x");
            sprite_upscaler = SPRITES_OFF;
        }
        const char *st2 = getenv("ROMETAL_SHARP_TEXELS");
        sharp_texels_disabled = st2 && *st2 == '0';
        const char *sy = getenv("ROMETAL_SYNC");
        sync_mode = sy && *sy && *sy != '0';
        const char *fc = getenv("ROMETAL_FRAME_CAP");
        if (fc && atoi(fc) > 0) frame_cap = atoi(fc) > 1000 ? 1000 : (uint32_t)atoi(fc);
        if (frame_cap) INFO("frame cap: %u fps", frame_cap);
        const char *rv = getenv("ROMETAL_RT_VERSIONS");
        rt_versions_disabled = !(rv && *rv && *rv != '0');
        p->log_level = (uint32_t)log_level;
        if (p->version != ROMTL_PROTOCOL_VERSION) {
            WARN("protocol mismatch: d3d9.dll speaks %u, rometal.so %u", p->version, ROMTL_PROTOCOL_VERSION);
            p->status = ROMTL_ERR_VERSION;
            return 0;
        }
        if (!device) {
            device = MTLCreateSystemDefaultDevice();
            if (!device) { p->status = ROMTL_ERR_NO_DEVICE; return 0; }
            queue = [device newCommandQueueWithMaxCommandBufferCount:64];
            dispatch_data_t blob = dispatch_data_create(ffp_metallib, sizeof(ffp_metallib), NULL,
                                                        DISPATCH_DATA_DESTRUCTOR_DEFAULT);
            NSError *err = nil;
            library = [device newLibraryWithData:blob error:&err];
            dispatch_release(blob);
            if (!library) {
                WARN("shader library failed to load: %s", err ? [[err localizedDescription] UTF8String] : "?");
                [device release]; device = nil;
                p->status = ROMTL_ERR_NO_DEVICE;
                return 0;
            }
            fn_ffp_vs = [library newFunctionWithName:@"ffp_vs"];
            fn_ffp_fs = [library newFunctionWithName:@"ffp_fs"];
            fn_blit_vs = [library newFunctionWithName:@"blit_vs"];
            fn_blit_fs = [library newFunctionWithName:@"blit_fs"];
            fn_clear_vs = [library newFunctionWithName:@"clear_vs"];
            fn_clear_fs = [library newFunctionWithName:@"clear_fs"];
            fn_present_sharp_fs = [library newFunctionWithName:@"present_sharp_fs"];
            fn_present_xbr_fs = [library newFunctionWithName:@"present_xbr_fs"];
            fn_xbr_analyze_fs = [library newFunctionWithName:@"xbr_analyze_fs"];
            fn_present_subpixel_fs = [library newFunctionWithName:@"present_subpixel_fs"];
            fn_mmpx_analyze_fs = [library newFunctionWithName:@"mmpx_analyze_fs"];
            fn_scale2x_analyze_fs = [library newFunctionWithName:@"scale2x_analyze_fs"];
            fn_fxaa_fs = [library newFunctionWithName:@"fxaa_fs"];

            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                         width:1 height:1 mipmapped:NO];
            d.storageMode = MTLStorageModeShared;
            dummy_texture = [device newTextureWithDescriptor:d];
            uint32_t black = 0xff000000u;
            [dummy_texture replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&black bytesPerRow:4];

            MTLSamplerDescriptor *sd = [[MTLSamplerDescriptor alloc] init];
            sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
            sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
            blit_sampler_linear = [device newSamplerStateWithDescriptor:sd];
            sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterNearest;
            blit_sampler_nearest = [device newSamplerStateWithDescriptor:sd];
            [sd release];

            frames_in_flight = dispatch_semaphore_create(3);

            /* Defaults, so a draw before any state arrives is well defined. */
            st_blend.write_mask = 0xf;
            st_ds.depth_func = 4;
            for (int s = 0; s < 8; ++s) {
                st_sampler[s].min_filter = st_sampler[s].mag_filter = 1;
                st_sampler[s].address_u = st_sampler[s].address_v = st_sampler[s].address_w = 1;
            }
            for (int s = 0; s < 8; ++s) st_fixed.texcoord_type[s] = ROMTL_DECL_NONE;
            st_fixed.position_type = ROMTL_DECL_FLOAT3;
            st_fixed.normal_type = st_fixed.diffuse_type = st_fixed.specular_type = st_fixed.psize_type = ROMTL_DECL_NONE;
            st_ps.stage[0].color_op = 1;
            st_ps.alpha_func = 8;
        }
        snprintf(p->device_name, sizeof(p->device_name), "%s", [[device name] UTF8String]);
        p->max_texture_size = 16384;
        p->recommended_working_set = [device recommendedMaxWorkingSetSize];
        p->status = ROMTL_OK;
        INFO("Metal device: %s", p->device_name);
    }
    return 0;
}

static NTSTATUS_T call_shutdown(void *args)
{
    (void)args;
    drain();
    @autoreleasepool {
        commit(1);
        for (uint32_t i = 0; i < swapchain_cap; ++i) detach_window(i);
    }
    return 0;
}

/*
 * The encoding thread. Executing a stream — turning it into Metal calls —
 * is about as much CPU as the client's own recording of it, and under
 * Rosetta both are slow. Done on the client's thread it adds to every frame;
 * done here it overlaps with the client recording the next one. Only one
 * thread ever touches the Metal state: this one, or the client's after a
 * drain, for the calls that need an answer.
 */
#define QUEUE_SIZE 8

typedef struct queued_stream { const uint8_t *data; uint32_t size, flags; } queued_stream;

static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t queue_done = PTHREAD_COND_INITIALIZER;
static queued_stream stream_queue[QUEUE_SIZE];
static int queue_head, queue_count;
static const uint8_t *executing;       /* the stream the worker is on, NULL when idle */
static int async_started;

static void execute_submitted(const uint8_t *data, uint32_t size, uint32_t flags)
{
    @autoreleasepool {
        double t0 = stats_enabled ? now_seconds() : 0;
        execute_stream(data, size);
        if (flags & (ROMTL_SUBMIT_COMMIT | ROMTL_SUBMIT_WAIT)) {
            if (pending_clear) ensure_render();
            commit((flags & ROMTL_SUBMIT_WAIT) != 0);
        }
        if (stats_enabled) stats.submit_seconds += now_seconds() - t0;
    }
}

static void *worker_main(void *arg)
{
    (void)arg;
    pthread_setname_np("rometal-encoder");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    pthread_mutex_lock(&queue_lock);
    for (;;) {
        while (!queue_count) pthread_cond_wait(&queue_ready, &queue_lock);
        queued_stream q = stream_queue[queue_head];
        queue_head = (queue_head + 1) % QUEUE_SIZE;
        queue_count--;
        executing = q.data;
        pthread_mutex_unlock(&queue_lock);

        execute_submitted(q.data, q.size, q.flags);

        pthread_mutex_lock(&queue_lock);
        executing = NULL;
        pthread_cond_broadcast(&queue_done);
    }
    return NULL;
}

/* Whether the worker still has `data` queued or in hand. Call with the lock. */
static int stream_busy(const uint8_t *data)
{
    if (!data) return 0;
    if (executing == data) return 1;
    for (int i = 0; i < queue_count; ++i)
        if (stream_queue[(queue_head + i) % QUEUE_SIZE].data == data) return 1;
    return 0;
}

/* Waits until every submitted stream has been executed. After it, the
 * caller's thread may use the Metal state until it submits again. */
static void drain(void)
{
    if (!async_started) return;
    pthread_mutex_lock(&queue_lock);
    while (queue_count || executing) pthread_cond_wait(&queue_done, &queue_lock);
    pthread_mutex_unlock(&queue_lock);
}

/* Holds the client's thread at the end of a frame until the next one is due,
 * on a clock of deadlines a frame interval apart, so the rate does not drift
 * with how long each frame took. A client more than a frame late starts the
 * clock over instead of racing to catch up. The frame has been queued by
 * then, so the encoding thread and the GPU carry on with it meanwhile. */
static void pace_frame(void)
{
    static uint64_t next, period;
    if (!period) {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        period = (uint64_t)(1e9 / frame_cap * tb.denom / tb.numer);
    }
    uint64_t now = mach_absolute_time();
    if (!next || now >= next + period) {
        next = now + period;
        return;
    }
    if (now < next) {
        double t0 = stats_enabled ? now_seconds() : 0;
        mach_wait_until(next);
        if (stats_enabled) {
            double held = now_seconds() - t0;
            stats.capped_seconds += held;
            stats.client_blocked_seconds += held;
        }
    }
    next += period;
}

static NTSTATUS_T call_submit(void *args)
{
    romtl_submit_params *p = args;
    if (!device) { p->status = ROMTL_ERR_NO_DEVICE; return 0; }
    p->status = ROMTL_OK;
    stats.submits++;
    if (sync_mode) {
        execute_submitted(GUEST_PTR(p->data), p->size, p->flags);
        if (frame_cap && (p->flags & ROMTL_SUBMIT_FRAME)) pace_frame();
        return 0;
    }
    if (!async_started) {
        pthread_t t;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 8u << 20);
        if (pthread_create(&t, &attr, worker_main, NULL) == 0) {
            pthread_detach(t);
            async_started = 1;
        } else {
            WARN("could not start the encoding thread; encoding on the client's");
            sync_mode = 1;
            execute_submitted(GUEST_PTR(p->data), p->size, p->flags);
            return 0;
        }
        pthread_attr_destroy(&attr);
    }
    double t0 = now_seconds();
    pthread_mutex_lock(&queue_lock);
    while (queue_count == QUEUE_SIZE) pthread_cond_wait(&queue_done, &queue_lock);
    if (p->size || p->flags) {
        stream_queue[(queue_head + queue_count) % QUEUE_SIZE] = (queued_stream){ GUEST_PTR(p->data), p->size, p->flags };
        queue_count++;
        pthread_cond_signal(&queue_ready);
    }
    if (p->flags & (ROMTL_SUBMIT_WAIT | ROMTL_SUBMIT_DRAIN)) {
        while (queue_count || executing) pthread_cond_wait(&queue_done, &queue_lock);
    } else {
        /* The client may write into its next buffer once nothing reads it. */
        const uint8_t *next = GUEST_PTR(p->next);
        while (stream_busy(next)) pthread_cond_wait(&queue_done, &queue_lock);
    }
    pthread_mutex_unlock(&queue_lock);
    if (stats_enabled) stats.client_blocked_seconds += now_seconds() - t0;
    if (frame_cap && (p->flags & ROMTL_SUBMIT_FRAME)) pace_frame();
    return 0;
}

static NTSTATUS_T call_detach_window(void *args)
{
    romtl_detach_window_params *p = args;
    drain();
    @autoreleasepool {
        end_encoders();
        detach_window(p->swapchain_id);
    }
    return 0;
}

static NTSTATUS_T call_readback(void *args)
{
    romtl_readback_params *p = args;
    drain();
    @autoreleasepool {
        texture_slot *t = get_texture(p->texture_id);
        p->status = ROMTL_ERR_BAD_ID;
        if (!t || p->level >= t->levels || is_depth_format(t->format)) return 0;
        uint32_t lw = t->width >> p->level, lh = t->height >> p->level;
        if (!lw) lw = 1;
        if (!lh) lh = 1;
        uint32_t w = p->width, h = p->height;
        if (p->x >= lw || p->y >= lh) return 0;
        if (p->x + w > lw) w = lw - p->x;
        if (p->y + h > lh) h = lh - p->y;
        uint32_t bpp = storage_bpp(t->format);
        uint32_t row, rows;
        if (is_block_format(t->format)) { row = ((w + 3) / 4) * bpp; rows = (h + 3) / 4; }
        else { row = w * bpp; rows = h; }

        if (pending_clear) ensure_render();
        id<MTLTexture> from = t->texture;
        uint32_t fx = p->x, fy = p->y, face = p->face, level = p->level;
        id<MTLTexture> down = nil;
        if (t->scale > 1) {
            /* Stored at render_scale: bring the rect down to the client's
             * pixels first, averaging the block each one became. */
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:t->texture.pixelFormat
                                                                                          width:w height:h mipmapped:NO];
            d.storageMode = MTLStorageModePrivate;
            d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
            down = [device newTextureWithDescriptor:d];
            if (!down) return 0;
            texture_slot into = temporary_slot(down);
            int32_t sr[4] = { (int32_t)p->x, (int32_t)p->y, (int32_t)(p->x + w), (int32_t)(p->y + h) }, *srp = sr;
            int32_t dr[4] = { 0, 0, (int32_t)w, (int32_t)h }, *drp = dr;
            with_temporary_target(&into, 0, 0, MTLLoadActionDontCare, MTLClearColorMake(0, 0, 0, 0),
                                  ^(uint32_t tw, uint32_t th) { blit_quad(t, p->level, srp, tw, th, drp, 2); });
            from = down;
            fx = fy = face = level = 0;
        }
        id<MTLBuffer> staging = [device newBufferWithLength:(NSUInteger)row * rows options:MTLResourceStorageModeShared];
        id<MTLBlitCommandEncoder> b = ensure_blit();
        [b copyFromTexture:from sourceSlice:face sourceLevel:level
              sourceOrigin:MTLOriginMake(fx, fy, 0) sourceSize:MTLSizeMake(w, h, 1)
                  toBuffer:staging destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:(NSUInteger)row * rows];
        [down release];
        commit(1);
        uint8_t *dst = GUEST_PTR(p->dst);
        const uint8_t *src = [staging contents];
        for (uint32_t y = 0; y < rows; ++y) memcpy(dst + (size_t)y * p->dst_pitch, src + (size_t)y * row, row);
        [staging release];
        p->status = ROMTL_OK;
    }
    return 0;
}

static NTSTATUS_T call_log(void *args)
{
    romtl_log_params *p = args;
    const char *text = GUEST_PTR(p->text);
    if (text) fprintf(stderr, "rometal: %.*s\n", (int)p->length, text);
    return 0;
}

__attribute__((visibility("default")))
const unixlib_entry_t __wine_unix_call_funcs[ROMTL_CALL_COUNT] = {
    call_init, call_shutdown, call_attach_window, call_submit, call_readback, call_log, call_detach_window,
};

/* Every parameter block is made of fixed-width fields and guest addresses
 * travel as uint32_t, so 32-bit callers need no thunks: the same functions
 * serve both tables. */
__attribute__((visibility("default")))
const unixlib_entry_t __wine_unix_call_wow64_funcs[ROMTL_CALL_COUNT] = {
    call_init, call_shutdown, call_attach_window, call_submit, call_readback, call_log, call_detach_window,
};
