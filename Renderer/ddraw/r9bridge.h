// What ROMetal's ddraw.dll needs from its Direct3D 9 device, in types that
// carry no Direct3D header with them.
//
// The DirectDraw 7 / Direct3D 7 front end and ROMetal's Direct3D 9 cannot
// share a translation unit: d3d.h and d3d9.h define the same enums and
// structs differently. So the front end (ddraw.cpp, surface.cpp, device7.cpp)
// includes only ddraw.h and d3d.h, and reaches the D3D9 device — the one in
// Renderer/d3d9, compiled into this DLL as well — through these functions,
// which r9bridge.cpp implements on the D3D9 side.
//
// Handles are opaque. Numbers that D3D7 and D3D9 share (render states, stage
// states, primitive types, matrices, viewports, lights, materials) pass
// through as DWORDs and pointers to identically laid out structs.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>

namespace r9 {

struct Device;  // a rometal::Device
struct Texture; // a rometal::Texture: a 2D texture with its levels
struct Surface; // a rometal::Surface: a texture level, render target or depth buffer
struct StateBlock;

// The pixel formats ddraw.dll creates resources in; the subset of D3DFORMAT
// it uses.
enum Format : uint32_t {
    FMT_UNKNOWN = 0,
    FMT_X8R8G8B8,
    FMT_A8R8G8B8,
    FMT_R5G6B5,
    FMT_X1R5G5B5,
    FMT_A1R5G5B5,
    FMT_A4R4G4B4,
    FMT_X4R4G4B4,
    FMT_D16,
    FMT_D24X8,
    FMT_D24S8,
    FMT_D32,
};

uint32_t FormatBytes(Format f); // bytes per pixel

// ROMetal's log (ROMETAL_LOG levels: 1 warnings, 2 info, 3 debug).
void Log(int level, const char *text);

struct AdapterInfo {
    char deviceName[128];
    uint32_t maxTextureSize;
    uint64_t videoMemory;
};

// Starts rometal.so (once) and describes the GPU. False when ROMetal's Metal
// side is not there, in which case DirectDraw creation fails.
bool Init(AdapterInfo *out);

// The display modes the primary monitor offers at 32 bits, deduplicated by
// size and refresh rate.
struct Mode { uint32_t width, height, refresh; };
uint32_t ModeCount();
bool GetMode(uint32_t index, Mode *out);

// ---- the device -----------------------------------------------------------------

// A device presenting into `window`, with a backbuffer of width x height.
// Fullscreen takes the display (ROMetal's swapchain does the mode change and
// the window); windowed draws into the window's Metal layer.
Device *CreateDevice(HWND window, uint32_t width, uint32_t height, bool fullscreen, bool multithreaded);
void DestroyDevice(Device *device);

Surface *BackBuffer(Device *device); // not referenced: lives as long as the device

HRESULT Present(Device *device);

// ---- resources -------------------------------------------------------------------

// Every Create returns a handle holding one reference, released with Release.
Texture *CreateTexture(Device *device, uint32_t width, uint32_t height, uint32_t levels, Format format, bool renderTarget);
Surface *CreateRenderTarget(Device *device, uint32_t width, uint32_t height, Format format);
Surface *CreateDepthStencil(Device *device, uint32_t width, uint32_t height, Format format);
void Release(Texture *texture);
void Release(Surface *surface);

uint32_t TextureLevels(Texture *texture);
Surface *TextureLevel(Texture *texture, uint32_t level); // not referenced

struct SurfaceInfo {
    uint32_t width, height;
    Format format;
    bool renderTarget, depth;
};
void Describe(Surface *surface, SurfaceInfo *out);

// The surface's system-memory copy, where locks point. Raw: no readback,
// no upload. Null for a depth buffer.
uint8_t *SurfaceData(Surface *surface, uint32_t *pitch);
// Brings the system copy up to date with the GPU when the GPU has newer
// contents (a render target, or a texture something was copied into on the
// GPU). Waits for every draw before it.
bool SurfaceSync(Surface *surface);
// Records an upload of rect (the whole surface when null) from the system copy.
void SurfaceUpload(Surface *surface, const RECT *rect);

// GDI on a surface: a DIB holding its contents, copied back and uploaded on release.
HRESULT SurfaceGetDC(Surface *surface, HDC *dc);
HRESULT SurfaceReleaseDC(Surface *surface, HDC dc);

// ---- copies ---------------------------------------------------------------------

// A copy between two GPU surfaces, scaled when the rects differ.
HRESULT StretchRect(Device *device, Surface *src, const RECT *srcRect, Surface *dst, const RECT *dstRect, bool linear);
HRESULT ColorFill(Device *device, Surface *surface, const RECT *rect, DWORD argb);

// Draws srcRect of a texture's top level into dstRect of `target`, as a
// sprite: no depth, no fog, discarding texels whose alpha is 0 when `keyed`.
// Leaves every piece of device state, the targets among it, as it found it.
HRESULT DrawTextureRect(Device *device, Texture *texture, const RECT *srcRect, const RECT *dstRect, bool keyed,
                        Surface *target);

// ---- state and drawing ---------------------------------------------------------

// Sets the targets; the viewport becomes the whole of `color`, as in D3D9.
HRESULT SetRenderTarget(Device *device, Surface *color, Surface *depth);
HRESULT BeginScene(Device *device);
HRESULT EndScene(Device *device);
HRESULT Clear(Device *device, DWORD count, const void *d3drects, DWORD flags, DWORD color, float z, DWORD stencil);

HRESULT SetRenderState(Device *device, DWORD state, DWORD value);
HRESULT GetRenderState(Device *device, DWORD state, DWORD *value);
HRESULT SetTextureStageState(Device *device, DWORD stage, DWORD type, DWORD value);
HRESULT GetTextureStageState(Device *device, DWORD stage, DWORD type, DWORD *value);
HRESULT SetSamplerState(Device *device, DWORD sampler, DWORD type, DWORD value);
HRESULT SetTexture(Device *device, DWORD stage, Texture *texture);

// D3D9 numbering: D3DTS_WORLD is 256, VIEW 2, PROJECTION 3, TEXTUREn 16 + n.
HRESULT SetTransform(Device *device, DWORD state, const void *matrix);
HRESULT GetTransform(Device *device, DWORD state, void *matrix);
HRESULT MultiplyTransform(Device *device, DWORD state, const void *matrix);
HRESULT SetViewport(Device *device, const void *viewport);
HRESULT GetViewport(Device *device, void *viewport);
HRESULT SetMaterial(Device *device, const void *material);
HRESULT GetMaterial(Device *device, void *material);
HRESULT SetLight(Device *device, DWORD index, const void *light);
HRESULT GetLight(Device *device, DWORD index, void *light);
HRESULT LightEnable(Device *device, DWORD index, BOOL enable);
HRESULT GetLightEnable(Device *device, DWORD index, BOOL *enable);
HRESULT SetClipPlane(Device *device, DWORD index, const float *plane);
HRESULT GetClipPlane(Device *device, DWORD index, float *plane);

HRESULT SetFVF(Device *device, DWORD fvf);
UINT FVFStride(DWORD fvf);
HRESULT DrawPrimitiveUP(Device *device, DWORD type, UINT primitives, const void *vertices, UINT stride);
HRESULT DrawIndexedPrimitiveUP(Device *device, DWORD type, UINT vertexCount, UINT primitives, const WORD *indices,
                               const void *vertices, UINT stride);

// State blocks, as D3D7 handles them: D3D9 blocks behind a DWORD.
HRESULT BeginStateBlock(Device *device);
HRESULT EndStateBlock(Device *device, StateBlock **out);
HRESULT CreateStateBlock(Device *device, DWORD type, StateBlock **out); // D3DSBT_*, the same in both
HRESULT ApplyStateBlock(StateBlock *block);
HRESULT CaptureStateBlock(StateBlock *block);
void Release(StateBlock *block);

} // namespace r9
