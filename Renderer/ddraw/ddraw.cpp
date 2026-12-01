// IDirectDraw7 and IDirect3D7, and ddraw.dll's exports.
#include "ddraw_private.h"

#include <stdio.h>
#include <stdarg.h>
#include <new>

namespace ddraw {

void Log(int level, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    r9::Log(level, buf);
}

// ---- pixel formats ----------------------------------------------------------------

void FillPixelFormat(r9::Format f, DDPIXELFORMAT *pf)
{
    memset(pf, 0, sizeof(*pf));
    pf->dwSize = sizeof(*pf);
    switch (f) {
    case r9::FMT_A8R8G8B8:
        pf->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        pf->dwRGBBitCount = 32;
        pf->dwRBitMask = 0x00ff0000; pf->dwGBitMask = 0x0000ff00; pf->dwBBitMask = 0x000000ff;
        pf->dwRGBAlphaBitMask = 0xff000000;
        break;
    case r9::FMT_R5G6B5:
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 16;
        pf->dwRBitMask = 0xf800; pf->dwGBitMask = 0x07e0; pf->dwBBitMask = 0x001f;
        break;
    case r9::FMT_X1R5G5B5:
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 16;
        pf->dwRBitMask = 0x7c00; pf->dwGBitMask = 0x03e0; pf->dwBBitMask = 0x001f;
        break;
    case r9::FMT_A1R5G5B5:
        pf->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        pf->dwRGBBitCount = 16;
        pf->dwRBitMask = 0x7c00; pf->dwGBitMask = 0x03e0; pf->dwBBitMask = 0x001f;
        pf->dwRGBAlphaBitMask = 0x8000;
        break;
    case r9::FMT_A4R4G4B4:
        pf->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        pf->dwRGBBitCount = 16;
        pf->dwRBitMask = 0x0f00; pf->dwGBitMask = 0x00f0; pf->dwBBitMask = 0x000f;
        pf->dwRGBAlphaBitMask = 0xf000;
        break;
    case r9::FMT_X4R4G4B4:
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 16;
        pf->dwRBitMask = 0x0f00; pf->dwGBitMask = 0x00f0; pf->dwBBitMask = 0x000f;
        break;
    case r9::FMT_D16:
        pf->dwFlags = DDPF_ZBUFFER;
        pf->dwZBufferBitDepth = 16;
        pf->dwZBitMask = 0xffff;
        break;
    case r9::FMT_D24X8:
        pf->dwFlags = DDPF_ZBUFFER;
        pf->dwZBufferBitDepth = 32;
        pf->dwZBitMask = 0x00ffffff;
        break;
    case r9::FMT_D24S8:
        pf->dwFlags = DDPF_ZBUFFER | DDPF_STENCILBUFFER;
        pf->dwZBufferBitDepth = 32;
        pf->dwStencilBitDepth = 8;
        pf->dwZBitMask = 0x00ffffff;
        pf->dwStencilBitMask = 0xff000000;
        break;
    case r9::FMT_D32:
        pf->dwFlags = DDPF_ZBUFFER;
        pf->dwZBufferBitDepth = 32;
        pf->dwZBitMask = 0xffffffff;
        break;
    case r9::FMT_X8R8G8B8:
    default:
        pf->dwFlags = DDPF_RGB;
        pf->dwRGBBitCount = 32;
        pf->dwRBitMask = 0x00ff0000; pf->dwGBitMask = 0x0000ff00; pf->dwBBitMask = 0x000000ff;
        break;
    }
}

r9::Format FormatFromPixelFormat(const DDPIXELFORMAT &pf)
{
    if (pf.dwFlags & DDPF_ZBUFFER) {
        if ((pf.dwFlags & DDPF_STENCILBUFFER) && pf.dwStencilBitDepth) return r9::FMT_D24S8;
        if (pf.dwZBufferBitDepth == 16) return r9::FMT_D16;
        if (pf.dwZBitMask == 0xffffffff) return r9::FMT_D32;
        return r9::FMT_D24X8;
    }
    if (!(pf.dwFlags & DDPF_RGB)) return r9::FMT_UNKNOWN;
    bool alpha = (pf.dwFlags & DDPF_ALPHAPIXELS) && pf.dwRGBAlphaBitMask;
    if (pf.dwRGBBitCount == 32 && pf.dwRBitMask == 0x00ff0000 && pf.dwGBitMask == 0x0000ff00 && pf.dwBBitMask == 0xff)
        return alpha ? r9::FMT_A8R8G8B8 : r9::FMT_X8R8G8B8;
    if (pf.dwRGBBitCount == 16) {
        if (pf.dwRBitMask == 0xf800 && pf.dwGBitMask == 0x07e0 && pf.dwBBitMask == 0x001f) return r9::FMT_R5G6B5;
        if (pf.dwRBitMask == 0x7c00 && pf.dwGBitMask == 0x03e0 && pf.dwBBitMask == 0x001f)
            return alpha ? r9::FMT_A1R5G5B5 : r9::FMT_X1R5G5B5;
        if (pf.dwRBitMask == 0x0f00 && pf.dwGBitMask == 0x00f0 && pf.dwBBitMask == 0x000f)
            return alpha ? r9::FMT_A4R4G4B4 : r9::FMT_X4R4G4B4;
    }
    return r9::FMT_UNKNOWN;
}

static inline uint32_t Expand5(uint32_t v) { return (v << 3) | (v >> 2); }
static inline uint32_t Expand6(uint32_t v) { return (v << 2) | (v >> 4); }
static inline uint32_t Expand4(uint32_t v) { return (v << 4) | v; }

uint32_t ToARGB(r9::Format f, uint32_t p)
{
    switch (f) {
    case r9::FMT_A8R8G8B8: return p;
    case r9::FMT_X8R8G8B8: return p | 0xff000000u;
    case r9::FMT_R5G6B5:
        return 0xff000000u | Expand5((p >> 11) & 31) << 16 | Expand6((p >> 5) & 63) << 8 | Expand5(p & 31);
    case r9::FMT_X1R5G5B5:
    case r9::FMT_A1R5G5B5: {
        uint32_t a = (f == r9::FMT_X1R5G5B5 || (p & 0x8000)) ? 0xff000000u : 0;
        return a | Expand5((p >> 10) & 31) << 16 | Expand5((p >> 5) & 31) << 8 | Expand5(p & 31);
    }
    case r9::FMT_A4R4G4B4:
    case r9::FMT_X4R4G4B4: {
        uint32_t a = f == r9::FMT_X4R4G4B4 ? 0xff000000u : Expand4((p >> 12) & 15) << 24;
        return a | Expand4((p >> 8) & 15) << 16 | Expand4((p >> 4) & 15) << 8 | Expand4(p & 15);
    }
    default: return p;
    }
}

static uint32_t FromARGB(r9::Format f, uint32_t c)
{
    uint32_t a = c >> 24, r = (c >> 16) & 0xff, g = (c >> 8) & 0xff, b = c & 0xff;
    switch (f) {
    case r9::FMT_A8R8G8B8: return c;
    case r9::FMT_X8R8G8B8: return c & 0x00ffffffu;
    case r9::FMT_R5G6B5: return (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3);
    case r9::FMT_X1R5G5B5: return (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3);
    case r9::FMT_A1R5G5B5: return (a >= 0x80 ? 0x8000u : 0) | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3);
    case r9::FMT_X4R4G4B4: return (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4);
    case r9::FMT_A4R4G4B4: return (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4);
    default: return c;
    }
}

