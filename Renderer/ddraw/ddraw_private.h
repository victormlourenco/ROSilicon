// ROMetal's ddraw.dll: DirectDraw 7 and Direct3D 7, as Ragnarok's DirectX 7
// renderer uses them, on ROMetal's own Direct3D 9 device.
//
// Every object here speaks the D3D7-era interfaces. What it draws goes
// through r9bridge.h to the Direct3D 9 device in Renderer/d3d9, so the
// DirectX 7 client gets the same command stream, Metal backend, render
// scale, anti-aliasing and frame cap as the DirectX 9 one.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdint.h>
#include <string.h>

#include "r9bridge.h"

namespace ddraw {

void Log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define DLOG_WARN(...)  ::ddraw::Log(1, __VA_ARGS__)
#define DLOG_INFO(...)  ::ddraw::Log(2, __VA_ARGS__)
#define DLOG_DEBUG(...) ::ddraw::Log(3, __VA_ARGS__)
#define DLOG_WARN_ONCE(...) do { static bool once_; if (!once_) { once_ = true; DLOG_WARN(__VA_ARGS__); } } while (0)
// An entry point the client called that ROMetal does not implement; said
// once per entry point, so a log is the list of what is missing.
#define DDRAW_STUB() DLOG_WARN_ONCE("ddraw: not implemented: %s", __FUNCTION__)

class DirectDraw;
class Surface;
class Clipper;
class Device7;

// ---- pixel formats -----------------------------------------------------------

void FillPixelFormat(r9::Format f, DDPIXELFORMAT *pf);
r9::Format FormatFromPixelFormat(const DDPIXELFORMAT &pf);
// Converts a row of pixels between two colour formats (32- or 16-bit RGB).
void ConvertRow(r9::Format from, const uint8_t *src, r9::Format to, uint8_t *dst, uint32_t count);
// A colour in format f, as A8R8G8B8.
uint32_t ToARGB(r9::Format f, uint32_t pixel);

// ---- DirectDraw ----------------------------------------------------------------

// IDirectDraw7 and IDirect3D7 are one object, as in Windows: QueryInterface
// moves between them and both share a reference count.
class DirectDraw final : public IDirectDraw7, public IDirect3D7 {
public:
    DirectDraw();
    ~DirectDraw();

    // IUnknown, for both interfaces
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IDirectDraw7
    HRESULT STDMETHODCALLTYPE Compact() override;
    HRESULT STDMETHODCALLTYPE CreateClipper(DWORD flags, LPDIRECTDRAWCLIPPER *clipper, IUnknown *outer) override;
    HRESULT STDMETHODCALLTYPE CreatePalette(DWORD flags, LPPALETTEENTRY entries, LPDIRECTDRAWPALETTE *palette, IUnknown *outer) override;
    HRESULT STDMETHODCALLTYPE CreateSurface(LPDDSURFACEDESC2 desc, LPDIRECTDRAWSURFACE7 *surface, IUnknown *outer) override;
    HRESULT STDMETHODCALLTYPE DuplicateSurface(LPDIRECTDRAWSURFACE7 src, LPDIRECTDRAWSURFACE7 *dst) override;
    HRESULT STDMETHODCALLTYPE EnumDisplayModes(DWORD flags, LPDDSURFACEDESC2 desc, LPVOID ctx, LPDDENUMMODESCALLBACK2 cb) override;
    HRESULT STDMETHODCALLTYPE EnumSurfaces(DWORD flags, LPDDSURFACEDESC2 desc, LPVOID ctx, LPDDENUMSURFACESCALLBACK7 cb) override;
    HRESULT STDMETHODCALLTYPE FlipToGDISurface() override;
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDCAPS driver, LPDDCAPS hel) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(LPDDSURFACEDESC2 desc) override;
    HRESULT STDMETHODCALLTYPE GetFourCCCodes(LPDWORD count, LPDWORD codes) override;
    HRESULT STDMETHODCALLTYPE GetGDISurface(LPDIRECTDRAWSURFACE7 *surface) override;
    HRESULT STDMETHODCALLTYPE GetMonitorFrequency(LPDWORD frequency) override;
    HRESULT STDMETHODCALLTYPE GetScanLine(LPDWORD line) override;
    HRESULT STDMETHODCALLTYPE GetVerticalBlankStatus(WINBOOL *inVB) override;
    HRESULT STDMETHODCALLTYPE Initialize(GUID *guid) override;
    HRESULT STDMETHODCALLTYPE RestoreDisplayMode() override;
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND window, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE SetDisplayMode(DWORD width, DWORD height, DWORD bpp, DWORD refresh, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE WaitForVerticalBlank(DWORD flags, HANDLE event) override;
    HRESULT STDMETHODCALLTYPE GetAvailableVidMem(LPDDSCAPS2 caps, LPDWORD total, LPDWORD free) override;
    HRESULT STDMETHODCALLTYPE GetSurfaceFromDC(HDC dc, LPDIRECTDRAWSURFACE7 *surface) override;
    HRESULT STDMETHODCALLTYPE RestoreAllSurfaces() override;
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override;
    HRESULT STDMETHODCALLTYPE GetDeviceIdentifier(LPDDDEVICEIDENTIFIER2 id, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE StartModeTest(LPSIZE modes, DWORD count, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE EvaluateMode(DWORD flags, DWORD *timeout) override;

    // IDirect3D7
    HRESULT STDMETHODCALLTYPE EnumDevices(LPD3DENUMDEVICESCALLBACK7 cb, void *ctx) override;
    HRESULT STDMETHODCALLTYPE CreateDevice(REFCLSID rclsid, IDirectDrawSurface7 *surface, IDirect3DDevice7 **device) override;
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(D3DVERTEXBUFFERDESC *desc, IDirect3DVertexBuffer7 **buffer, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE EnumZBufferFormats(REFCLSID device, LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx) override;
    HRESULT STDMETHODCALLTYPE EvictManagedTextures() override;

    IDirectDraw7 *DD7() { return static_cast<IDirectDraw7 *>(this); }
    IDirect3D7 *D3D7() { return static_cast<IDirect3D7 *>(this); }

    // The Direct3D 9 device, created with the first surface that needs the
    // GPU: the backbuffer (sized from it), or anything else (sized from the
    // window). Null while DirectDraw is only being asked questions.
    r9::Device *R9() const { return m_device; }
    r9::Device *EnsureDevice(uint32_t width, uint32_t height);
    // The surface the client sees for the device's backbuffer, once it exists.
    Surface *BackBufferSurface() const { return m_backBuffer; }
    void SetBackBufferSurface(Surface *s) { m_backBuffer = s; }
    void ForgetSurface(Surface *s);

    // Fills the caps both GetCaps and the Direct3D device report.
    void FillDeviceDesc(D3DDEVICEDESC7 *desc, const GUID &guid) const;

    HWND Window() const { return m_window; }
    bool Fullscreen() const { return (m_coopFlags & DDSCL_FULLSCREEN) != 0; }
    void DisplayMode(uint32_t *w, uint32_t *h) const;
    const r9::AdapterInfo &Adapter() const { return m_adapter; }
    bool Init();

private:
    volatile LONG m_refs = 1;
    HWND m_window = nullptr;
    DWORD m_coopFlags = 0;
    // The mode SetDisplayMode asked for; zero until then (the desktop's).
    uint32_t m_modeWidth = 0, m_modeHeight = 0, m_modeBpp = 0;
    r9::AdapterInfo m_adapter;
    r9::Device *m_device = nullptr;
    Surface *m_backBuffer = nullptr; // not referenced
};

// ---- clippers -----------------------------------------------------------------

class Clipper final : public IDirectDrawClipper {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetClipList(LPRECT rect, LPRGNDATA list, LPDWORD size) override;
    HRESULT STDMETHODCALLTYPE GetHWnd(HWND *window) override;
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW dd, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE IsClipListChanged(WINBOOL *changed) override;
    HRESULT STDMETHODCALLTYPE SetClipList(LPRGNDATA list, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE SetHWnd(DWORD flags, HWND window) override;
private:
    volatile LONG m_refs = 1;
    HWND m_window = nullptr;
};

// ---- surfaces -----------------------------------------------------------------

// What a DirectDraw surface is underneath.
enum class SurfaceKind {
    Primary,      // the screen: Blt into it presents
    BackBuffer,   // the D3D9 device's backbuffer
    RenderTarget, // an offscreen 3D surface: a D3D9 render target
    Texture,      // a level of a D3D9 texture (managed, or a render target texture)
    Depth,        // a D3D9 depth buffer
    SystemMemory, // plain pixels in a DIB section, for the CPU and GDI
};

class Surface final : public IDirectDrawSurface7 {
public:
    Surface(DirectDraw *dd, SurfaceKind kind, const DDSURFACEDESC2 &desc);
    ~Surface();

    // Builds what the description asks for; false when it cannot be made.
    HRESULT Create();

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    // IDirectDrawSurface7
    HRESULT STDMETHODCALLTYPE AddAttachedSurface(LPDIRECTDRAWSURFACE7 surface) override;
    HRESULT STDMETHODCALLTYPE AddOverlayDirtyRect(LPRECT rect) override;
    HRESULT STDMETHODCALLTYPE Blt(LPRECT dst, LPDIRECTDRAWSURFACE7 src, LPRECT srcRect, DWORD flags, LPDDBLTFX fx) override;
    HRESULT STDMETHODCALLTYPE BltBatch(LPDDBLTBATCH batch, DWORD count, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE7 src, LPRECT srcRect, DWORD trans) override;
    HRESULT STDMETHODCALLTYPE DeleteAttachedSurface(DWORD flags, LPDIRECTDRAWSURFACE7 surface) override;
    HRESULT STDMETHODCALLTYPE EnumAttachedSurfaces(LPVOID ctx, LPDDENUMSURFACESCALLBACK7 cb) override;
    HRESULT STDMETHODCALLTYPE EnumOverlayZOrders(DWORD flags, LPVOID ctx, LPDDENUMSURFACESCALLBACK7 cb) override;
    HRESULT STDMETHODCALLTYPE Flip(LPDIRECTDRAWSURFACE7 target, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetAttachedSurface(LPDDSCAPS2 caps, LPDIRECTDRAWSURFACE7 *surface) override;
    HRESULT STDMETHODCALLTYPE GetBltStatus(DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDSCAPS2 caps) override;
    HRESULT STDMETHODCALLTYPE GetClipper(LPDIRECTDRAWCLIPPER *clipper) override;
    HRESULT STDMETHODCALLTYPE GetColorKey(DWORD flags, LPDDCOLORKEY key) override;
    HRESULT STDMETHODCALLTYPE GetDC(HDC *dc) override;
    HRESULT STDMETHODCALLTYPE GetFlipStatus(DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetOverlayPosition(LPLONG x, LPLONG y) override;
    HRESULT STDMETHODCALLTYPE GetPalette(LPDIRECTDRAWPALETTE *palette) override;
    HRESULT STDMETHODCALLTYPE GetPixelFormat(LPDDPIXELFORMAT pf) override;
    HRESULT STDMETHODCALLTYPE GetSurfaceDesc(LPDDSURFACEDESC2 desc) override;
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW dd, LPDDSURFACEDESC2 desc) override;
    HRESULT STDMETHODCALLTYPE IsLost() override;
    HRESULT STDMETHODCALLTYPE Lock(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD flags, HANDLE event) override;
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC dc) override;
    HRESULT STDMETHODCALLTYPE Restore() override;
    HRESULT STDMETHODCALLTYPE SetClipper(LPDIRECTDRAWCLIPPER clipper) override;
    HRESULT STDMETHODCALLTYPE SetColorKey(DWORD flags, LPDDCOLORKEY key) override;
    HRESULT STDMETHODCALLTYPE SetOverlayPosition(LONG x, LONG y) override;
    HRESULT STDMETHODCALLTYPE SetPalette(LPDIRECTDRAWPALETTE palette) override;
    HRESULT STDMETHODCALLTYPE Unlock(LPRECT rect) override;
    HRESULT STDMETHODCALLTYPE UpdateOverlay(LPRECT srcRect, LPDIRECTDRAWSURFACE7 dst, LPRECT dstRect, DWORD flags, LPDDOVERLAYFX fx) override;
    HRESULT STDMETHODCALLTYPE UpdateOverlayDisplay(DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UpdateOverlayZOrder(DWORD flags, LPDIRECTDRAWSURFACE7 reference) override;
    HRESULT STDMETHODCALLTYPE GetDDInterface(LPVOID *dd) override;
    HRESULT STDMETHODCALLTYPE PageLock(DWORD flags) override;
    HRESULT STDMETHODCALLTYPE PageUnlock(DWORD flags) override;
    HRESULT STDMETHODCALLTYPE SetSurfaceDesc(LPDDSURFACEDESC2 desc, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID tag, LPVOID data, DWORD size, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID tag, LPVOID data, LPDWORD size) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID tag) override;
    HRESULT STDMETHODCALLTYPE GetUniquenessValue(LPDWORD value) override;
    HRESULT STDMETHODCALLTYPE ChangeUniquenessValue() override;
    HRESULT STDMETHODCALLTYPE SetPriority(DWORD prio) override;
    HRESULT STDMETHODCALLTYPE GetPriority(LPDWORD prio) override;
    HRESULT STDMETHODCALLTYPE SetLOD(DWORD lod) override;
    HRESULT STDMETHODCALLTYPE GetLOD(LPDWORD lod) override;

    SurfaceKind Kind() const { return m_kind; }
    uint32_t Width() const { return m_desc.dwWidth; }
    uint32_t Height() const { return m_desc.dwHeight; }
    r9::Format Format() const { return m_format; }
    // The texture a SetTexture of this surface binds; null for anything
    // that is not a texture.
    r9::Texture *R9Texture() const { return m_kind == SurfaceKind::Texture ? m_texture : nullptr; }
    // The D3D9 surface behind a backbuffer, render target, texture level or depth buffer.
    r9::Surface *R9Surface() const { return m_r9; }
    Surface *AttachedDepth() const { return m_depth; }
    bool IsRenderable() const { return m_r9 && m_renderable; }
    DirectDraw *DD() const { return m_dd; }

    // Makes this surface wrap the device's backbuffer.
    void BindBackBuffer(r9::Surface *bb) { m_r9 = bb; m_renderable = true; }

private:
    friend class DirectDraw;
    friend class Device7;

    HRESULT CreateTextureChain();
    HRESULT CreateSystemMemory();

    // The pixels a CPU copy reads and writes: the DIB of a system-memory
    // surface, the system copy of anything on the GPU.
    uint8_t *Pixels(uint32_t *pitch);
    // Makes Pixels() current: a readback when the GPU copy is newer.
    bool SyncPixels();
    // Records an upload of rect from Pixels() to the GPU copy, if there is one.
    void UploadPixels(const RECT *rect);

    HRESULT BltColorFill(const RECT &dst, DWORD color);
    HRESULT BltFrom(Surface *src, const RECT &dst, const RECT &srcRect, bool keyed, DWORD keyLow, DWORD keyHigh);
    HRESULT BltCpu(Surface *src, const RECT &dst, const RECT &srcRect, bool keyed, DWORD keyLow, DWORD keyHigh);
    HRESULT BltToRenderTarget(Surface *src, const RECT &dst, const RECT &srcRect, bool keyed, DWORD keyLow, DWORD keyHigh);
    HRESULT PresentFrom(Surface *src);

    void FillDesc(DDSURFACEDESC2 *out) const;

    volatile LONG m_refs = 1;
    DirectDraw *m_dd;
    SurfaceKind m_kind;
    DDSURFACEDESC2 m_desc; // what GetSurfaceDesc reports, less the lock fields
    r9::Format m_format = r9::FMT_UNKNOWN;

    // The GPU side. A texture's top level owns m_texture; its other levels
    // point at the same one and are owned by the top level.
    r9::Texture *m_texture = nullptr;
    r9::Surface *m_r9 = nullptr;
    bool m_ownsR9 = false; // a render target or depth buffer of our own
    bool m_renderable = false;
    uint32_t m_level = 0;
    Surface *m_root = nullptr;      // the top level of a mip chain, the primary of a flip chain
    Surface *m_nextLevel = nullptr; // the next mip level, owned by the root
    Surface *m_flipBack = nullptr;  // a fullscreen primary's attached backbuffer, owned
    Surface *m_depth = nullptr;     // an attached depth buffer, referenced

    // A system-memory surface's pixels.
    HBITMAP m_dib = nullptr;
    uint8_t *m_bits = nullptr;
    uint32_t m_pitch = 0;
    HDC m_dc = nullptr;
    HGDIOBJ m_oldBitmap = nullptr;

    Clipper *m_clipper = nullptr;
    bool m_hasSrcKey = false;
    DDCOLORKEY m_srcKey = {};
    DWORD m_priority = 0, m_lod = 0;
    DWORD m_uniqueness = 1;

    // Locks. A lock of a GPU surface whose GPU copy is newer (the
    // backbuffer, every frame) does not read it back up front: see surface.cpp.
    bool m_locked = false;
    RECT m_lockRect = {};
    int m_lazySlot = -1;
    bool m_dcFromR9 = false;
};

Surface *FromInterface(IDirectDrawSurface7 *iface);

// ---- Direct3D 7 ----------------------------------------------------------------------

class Device7 final : public IDirect3DDevice7 {
public:
    Device7(DirectDraw *dd, Surface *target, const GUID &guid);
    ~Device7();
    HRESULT Init();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetCaps(D3DDEVICEDESC7 *desc) override;
    HRESULT STDMETHODCALLTYPE EnumTextureFormats(LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx) override;
    HRESULT STDMETHODCALLTYPE BeginScene() override;
    HRESULT STDMETHODCALLTYPE EndScene() override;
    HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D7 **d3d) override;
    HRESULT STDMETHODCALLTYPE SetRenderTarget(IDirectDrawSurface7 *surface, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetRenderTarget(IDirectDrawSurface7 **surface) override;
    HRESULT STDMETHODCALLTYPE Clear(DWORD count, D3DRECT *rects, DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil) override;
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix) override;
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix) override;
    HRESULT STDMETHODCALLTYPE SetViewport(D3DVIEWPORT7 *data) override;
    HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *matrix) override;
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT7 *data) override;
    HRESULT STDMETHODCALLTYPE SetMaterial(D3DMATERIAL7 *data) override;
    HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL7 *data) override;
    HRESULT STDMETHODCALLTYPE SetLight(DWORD idx, D3DLIGHT7 *data) override;
    HRESULT STDMETHODCALLTYPE GetLight(DWORD idx, D3DLIGHT7 *data) override;
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override;
    HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE state, LPDWORD value) override;
    HRESULT STDMETHODCALLTYPE BeginStateBlock() override;
    HRESULT STDMETHODCALLTYPE EndStateBlock(LPDWORD handle) override;
    HRESULT STDMETHODCALLTYPE PreLoad(IDirectDrawSurface7 *surface) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD count, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD vertexCount,
                                                   WORD *indices, DWORD indexCount, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE SetClipStatus(D3DCLIPSTATUS *status) override;
    HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS *status) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitiveStrided(D3DPRIMITIVETYPE type, DWORD fvf, D3DDRAWPRIMITIVESTRIDEDDATA *data,
                                                   DWORD count, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveStrided(D3DPRIMITIVETYPE type, DWORD fvf, D3DDRAWPRIMITIVESTRIDEDDATA *data,
                                                          DWORD vertexCount, WORD *indices, DWORD indexCount, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitiveVB(D3DPRIMITIVETYPE type, IDirect3DVertexBuffer7 *vb, DWORD start, DWORD count,
                                              DWORD flags) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveVB(D3DPRIMITIVETYPE type, IDirect3DVertexBuffer7 *vb, DWORD start,
                                                     DWORD vertexCount, WORD *indices, DWORD indexCount, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE ComputeSphereVisibility(D3DVECTOR *centers, D3DVALUE *radii, DWORD count, DWORD flags, DWORD *ret) override;
    HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage, IDirectDrawSurface7 **surface) override;
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, IDirectDrawSurface7 *surface) override;
    HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, LPDWORD value) override;
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) override;
    HRESULT STDMETHODCALLTYPE ValidateDevice(LPDWORD passes) override;
    HRESULT STDMETHODCALLTYPE ApplyStateBlock(DWORD handle) override;
    HRESULT STDMETHODCALLTYPE CaptureStateBlock(DWORD handle) override;
    HRESULT STDMETHODCALLTYPE DeleteStateBlock(DWORD handle) override;
    HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE type, LPDWORD handle) override;
    HRESULT STDMETHODCALLTYPE Load(IDirectDrawSurface7 *dst, POINT *dstPoint, IDirectDrawSurface7 *src, RECT *srcRect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD index, WINBOOL enable) override;
    HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD index, WINBOOL *enable) override;
    HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD index, D3DVALUE *plane) override;
    HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD index, D3DVALUE *plane) override;
    HRESULT STDMETHODCALLTYPE GetInfo(DWORD id, LPVOID info, DWORD size) override;