void ConvertRow(r9::Format from, const uint8_t *src, r9::Format to, uint8_t *dst, uint32_t count)
{
    uint32_t sb = r9::FormatBytes(from), db = r9::FormatBytes(to);
    if (from == to) {
        memcpy(dst, src, (size_t)count * sb);
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t p = 0;
        if (sb == 4) memcpy(&p, src + i * 4, 4);
        else { uint16_t s; memcpy(&s, src + i * 2, 2); p = s; }
        uint32_t q = FromARGB(to, ToARGB(from, p));
        if (db == 4) memcpy(dst + i * 4, &q, 4);
        else { uint16_t s = (uint16_t)q; memcpy(dst + i * 2, &s, 2); }
    }
}

// ---- DirectDraw ---------------------------------------------------------------------

DirectDraw::DirectDraw()
{
    memset(&m_adapter, 0, sizeof(m_adapter));
}

DirectDraw::~DirectDraw()
{
    if (m_device) {
        r9::DestroyDevice(m_device);
        m_device = nullptr;
    }
}

bool DirectDraw::Init()
{
    return r9::Init(&m_adapter);
}

HRESULT STDMETHODCALLTYPE DirectDraw::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectDraw7)) {
        *out = DD7();
        AddRef();
        return S_OK;
    }
    if (IsEqualGUID(riid, IID_IDirect3D7)) {
        *out = D3D7();
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    if (IsEqualGUID(riid, IID_IDirectDraw) || IsEqualGUID(riid, IID_IDirectDraw2) || IsEqualGUID(riid, IID_IDirectDraw4) ||
        IsEqualGUID(riid, IID_IDirect3D) || IsEqualGUID(riid, IID_IDirect3D2) || IsEqualGUID(riid, IID_IDirect3D3))
        DLOG_WARN_ONCE("ddraw: an interface older than DirectDraw 7 / Direct3D 7 was asked for; ROMetal has only those");
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE DirectDraw::AddRef() { return (ULONG)InterlockedIncrement(&m_refs); }

ULONG STDMETHODCALLTYPE DirectDraw::Release()
{
    LONG r = InterlockedDecrement(&m_refs);
    if (r == 0) delete this;
    return (ULONG)r;
}

void DirectDraw::DisplayMode(uint32_t *w, uint32_t *h) const
{
    if (m_modeWidth && m_modeHeight) {
        *w = m_modeWidth;
        *h = m_modeHeight;
        return;
    }
    DEVMODEW dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth && dm.dmPelsHeight) {
        *w = dm.dmPelsWidth;
        *h = dm.dmPelsHeight;
    } else {
        *w = (uint32_t)GetSystemMetrics(SM_CXSCREEN);
        *h = (uint32_t)GetSystemMetrics(SM_CYSCREEN);
    }
}