private:
    static constexpr DWORD kStages = 8;
    static constexpr DWORD kStageStates = 32;
    static constexpr DWORD kRenderStates = 256;
    static constexpr DWORD kStateBlocks = 64;

    HRESULT Draw(D3DPRIMITIVETYPE type, DWORD fvf, const void *vertices, DWORD vertexCount, const WORD *indices, DWORD indexCount);
    void ResetStageStates();
    // Sets the client's viewport on the D3D9 device, clipped to the target.
    HRESULT ApplyViewport();

    volatile LONG m_refs = 1;
    DirectDraw *m_dd;
    r9::Device *m_r9;
    GUID m_guid;
    Surface *m_target = nullptr;            // referenced
    Surface *m_textures[kStages] = {};       // referenced
    // D3D7's view of state D3D9 renamed or dropped: render states D3D9 has
    // no use for, and the sampler states D3D7 kept among the stage states.
    DWORD m_rs[kRenderStates] = {};
    DWORD m_tss[kStages][kStageStates] = {};
    DWORD m_fvf = 0;
    r9::StateBlock *m_blocks[kStateBlocks] = {};
    // The viewport as the client set it. D3D7 keeps it across SetRenderTarget
    // where D3D9 resets it, so it lives here and the device gets it clipped
    // to whatever the target is.
    D3DVIEWPORT7 m_viewport = {};
};