r9::Device *DirectDraw::EnsureDevice(uint32_t width, uint32_t height)
{
    if (m_device) return m_device;
    HWND window = m_window ? m_window : GetActiveWindow();
    if (!window) {
        DLOG_WARN("ddraw: a 3D surface was created before SetCooperativeLevel named a window");
        return nullptr;
    }
    if (!width || !height) {
        RECT rc;
        GetClientRect(window, &rc);
        width = rc.right > 0 ? (uint32_t)rc.right : 1;
        height = rc.bottom > 0 ? (uint32_t)rc.bottom : 1;
    }
    bool fullscreen = Fullscreen();
    m_device = r9::CreateDevice(window, width, height, fullscreen, (m_coopFlags & DDSCL_MULTITHREADED) != 0);
    if (m_device)
        DLOG_INFO("ddraw: Direct3D device %ux%u, %s", width, height, fullscreen ? "fullscreen" : "windowed");
    return m_device;
}

void DirectDraw::ForgetSurface(Surface *s)
{
    if (m_backBuffer == s) m_backBuffer = nullptr;
}

HRESULT STDMETHODCALLTYPE DirectDraw::Compact() { return DD_OK; }

HRESULT STDMETHODCALLTYPE DirectDraw::CreateClipper(DWORD flags, LPDIRECTDRAWCLIPPER *clipper, IUnknown *outer)
{
    (void)flags;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!clipper) return DDERR_INVALIDPARAMS;
    *clipper = new (std::nothrow) Clipper();
    return *clipper ? DD_OK : DDERR_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE DirectDraw::CreatePalette(DWORD flags, LPPALETTEENTRY entries, LPDIRECTDRAWPALETTE *palette, IUnknown *outer)
{
    (void)flags; (void)entries; (void)outer;
    DDRAW_STUB();
    if (palette) *palette = nullptr;
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE DirectDraw::CreateSurface(LPDDSURFACEDESC2 desc, LPDIRECTDRAWSURFACE7 *out, IUnknown *outer)
{
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!desc || !out || desc->dwSize != sizeof(DDSURFACEDESC2)) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    if (!(desc->dwFlags & DDSD_CAPS)) {
        desc->dwFlags |= DDSD_CAPS;
        desc->ddsCaps.dwCaps = 0;
    }
    DWORD caps = desc->ddsCaps.dwCaps;

    SurfaceKind kind;
    if (caps & DDSCAPS_PRIMARYSURFACE) {
        kind = SurfaceKind::Primary;
    } else if (caps & DDSCAPS_ZBUFFER) {
        kind = SurfaceKind::Depth;
    } else if (caps & DDSCAPS_TEXTURE) {
        kind = SurfaceKind::Texture;
    } else if ((caps & DDSCAPS_3DDEVICE) && !(caps & DDSCAPS_SYSTEMMEMORY)) {
        // The first offscreen 3D surface is the windowed backbuffer: the
        // one the device presents. Any after it is a render target.
        kind = m_backBuffer ? SurfaceKind::RenderTarget : SurfaceKind::BackBuffer;
    } else {
        kind = SurfaceKind::SystemMemory;
    }

    Surface *s = new (std::nothrow) Surface(this, kind, *desc);
    if (!s) return DDERR_OUTOFMEMORY;
    HRESULT hr = s->Create();
    if (FAILED(hr)) {
        s->Release();
        return hr;
    }
    *out = s;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::DuplicateSurface(LPDIRECTDRAWSURFACE7 src, LPDIRECTDRAWSURFACE7 *dst)
{
    (void)src; (void)dst;
    DDRAW_STUB();
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE DirectDraw::EnumDisplayModes(DWORD flags, LPDDSURFACEDESC2 filter, LPVOID ctx, LPDDENUMMODESCALLBACK2 cb)
{
    if (!cb) return DDERR_INVALIDPARAMS;
    bool refreshRates = (flags & DDEDM_REFRESHRATES) != 0;
    uint32_t n = r9::ModeCount();
    for (uint32_t i = 0; i < n; ++i) {
        r9::Mode m;
        if (!r9::GetMode(i, &m)) continue;
        // Without DDEDM_REFRESHRATES each size is listed once.
        if (!refreshRates) {
            bool seen = false;
            for (uint32_t j = 0; j < i && !seen; ++j) {
                r9::Mode o;
                if (r9::GetMode(j, &o) && o.width == m.width && o.height == m.height) seen = true;
            }
            if (seen) continue;
        }
        DDSURFACEDESC2 d;
        memset(&d, 0, sizeof(d));
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        d.dwWidth = m.width;
        d.dwHeight = m.height;
        d.lPitch = (LONG)(m.width * 4);
        d.dwRefreshRate = refreshRates ? m.refresh : 0;
        FillPixelFormat(r9::FMT_X8R8G8B8, &d.ddpfPixelFormat);
        if (filter) {
            if ((filter->dwFlags & DDSD_WIDTH) && filter->dwWidth != d.dwWidth) continue;
            if ((filter->dwFlags & DDSD_HEIGHT) && filter->dwHeight != d.dwHeight) continue;
            if ((filter->dwFlags & DDSD_PIXELFORMAT) && filter->ddpfPixelFormat.dwRGBBitCount &&
                filter->ddpfPixelFormat.dwRGBBitCount != 32) continue;
            if ((filter->dwFlags & DDSD_REFRESHRATE) && refreshRates && filter->dwRefreshRate != d.dwRefreshRate) continue;
        }
        if (cb(&d, ctx) == DDENUMRET_CANCEL) break;
    }
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::EnumSurfaces(DWORD flags, LPDDSURFACEDESC2 desc, LPVOID ctx, LPDDENUMSURFACESCALLBACK7 cb)
{
    (void)flags; (void)desc; (void)ctx; (void)cb;
    DDRAW_STUB();
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE DirectDraw::FlipToGDISurface() { return DD_OK; }

static void FillCaps(DDCAPS *caps, const r9::AdapterInfo &adapter)
{
    DWORD size = caps->dwSize;
    if (size > sizeof(DDCAPS)) size = sizeof(DDCAPS);
    DDCAPS c;
    memset(&c, 0, sizeof(c));
    c.dwSize = caps->dwSize;
    c.dwCaps = DDCAPS_3D | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTDEPTHFILL | DDCAPS_BLTSTRETCH |
               DDCAPS_COLORKEY | DDCAPS_CANBLTSYSMEM | DDCAPS_CANCLIP | DDCAPS_CANCLIPSTRETCHED | DDCAPS_GDI |
               DDCAPS_ZBLTS | DDCAPS_BLTFOURCC;
    c.dwCaps2 = DDCAPS2_CANRENDERWINDOWED | DDCAPS2_WIDESURFACES | DDCAPS2_NOPAGELOCKREQUIRED |
                DDCAPS2_FLIPINTERVAL | DDCAPS2_FLIPNOVSYNC | DDCAPS2_CANMANAGETEXTURE;
    c.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
    c.dwFXCaps = DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHY | DDFXCAPS_BLTSHRINKX | DDFXCAPS_BLTSHRINKY |
                 DDFXCAPS_BLTSTRETCHXN | DDFXCAPS_BLTSTRETCHYN | DDFXCAPS_BLTSHRINKXN | DDFXCAPS_BLTSHRINKYN;
    c.dwZBufferBitDepths = DDBD_16 | DDBD_24 | DDBD_32;
    uint64_t mem = adapter.videoMemory ? adapter.videoMemory : (1ull << 30);
    if (mem > (1ull << 30)) mem = 1ull << 30; // what a 32-bit client can count without overflowing
    c.dwVidMemTotal = (DWORD)mem;
    c.dwVidMemFree = (DWORD)mem;
    c.dwSVBCaps = c.dwVSBCaps = c.dwSSBCaps = c.dwCaps;
    c.dwSVBCKeyCaps = c.dwVSBCKeyCaps = c.dwSSBCKeyCaps = c.dwCKeyCaps;
    c.dwSVBFXCaps = c.dwVSBFXCaps = c.dwSSBFXCaps = c.dwFXCaps;
    c.dwMaxVideoPorts = 0;
    c.ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER |
                       DDSCAPS_MIPMAP | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY |
                       DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY | DDSCAPS_ZBUFFER | DDSCAPS_LOCALVIDMEM;
    memcpy(caps, &c, size);
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetCaps(LPDDCAPS driver, LPDDCAPS hel)
{
    if (!driver && !hel) return DDERR_INVALIDPARAMS;
    if (driver) FillCaps(driver, m_adapter);
    if (hel) FillCaps(hel, m_adapter);
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetDisplayMode(LPDDSURFACEDESC2 desc)
{
    if (!desc || (desc->dwSize != sizeof(DDSURFACEDESC2) && desc->dwSize != sizeof(DDSURFACEDESC))) return DDERR_INVALIDPARAMS;
    DWORD size = desc->dwSize;
    DDSURFACEDESC2 d;
    memset(&d, 0, sizeof(d));
    d.dwSize = size;
    uint32_t w, h;
    DisplayMode(&w, &h);
    d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d.dwWidth = w;
    d.dwHeight = h;
    d.lPitch = (LONG)(w * 4);
    DWORD freq = 60;
    GetMonitorFrequency(&freq);
    d.dwRefreshRate = freq;
    FillPixelFormat(r9::FMT_X8R8G8B8, &d.ddpfPixelFormat);
    memcpy(desc, &d, size);
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetFourCCCodes(LPDWORD count, LPDWORD codes)
{
    (void)codes;
    if (!count) return DDERR_INVALIDPARAMS;
    *count = 0;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetGDISurface(LPDIRECTDRAWSURFACE7 *surface)
{
    if (surface) *surface = nullptr;
    DDRAW_STUB();
    return DDERR_NOTFOUND;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetMonitorFrequency(LPDWORD frequency)
{
    if (!frequency) return DDERR_INVALIDPARAMS;
    DEVMODEW dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    *frequency = (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
                     ? dm.dmDisplayFrequency : 60;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetScanLine(LPDWORD line)
{
    if (!line) return DDERR_INVALIDPARAMS;
    *line = 0;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetVerticalBlankStatus(WINBOOL *inVB)
{
    if (!inVB) return DDERR_INVALIDPARAMS;
    *inVB = FALSE;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::Initialize(GUID *guid) { (void)guid; return DDERR_ALREADYINITIALIZED; }

HRESULT STDMETHODCALLTYPE DirectDraw::RestoreDisplayMode()
{
    m_modeWidth = m_modeHeight = m_modeBpp = 0;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::SetCooperativeLevel(HWND window, DWORD flags)
{
    if ((flags & DDSCL_EXCLUSIVE) && !window) return DDERR_INVALIDPARAMS;
    if (window) m_window = window;
    m_coopFlags = flags;
    DLOG_INFO("ddraw: SetCooperativeLevel(%p, %#lx)", (void *)window, (unsigned long)flags);
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::SetDisplayMode(DWORD width, DWORD height, DWORD bpp, DWORD refresh, DWORD flags)
{
    (void)refresh; (void)flags;
    // Remembered, not applied: the display is changed by the fullscreen
    // swapchain the primary surface creates, with the window fitted to it,
    // as ROMetal's Direct3D 9 does for the client's other renderer.
    if (!width || !height) return DDERR_INVALIDPARAMS;
    m_modeWidth = width;
    m_modeHeight = height;
    m_modeBpp = bpp;
    DLOG_INFO("ddraw: SetDisplayMode(%lu, %lu, %lu)", (unsigned long)width, (unsigned long)height, (unsigned long)bpp);
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::WaitForVerticalBlank(DWORD flags, HANDLE event)
{
    (void)flags; (void)event;
    // Presentation is paced on the Metal side (and by ROMetal's frame cap),
    // so waiting here as well would only add a frame of latency.
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetAvailableVidMem(LPDDSCAPS2 caps, LPDWORD total, LPDWORD free)
{
    (void)caps;
    DDCAPS c;
    memset(&c, 0, sizeof(c));
    c.dwSize = sizeof(c);
    FillCaps(&c, m_adapter);
    if (total) *total = c.dwVidMemTotal;
    if (free) *free = c.dwVidMemFree;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::GetSurfaceFromDC(HDC dc, LPDIRECTDRAWSURFACE7 *surface)
{
    (void)dc;
    if (surface) *surface = nullptr;
    DDRAW_STUB();
    return DDERR_NOTFOUND;
}

HRESULT STDMETHODCALLTYPE DirectDraw::RestoreAllSurfaces() { return DD_OK; }
HRESULT STDMETHODCALLTYPE DirectDraw::TestCooperativeLevel() { return DD_OK; }

// A fixed identity, so a client that remembers its device finds it again.
static const GUID kDeviceIdentifier = { 0x52e3a1f5, 0x7d0c, 0x4c1e, { 0x9a, 0x51, 0x52, 0x4f, 0x4d, 0x54, 0x4c, 0x37 } };

HRESULT STDMETHODCALLTYPE DirectDraw::GetDeviceIdentifier(LPDDDEVICEIDENTIFIER2 id, DWORD flags)
{
    (void)flags;
    if (!id) return DDERR_INVALIDPARAMS;
    memset(id, 0, sizeof(*id));
    lstrcpynA(id->szDriver, "rometal.dll", sizeof(id->szDriver));
    lstrcpynA(id->szDescription, m_adapter.deviceName[0] ? m_adapter.deviceName : "ROMetal", sizeof(id->szDescription));
    id->liDriverVersion.QuadPart = 0x0007000000000001LL;
    id->dwVendorId = 0x106b; // Apple
    id->guidDeviceIdentifier = kDeviceIdentifier;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::StartModeTest(LPSIZE modes, DWORD count, DWORD flags)
{
    (void)modes; (void)count; (void)flags;
    return DDERR_TESTFINISHED;
}

HRESULT STDMETHODCALLTYPE DirectDraw::EvaluateMode(DWORD flags, DWORD *timeout)
{
    (void)flags;
    if (timeout) *timeout = 0;
    return DDERR_TESTFINISHED;
}

// ---- IDirect3D7 ------------------------------------------------------------------------

void DirectDraw::FillDeviceDesc(D3DDEVICEDESC7 *d, const GUID &guid) const
{
    memset(d, 0, sizeof(*d));
    d->dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                   D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY | D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                   D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP |
                   D3DDEVCAPS_TEXTURENONLOCALVIDMEM | D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX |
                   D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_CANBLTSYSTONONLOCAL;
    if (IsEqualGUID(guid, IID_IDirect3DTnLHalDevice)) d->dwDevCaps |= D3DDEVCAPS_HWTRANSFORMANDLIGHT;

    D3DPRIMCAPS p;
    memset(&p, 0, sizeof(p));
    p.dwSize = sizeof(p);
    p.dwMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW;
    // No D3DPRASTERCAPS_ZBUFFERLESSHSR: the client attaches a depth buffer only without it.
    p.dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX |
                     D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_ANISOTROPY |
                     D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG | D3DPRASTERCAPS_FOGRANGE;
    p.dwZCmpCaps = p.dwAlphaCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL |
                                      D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    p.dwSrcBlendCaps = p.dwDestBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR |
        D3DPBLENDCAPS_INVSRCCOLOR | D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA |
        D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_INVDESTCOLOR | D3DPBLENDCAPS_SRCALPHASAT |
        D3DPBLENDCAPS_BOTHSRCALPHA | D3DPBLENDCAPS_BOTHINVSRCALPHA;
    p.dwShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
                    D3DPSHADECAPS_FOGGOURAUD;
    p.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TRANSPARENCY |
                      D3DPTEXTURECAPS_BORDER | D3DPTEXTURECAPS_PROJECTED;
    p.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR | D3DPTFILTERCAPS_MIPNEAREST |
        D3DPTFILTERCAPS_MIPLINEAR | D3DPTFILTERCAPS_LINEARMIPNEAREST | D3DPTFILTERCAPS_LINEARMIPLINEAR |
        D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC |
        D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
        D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    p.dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_DECALALPHA |
                           D3DPTBLENDCAPS_MODULATEALPHA | D3DPTBLENDCAPS_DECALMASK | D3DPTBLENDCAPS_MODULATEMASK |
                           D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD;
    p.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                             D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV;
    d->dpcLineCaps = p;
    d->dpcTriCaps = p;

    d->dwDeviceRenderBitDepth = DDBD_16 | DDBD_24 | DDBD_32;
    d->dwDeviceZBufferBitDepth = DDBD_16 | DDBD_24 | DDBD_32;
    DWORD maxTex = m_adapter.maxTextureSize ? m_adapter.maxTextureSize : 8192;
    d->dwMinTextureWidth = d->dwMinTextureHeight = 1;
    d->dwMaxTextureWidth = d->dwMaxTextureHeight = maxTex;
    d->dwMaxTextureRepeat = maxTex;
    d->dwMaxTextureAspectRatio = maxTex;
    d->dwMaxAnisotropy = 16;
    d->dvGuardBandLeft = -8192.0f;
    d->dvGuardBandTop = -8192.0f;
    d->dvGuardBandRight = 8191.0f;
    d->dvGuardBandBottom = 8191.0f;
    d->dvExtentsAdjust = 0.0f;
    d->dwStencilCaps = D3DSTENCILCAPS_KEEP | D3DSTENCILCAPS_ZERO | D3DSTENCILCAPS_REPLACE | D3DSTENCILCAPS_INCRSAT |
                       D3DSTENCILCAPS_DECRSAT | D3DSTENCILCAPS_INVERT | D3DSTENCILCAPS_INCR | D3DSTENCILCAPS_DECR;
    d->dwFVFCaps = 8;
    d->dwTextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 |
        D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_MODULATE2X | D3DTEXOPCAPS_MODULATE4X | D3DTEXOPCAPS_ADD |
        D3DTEXOPCAPS_ADDSIGNED | D3DTEXOPCAPS_ADDSIGNED2X | D3DTEXOPCAPS_SUBTRACT | D3DTEXOPCAPS_ADDSMOOTH |
        D3DTEXOPCAPS_BLENDDIFFUSEALPHA | D3DTEXOPCAPS_BLENDTEXTUREALPHA | D3DTEXOPCAPS_BLENDFACTORALPHA |
        D3DTEXOPCAPS_BLENDTEXTUREALPHAPM | D3DTEXOPCAPS_BLENDCURRENTALPHA | D3DTEXOPCAPS_PREMODULATE |
        D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATECOLOR_ADDALPHA |
        D3DTEXOPCAPS_MODULATEINVALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATEINVCOLOR_ADDALPHA | D3DTEXOPCAPS_DOTPRODUCT3;
    d->wMaxTextureBlendStages = 8;
    d->wMaxSimultaneousTextures = 8;
    d->dwMaxActiveLights = 8;
    d->dvMaxVertexW = 1e10f;
    d->deviceGUID = guid;
    d->wMaxUserClipPlanes = 6;
    d->wMaxVertexBlendMatrices = 0;
    d->dwVertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 | D3DVTXPCAPS_DIRECTIONALLIGHTS |
                                D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER;
}

HRESULT STDMETHODCALLTYPE DirectDraw::EnumDevices(LPD3DENUMDEVICESCALLBACK7 cb, void *ctx)
{
    if (!cb) return DDERR_INVALIDPARAMS;
    struct { const char *description, *name; const GUID *guid; } devices[] = {
        { "Direct3D HAL", "ROMetal HAL", &IID_IDirect3DHALDevice },
        { "Direct3D T&L HAL", "ROMetal T&L HAL", &IID_IDirect3DTnLHalDevice },
    };
    for (auto &dev : devices) {
        D3DDEVICEDESC7 desc;
        FillDeviceDesc(&desc, *dev.guid);
        char description[64], name[64];
        lstrcpynA(description, dev.description, sizeof(description));
        lstrcpynA(name, dev.name, sizeof(name));
        if (cb(description, name, &desc, ctx) == D3DENUMRET_CANCEL) break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::CreateDevice(REFCLSID rclsid, IDirectDrawSurface7 *target, IDirect3DDevice7 **out)
{
    if (!out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    Surface *s = FromInterface(target);
    if (!s || !s->IsRenderable()) {
        DLOG_WARN("ddraw: CreateDevice on a surface that is not a 3D render target");
        return DDERR_INVALIDCAPS;
    }
    if (!m_device) return DDERR_NODIRECTDRAWHW;
    Device7 *d = new (std::nothrow) Device7(this, s, rclsid);
    if (!d) return DDERR_OUTOFMEMORY;
    HRESULT hr = d->Init();
    if (FAILED(hr)) {
        d->Release();
        return hr;
    }
    *out = d;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::CreateVertexBuffer(D3DVERTEXBUFFERDESC *desc, IDirect3DVertexBuffer7 **out, DWORD flags)
{
    (void)flags;
    if (!desc || !out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    VertexBuffer7 *vb = new (std::nothrow) VertexBuffer7(this, *desc);
    if (!vb) return DDERR_OUTOFMEMORY;
    if (!vb->Create()) {
        vb->Release();
        return DDERR_OUTOFMEMORY;
    }
    *out = vb;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::EnumZBufferFormats(REFCLSID device, LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx)
{
    (void)device;
    if (!cb) return DDERR_INVALIDPARAMS;
    const r9::Format formats[] = { r9::FMT_D16, r9::FMT_D24X8, r9::FMT_D24S8 };
    for (r9::Format f : formats) {
        DDPIXELFORMAT pf;
        FillPixelFormat(f, &pf);
        if (cb(&pf, ctx) == D3DENUMRET_CANCEL) break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE DirectDraw::EvictManagedTextures() { return D3D_OK; }

// ---- clippers ---------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Clipper::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectDrawClipper)) {
        *out = this;
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Clipper::AddRef() { return (ULONG)InterlockedIncrement(&m_refs); }

ULONG STDMETHODCALLTYPE Clipper::Release()
{
    LONG r = InterlockedDecrement(&m_refs);
    if (r == 0) delete this;
    return (ULONG)r;
}

HRESULT STDMETHODCALLTYPE Clipper::GetClipList(LPRECT rect, LPRGNDATA list, LPDWORD size)
{
    (void)rect; (void)list;
    if (size) *size = 0;
    return DDERR_NOCLIPLIST;
}

HRESULT STDMETHODCALLTYPE Clipper::GetHWnd(HWND *window)
{
    if (!window) return DDERR_INVALIDPARAMS;
    *window = m_window;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Clipper::Initialize(LPDIRECTDRAW dd, DWORD flags) { (void)dd; (void)flags; return DDERR_ALREADYINITIALIZED; }

HRESULT STDMETHODCALLTYPE Clipper::IsClipListChanged(WINBOOL *changed)
{
    if (!changed) return DDERR_INVALIDPARAMS;
    *changed = FALSE;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Clipper::SetClipList(LPRGNDATA list, DWORD flags) { (void)list; (void)flags; return DD_OK; }

HRESULT STDMETHODCALLTYPE Clipper::SetHWnd(DWORD flags, HWND window)
{
    (void)flags;
    m_window = window;
    return DD_OK;
}

} // namespace ddraw

// ---- exports ------------------------------------------------------------------------------

using namespace ddraw;

extern "C" {

__declspec(dllexport) HRESULT WINAPI DirectDrawCreateEx(GUID *guid, void **out, REFIID iid, IUnknown *outer)
{
    (void)guid;
    if (!out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!IsEqualGUID(iid, IID_IDirectDraw7)) return DDERR_INVALIDPARAMS;
    DirectDraw *dd = new (std::nothrow) DirectDraw();
    if (!dd) return DDERR_OUTOFMEMORY;
    if (!dd->Init()) {
        Log(1, "DirectDrawCreateEx failed: ROMetal's Metal backend is not available");
        dd->Release();
        return DDERR_NODIRECTDRAWHW;
    }
    DLOG_INFO("ddraw: DirectDrawCreateEx on %s", dd->Adapter().deviceName);
    *out = dd->DD7();
    return DD_OK;
}

__declspec(dllexport) HRESULT WINAPI DirectDrawCreate(GUID *guid, LPDIRECTDRAW *out, IUnknown *outer)
{
    (void)guid; (void)outer;
    if (out) *out = nullptr;
    Log(1, "ddraw: DirectDrawCreate (DirectDraw 1) is not supported by ROMetal; only DirectDrawCreateEx");
    return DDERR_UNSUPPORTED;
}

__declspec(dllexport) HRESULT WINAPI DirectDrawCreateClipper(DWORD flags, LPDIRECTDRAWCLIPPER *out, IUnknown *outer)
{
    (void)flags;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!out) return DDERR_INVALIDPARAMS;
    *out = new (std::nothrow) Clipper();
    return *out ? DD_OK : DDERR_OUTOFMEMORY;
}

// One device: the primary display, with a null GUID.
__declspec(dllexport) HRESULT WINAPI DirectDrawEnumerateExA(LPDDENUMCALLBACKEXA cb, LPVOID ctx, DWORD flags)
{
    (void)flags;
    if (!cb) return DDERR_INVALIDPARAMS;
    char description[] = "Primary Display Driver", name[] = "display";
    cb(nullptr, description, name, ctx, nullptr);
    return DD_OK;
}

__declspec(dllexport) HRESULT WINAPI DirectDrawEnumerateExW(LPDDENUMCALLBACKEXW cb, LPVOID ctx, DWORD flags)
{
    (void)flags;
    if (!cb) return DDERR_INVALIDPARAMS;
    wchar_t description[] = L"Primary Display Driver", name[] = L"display";
    cb(nullptr, description, name, ctx, nullptr);
    return DD_OK;
}

__declspec(dllexport) HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, LPVOID ctx)
{
    if (!cb) return DDERR_INVALIDPARAMS;
    char description[] = "Primary Display Driver", name[] = "display";
    cb(nullptr, description, name, ctx);
    return DD_OK;
}

__declspec(dllexport) HRESULT WINAPI DirectDrawEnumerateW(LPDDENUMCALLBACKW cb, LPVOID ctx)
{
    if (!cb) return DDERR_INVALIDPARAMS;
    wchar_t description[] = L"Primary Display Driver", name[] = L"display";
    cb(nullptr, description, name, ctx);
    return DD_OK;
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    (void)clsid; (void)iid;
    if (out) *out = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

__declspec(dllexport) HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
__declspec(dllexport) HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

// What Windows' ddraw.dll exports for its own components; present so that
// nothing importing them fails to load.
__declspec(dllexport) void WINAPI AcquireDDThreadLock(void) {}
__declspec(dllexport) void WINAPI ReleaseDDThreadLock(void) {}
__declspec(dllexport) HRESULT WINAPI D3DParseUnknownCommand(void *command, void **next)
{
    (void)command;
    if (next) *next = nullptr;
    return DDERR_UNSUPPORTED;
}
__declspec(dllexport) ULONG WINAPI DDInternalLock(DWORD a, DWORD b) { (void)a; (void)b; return 0; }
__declspec(dllexport) ULONG WINAPI DDInternalUnlock(DWORD a) { (void)a; return 0; }
__declspec(dllexport) HRESULT WINAPI GetDDSurfaceLocal(DWORD a, DWORD b, DWORD c) { (void)a; (void)b; (void)c; return DDERR_UNSUPPORTED; }
__declspec(dllexport) HRESULT WINAPI GetSurfaceFromDC(HDC dc, LPDIRECTDRAWSURFACE7 *surface, HDC *dc2)
{
    (void)dc; (void)dc2;
    if (surface) *surface = nullptr;
    return DDERR_NOTFOUND;
}
__declspec(dllexport) HRESULT WINAPI RegisterSpecialCase(DWORD a, DWORD b, DWORD c, DWORD d)
{
    (void)a; (void)b; (void)c; (void)d;
    return DD_OK;
}
__declspec(dllexport) void WINAPI SetAppCompatData(DWORD index, DWORD data) { (void)index; (void)data; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
    return TRUE;
}

} // extern "C"