class VertexBuffer7 final : public IDirect3DVertexBuffer7 {
public:
    VertexBuffer7(DirectDraw *dd, const D3DVERTEXBUFFERDESC &desc);
    ~VertexBuffer7();
    bool Create();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE Lock(DWORD flags, void **data, DWORD *size) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
    HRESULT STDMETHODCALLTYPE ProcessVertices(DWORD op, DWORD dstIndex, DWORD count, IDirect3DVertexBuffer7 *src,
                                              DWORD srcIndex, IDirect3DDevice7 *device, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetVertexBufferDesc(D3DVERTEXBUFFERDESC *desc) override;
    HRESULT STDMETHODCALLTYPE Optimize(IDirect3DDevice7 *device, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE ProcessVerticesStrided(DWORD op, DWORD dstIndex, DWORD count, D3DDRAWPRIMITIVESTRIDEDDATA *data,
                                                     DWORD fvf, IDirect3DDevice7 *device, DWORD flags) override;

    const uint8_t *Data() const { return m_data; }
    DWORD Fvf() const { return m_desc.dwFVF; }
    UINT Stride() const { return m_stride; }
    DWORD Count() const { return m_desc.dwNumVertices; }

private:
    volatile LONG m_refs = 1;
    DirectDraw *m_dd;
    D3DVERTEXBUFFERDESC m_desc;
    UINT m_stride = 0;
    uint8_t *m_data = nullptr;
};

} // namespace ddraw
