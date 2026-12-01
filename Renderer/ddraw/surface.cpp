// IDirectDrawSurface7: the screen, the backbuffer, render targets, textures,
// depth buffers and plain system-memory surfaces, and the blits between them.
#include "ddraw_private.h"

#include <new>

namespace ddraw {

namespace {

bool InBounds(const RECT &r, uint32_t w, uint32_t h)
{
    return r.left >= 0 && r.top >= 0 && r.right <= (LONG)w && r.bottom <= (LONG)h && r.left < r.right && r.top < r.bottom;
}

RECT FullRect(uint32_t w, uint32_t h) { return RECT{ 0, 0, (LONG)w, (LONG)h }; }

// Clips dst to the destination's bounds and src the same way, keeping the
// two in proportion. False when nothing is left.
bool ClipBlt(RECT *dst, RECT *src, uint32_t dw, uint32_t dh)
{
    LONG w = dst->right - dst->left, h = dst->bottom - dst->top;
    LONG sw = src->right - src->left, sh = src->bottom - src->top;
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return false;
    if (dst->left < 0) { src->left += (LONG)((int64_t)-dst->left * sw / w); dst->left = 0; }
    if (dst->top < 0) { src->top += (LONG)((int64_t)-dst->top * sh / h); dst->top = 0; }
    if (dst->right > (LONG)dw) { src->right -= (LONG)((int64_t)(dst->right - (LONG)dw) * sw / w); dst->right = (LONG)dw; }
    if (dst->bottom > (LONG)dh) { src->bottom -= (LONG)((int64_t)(dst->bottom - (LONG)dh) * sh / h); dst->bottom = (LONG)dh; }
    return dst->right > dst->left && dst->bottom > dst->top && src->right > src->left && src->bottom > src->top;
}

inline uint32_t ReadPixel(const uint8_t *p, uint32_t bytes)
{
    if (bytes == 4) { uint32_t v; memcpy(&v, p, 4); return v; }
    uint16_t v; memcpy(&v, p, 2); return v;
}

inline void WritePixel(uint8_t *p, uint32_t bytes, uint32_t v)
{
    if (bytes == 4) memcpy(p, &v, 4);
    else { uint16_t s = (uint16_t)v; memcpy(p, &s, 2); }
}

// ---- lazy locks -----------------------------------------------------------------
//
// The client locks and unlocks the backbuffer on every Present without
// touching it, and only sometimes reads or writes it in between (a
// screenshot, a screen shake). Reading a render target back means waiting
// for the GPU, so a lock that read it up front would cost a stall a frame.
//
// Instead a lock of a surface whose GPU copy is newer hands out its system
// copy with no access at all. The first touch faults into the handler below,
// which reads the GPU copy back, then allows reads; the first write marks it
// dirty and allows writes. Unlock uploads only what was written. A lock that
// is never touched costs two VirtualProtect calls.

struct LazyLock {
    Surface *surface;
    r9::Surface *r9;
    uint8_t *base;
    SIZE_T size;
    int state; // 0 untouched, 1 read back, 2 written
};

constexpr int kLazySlots = 4;
LazyLock g_lazy[kLazySlots];
volatile LONG g_lazyActive;
CRITICAL_SECTION g_lazyLock;
INIT_ONCE g_lazyOnce = INIT_ONCE_STATIC_INIT;
bool g_lazyDisabled;

LONG CALLBACK LazyLockHandler(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !g_lazyActive) return EXCEPTION_CONTINUE_SEARCH;
    if (ep->ExceptionRecord->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    ULONG_PTR kind = ep->ExceptionRecord->ExceptionInformation[0];
    uint8_t *addr = (uint8_t *)ep->ExceptionRecord->ExceptionInformation[1];
    LONG result = EXCEPTION_CONTINUE_SEARCH;
    EnterCriticalSection(&g_lazyLock);
    for (int i = 0; i < kLazySlots; ++i) {
        LazyLock &l = g_lazy[i];
        if (!l.surface || addr < l.base || addr >= l.base + l.size) continue;
        DWORD old;
        bool write = kind == 1;
        if (l.state == 0) {
            VirtualProtect(l.base, l.size, PAGE_READWRITE, &old);
            r9::SurfaceSync(l.r9);
            l.state = write ? 2 : 1;
            if (!write) VirtualProtect(l.base, l.size, PAGE_READONLY, &old);
            result = EXCEPTION_CONTINUE_EXECUTION;
        } else if (l.state == 1 && write) {
            VirtualProtect(l.base, l.size, PAGE_READWRITE, &old);
            l.state = 2;
            result = EXCEPTION_CONTINUE_EXECUTION;
        }
        break;
    }
    LeaveCriticalSection(&g_lazyLock);
    return result;
}

BOOL CALLBACK LazyInit(PINIT_ONCE, PVOID, PVOID *)
{
    InitializeCriticalSection(&g_lazyLock);
    char env[8];
    if (GetEnvironmentVariableA("ROMETAL_DDRAW_EAGER_LOCKS", env, sizeof(env)) && env[0] && env[0] != '0') {
        g_lazyDisabled = true;
        DLOG_INFO("ddraw: render target locks read back eagerly (ROMETAL_DDRAW_EAGER_LOCKS)");
        return TRUE;
    }
    if (!AddVectoredExceptionHandler(1, LazyLockHandler)) {
        g_lazyDisabled = true;
        DLOG_WARN("ddraw: no exception handler; render target locks read back eagerly");
    }
    return TRUE;
}

// Starts a lazy lock of the whole system copy; -1 when it cannot be lazy.
int LazyBegin(Surface *s, r9::Surface *r9, uint8_t *data, uint32_t pitch, uint32_t rows)
{
    InitOnceExecuteOnce(&g_lazyOnce, LazyInit, nullptr, nullptr);
    if (g_lazyDisabled) return -1;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    SIZE_T page = si.dwPageSize ? si.dwPageSize : 4096;
    // The system copy is a VirtualAlloc of its own, so whole pages of it are ours.
    if ((uintptr_t)data % page) return -1;
    SIZE_T size = ((SIZE_T)pitch * rows + page - 1) / page * page;
    EnterCriticalSection(&g_lazyLock);
    int slot = -1;
    for (int i = 0; i < kLazySlots; ++i)
        if (!g_lazy[i].surface) { slot = i; break; }
    if (slot >= 0) {
        DWORD old;
        if (VirtualProtect(data, size, PAGE_NOACCESS, &old)) {
            g_lazy[slot] = LazyLock{ s, r9, data, size, 0 };
            InterlockedIncrement(&g_lazyActive);
        } else {
            slot = -1;
        }
    }
    LeaveCriticalSection(&g_lazyLock);
    return slot;
}

// Ends it; true when the client wrote to the pixels.
bool LazyEnd(int slot)
{
    EnterCriticalSection(&g_lazyLock);
    LazyLock l = g_lazy[slot];
    DWORD old;
    VirtualProtect(l.base, l.size, PAGE_READWRITE, &old);
    g_lazy[slot] = LazyLock{};
    InterlockedDecrement(&g_lazyActive);
    LeaveCriticalSection(&g_lazyLock);
    return l.state == 2;
}

} // namespace

Surface *FromInterface(IDirectDrawSurface7 *iface)
{
    // Every IDirectDrawSurface7 the client holds is one of ours.
    return static_cast<Surface *>(iface);
}

// ---- creation ----------------------------------------------------------------------

Surface::Surface(DirectDraw *dd, SurfaceKind kind, const DDSURFACEDESC2 &desc)
    : m_dd(dd), m_kind(kind), m_desc(desc)
{
    m_dd->AddRef();
}

Surface::~Surface()
{
    if (m_locked && m_lazySlot >= 0) LazyEnd(m_lazySlot);
    if (m_dc) ReleaseDC(m_dc);
    // Levels and the flip chain's backbuffer belong to the root surface.
    for (Surface *s = m_nextLevel; s;) {
        Surface *next = s->m_nextLevel;
        s->m_nextLevel = nullptr;
        s->m_texture = nullptr;
        delete s;
        s = next;
    }
    if (m_flipBack) {
        delete m_flipBack;
        m_flipBack = nullptr;
    }
    if (m_depth) m_depth->Release();
    if (m_clipper) m_clipper->Release();
    if (!m_root && m_texture) r9::Release(m_texture);
    if (m_ownsR9 && m_r9) r9::Release(m_r9);
    if (m_dib) DeleteObject(m_dib);
    m_dd->ForgetSurface(this);
    m_dd->Release();
}

HRESULT Surface::Create()
{
    DWORD caps = m_desc.ddsCaps.dwCaps;
    switch (m_kind) {
    case SurfaceKind::Primary: {
        uint32_t w, h;
        m_dd->DisplayMode(&w, &h);
        m_desc.dwWidth = w;
        m_desc.dwHeight = h;
        m_format = r9::FMT_X8R8G8B8;
        m_desc.ddsCaps.dwCaps |= DDSCAPS_VISIBLE | DDSCAPS_FRONTBUFFER | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
        if ((caps & DDSCAPS_FLIP) && (m_desc.dwFlags & DDSD_BACKBUFFERCOUNT) && m_desc.dwBackBufferCount) {
            // A fullscreen flip chain: the device is created here, at the
            // mode's size, and the chain's backbuffer is its backbuffer.
            r9::Device *dev = m_dd->EnsureDevice(w, h);
            if (!dev) return DDERR_NODIRECTDRAWHW;
            DDSURFACEDESC2 bd = m_desc;
            bd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
            bd.ddsCaps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_3DDEVICE | DDSCAPS_FLIP | DDSCAPS_COMPLEX |
                                DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
            Surface *back = new (std::nothrow) Surface(m_dd, SurfaceKind::BackBuffer, bd);
            if (!back) return DDERR_OUTOFMEMORY;
            back->m_root = this;
            back->m_format = r9::FMT_X8R8G8B8;
            back->BindBackBuffer(r9::BackBuffer(dev));
            m_flipBack = back;
            m_dd->SetBackBufferSurface(back);
        } else if (caps & DDSCAPS_3DDEVICE) {
            DLOG_WARN_ONCE("ddraw: rendering straight into the primary surface is not supported; use a backbuffer");
        }
        return DD_OK;
    }
    case SurfaceKind::BackBuffer: {
        r9::Device *dev = m_dd->EnsureDevice(m_desc.dwWidth, m_desc.dwHeight);
        if (!dev) return DDERR_NODIRECTDRAWHW;
        r9::SurfaceInfo info;
        r9::Surface *bb = r9::BackBuffer(dev);
        if (!bb) return DDERR_NODIRECTDRAWHW;
        r9::Describe(bb, &info);
        m_desc.dwWidth = info.width;
        m_desc.dwHeight = info.height;
        m_format = info.format;
        m_desc.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
        BindBackBuffer(bb);
        m_dd->SetBackBufferSurface(this);
        return DD_OK;
    }
    case SurfaceKind::RenderTarget: {
        if (!(m_desc.dwFlags & DDSD_WIDTH) || !(m_desc.dwFlags & DDSD_HEIGHT)) return DDERR_INVALIDPARAMS;
        r9::Device *dev = m_dd->EnsureDevice(0, 0);
        if (!dev) return DDERR_NODIRECTDRAWHW;
        m_format = (m_desc.dwFlags & DDSD_PIXELFORMAT) ? FormatFromPixelFormat(m_desc.ddpfPixelFormat) : r9::FMT_X8R8G8B8;
        if (m_format == r9::FMT_UNKNOWN) m_format = r9::FMT_X8R8G8B8;
        m_r9 = r9::CreateRenderTarget(dev, m_desc.dwWidth, m_desc.dwHeight, m_format);
        if (!m_r9) return DDERR_OUTOFVIDEOMEMORY;
        m_ownsR9 = true;
        m_renderable = true;
        m_desc.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
        return DD_OK;
    }
    case SurfaceKind::Depth: {
        if (!(m_desc.dwFlags & DDSD_WIDTH) || !(m_desc.dwFlags & DDSD_HEIGHT)) return DDERR_INVALIDPARAMS;
        r9::Device *dev = m_dd->EnsureDevice(0, 0);
        if (!dev) return DDERR_NODIRECTDRAWHW;
        m_format = (m_desc.dwFlags & DDSD_PIXELFORMAT) ? FormatFromPixelFormat(m_desc.ddpfPixelFormat) : r9::FMT_D24X8;
        if (m_format < r9::FMT_D16) m_format = r9::FMT_D24X8;
        m_r9 = r9::CreateDepthStencil(dev, m_desc.dwWidth, m_desc.dwHeight, m_format);
        if (!m_r9) return DDERR_OUTOFVIDEOMEMORY;
        m_ownsR9 = true;
        m_desc.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
        return DD_OK;
    }
    case SurfaceKind::Texture:
        return CreateTextureChain();
    case SurfaceKind::SystemMemory:
        return CreateSystemMemory();
    }
    return DDERR_INVALIDCAPS;
}

HRESULT Surface::CreateTextureChain()
{
    if (!(m_desc.dwFlags & DDSD_WIDTH) || !(m_desc.dwFlags & DDSD_HEIGHT) || !m_desc.dwWidth || !m_desc.dwHeight)
        return DDERR_INVALIDPARAMS;
    r9::Device *dev = m_dd->EnsureDevice(0, 0);
    if (!dev) return DDERR_NODIRECTDRAWHW;
    DWORD caps = m_desc.ddsCaps.dwCaps;
    m_format = (m_desc.dwFlags & DDSD_PIXELFORMAT) ? FormatFromPixelFormat(m_desc.ddpfPixelFormat) : r9::FMT_X8R8G8B8;
    if (m_format == r9::FMT_UNKNOWN || m_format >= r9::FMT_D16) {
        DLOG_WARN("ddraw: texture in a pixel format ROMetal has no use for (flags %#lx, %lu bits)",
                  (unsigned long)m_desc.ddpfPixelFormat.dwFlags, (unsigned long)m_desc.ddpfPixelFormat.dwRGBBitCount);
        return DDERR_INVALIDPIXELFORMAT;
    }
    bool renderTarget = (caps & DDSCAPS_3DDEVICE) != 0;
    if ((m_desc.dwFlags & DDSD_CKSRCBLT) && !renderTarget) {
        m_hasSrcKey = true;
        m_srcKey = m_desc.ddckCKSrcBlt;
        DLOG_WARN_ONCE("ddraw: colour-keyed textures are drawn without their key");
    }

    uint32_t full = 1;
    for (uint32_t d = m_desc.dwWidth > m_desc.dwHeight ? m_desc.dwWidth : m_desc.dwHeight; d > 1; d >>= 1) ++full;
    uint32_t levels = 1;
    if ((caps & DDSCAPS_MIPMAP) && !renderTarget) {
        levels = (m_desc.dwFlags & DDSD_MIPMAPCOUNT) && m_desc.dwMipMapCount ? m_desc.dwMipMapCount : full;
        if (levels > full) levels = full;
    }

    m_texture = r9::CreateTexture(dev, m_desc.dwWidth, m_desc.dwHeight, levels, m_format, renderTarget);
    if (!m_texture) return DDERR_OUTOFVIDEOMEMORY;
    m_r9 = r9::TextureLevel(m_texture, 0);
    m_renderable = renderTarget;
    m_level = 0;
    m_desc.ddsCaps.dwCaps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
    if (levels > 1) {
        m_desc.dwFlags |= DDSD_MIPMAPCOUNT;
        m_desc.dwMipMapCount = levels;
        m_desc.ddsCaps.dwCaps |= DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
    }

    // The other levels: surfaces of their own, owned by this one, reached
    // through GetAttachedSurface as on Windows.
    Surface *prev = this;
    for (uint32_t l = 1; l < levels; ++l) {
        DDSURFACEDESC2 ld = m_desc;
        ld.dwWidth = m_desc.dwWidth >> l ? m_desc.dwWidth >> l : 1;
        ld.dwHeight = m_desc.dwHeight >> l ? m_desc.dwHeight >> l : 1;
        ld.dwMipMapCount = levels - l;
        ld.ddsCaps.dwCaps2 |= DDSCAPS2_MIPMAPSUBLEVEL;
        Surface *s = new (std::nothrow) Surface(m_dd, SurfaceKind::Texture, ld);
        if (!s) return DDERR_OUTOFMEMORY;
        s->m_root = this;
        s->m_texture = m_texture;
        s->m_r9 = r9::TextureLevel(m_texture, l);
        s->m_level = l;
        s->m_format = m_format;
        s->m_hasSrcKey = m_hasSrcKey;
        s->m_srcKey = m_srcKey;
        prev->m_nextLevel = s;
        prev = s;
    }
    return DD_OK;
}

HRESULT Surface::CreateSystemMemory()
{
    if (!(m_desc.dwFlags & DDSD_WIDTH) || !(m_desc.dwFlags & DDSD_HEIGHT) || !m_desc.dwWidth || !m_desc.dwHeight)
        return DDERR_INVALIDPARAMS;
    m_format = (m_desc.dwFlags & DDSD_PIXELFORMAT) ? FormatFromPixelFormat(m_desc.ddpfPixelFormat) : r9::FMT_X8R8G8B8;
    if (m_format == r9::FMT_UNKNOWN || m_format >= r9::FMT_D16) m_format = r9::FMT_X8R8G8B8;
    if (m_desc.dwFlags & DDSD_CKSRCBLT) {
        m_hasSrcKey = true;
        m_srcKey = m_desc.ddckCKSrcBlt;
    }
    // A DIB section: GDI draws into it directly, and Lock hands out its bits.
    uint32_t bytes = r9::FormatBytes(m_format);
    struct { BITMAPINFOHEADER h; DWORD masks[3]; } bi;
    memset(&bi, 0, sizeof(bi));
    bi.h.biSize = sizeof(bi.h);
    bi.h.biWidth = (LONG)m_desc.dwWidth;
    bi.h.biHeight = -(LONG)m_desc.dwHeight;
    bi.h.biPlanes = 1;
    bi.h.biBitCount = (WORD)(bytes * 8);
    if (bytes == 2) {
        DDPIXELFORMAT pf;
        FillPixelFormat(m_format, &pf);
        bi.h.biCompression = BI_BITFIELDS;
        bi.masks[0] = pf.dwRBitMask;
        bi.masks[1] = pf.dwGBitMask;
        bi.masks[2] = pf.dwBBitMask;
    } else {
        bi.h.biCompression = BI_RGB;
    }
    void *bits = nullptr;
    m_dib = CreateDIBSection(nullptr, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!m_dib || !bits) return DDERR_OUTOFMEMORY;
    m_bits = (uint8_t *)bits;
    m_pitch = (m_desc.dwWidth * bytes + 3) & ~3u;
    memset(m_bits, 0, (size_t)m_pitch * m_desc.dwHeight);
    m_desc.ddsCaps.dwCaps |= DDSCAPS_SYSTEMMEMORY;
    m_desc.ddsCaps.dwCaps &= ~(DWORD)(DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM);
    if (!(m_desc.ddsCaps.dwCaps & DDSCAPS_OFFSCREENPLAIN)) m_desc.ddsCaps.dwCaps |= DDSCAPS_OFFSCREENPLAIN;
    return DD_OK;
}

// ---- IUnknown ----------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Surface::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectDrawSurface7)) {
        *out = static_cast<IDirectDrawSurface7 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Surface::AddRef() { return (ULONG)InterlockedIncrement(&m_refs); }

ULONG STDMETHODCALLTYPE Surface::Release()
{
    LONG r = InterlockedDecrement(&m_refs);
    // A mip level or a flip chain's backbuffer goes with its root.
    if (r == 0 && !m_root) delete this;
    if (r < 0) {
        InterlockedIncrement(&m_refs);
        return 0;
    }
    return (ULONG)r;
}

// ---- description ---------------------------------------------------------------------

void Surface::FillDesc(DDSURFACEDESC2 *out) const
{
    DDSURFACEDESC2 d = m_desc;
    d.dwSize = sizeof(d);
    d.dwFlags |= DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwFlags &= ~(DWORD)(DDSD_LPSURFACE | DDSD_BACKBUFFERCOUNT);
    d.lpSurface = nullptr;
    if (m_kind != SurfaceKind::Depth && m_kind != SurfaceKind::Primary) {
        d.dwFlags |= DDSD_PITCH;
        uint32_t pitch = m_kind == SurfaceKind::SystemMemory ? m_pitch : m_desc.dwWidth * r9::FormatBytes(m_format);
        if (m_r9 && m_kind != SurfaceKind::SystemMemory) r9::SurfaceData(m_r9, &pitch);
        d.lPitch = (LONG)pitch;
    } else if (m_kind == SurfaceKind::Primary) {
        d.dwFlags |= DDSD_PITCH;
        d.lPitch = (LONG)(m_desc.dwWidth * 4);
    }
    FillPixelFormat(m_format, &d.ddpfPixelFormat);
    if (m_hasSrcKey) {
        d.dwFlags |= DDSD_CKSRCBLT;
        d.ddckCKSrcBlt = m_srcKey;
    } else {
        d.dwFlags &= ~(DWORD)DDSD_CKSRCBLT;
    }
    *out = d;
}

HRESULT STDMETHODCALLTYPE Surface::GetSurfaceDesc(LPDDSURFACEDESC2 desc)
{
    if (!desc || desc->dwSize != sizeof(DDSURFACEDESC2)) return DDERR_INVALIDPARAMS;
    FillDesc(desc);
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetPixelFormat(LPDDPIXELFORMAT pf)
{
    if (!pf) return DDERR_INVALIDPARAMS;
    FillPixelFormat(m_format, pf);
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetCaps(LPDDSCAPS2 caps)
{
    if (!caps) return DDERR_INVALIDPARAMS;
    *caps = m_desc.ddsCaps;
    return DD_OK;
}

// ---- attachments ----------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Surface::AddAttachedSurface(LPDIRECTDRAWSURFACE7 iface)
{
    Surface *s = FromInterface(iface);
    if (!s || s == this) return DDERR_INVALIDPARAMS;
    if (s->m_kind != SurfaceKind::Depth) return DDERR_CANNOTATTACHSURFACE;
    if (m_depth) return DDERR_SURFACEALREADYATTACHED;
    s->AddRef();
    m_depth = s;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::DeleteAttachedSurface(DWORD flags, LPDIRECTDRAWSURFACE7 iface)
{
    (void)flags;
    Surface *s = FromInterface(iface);
    if (!m_depth || (s && s != m_depth)) return DDERR_SURFACENOTATTACHED;
    m_depth->Release();
    m_depth = nullptr;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetAttachedSurface(LPDDSCAPS2 caps, LPDIRECTDRAWSURFACE7 *out)
{
    if (!caps || !out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    Surface *found = nullptr;
    if ((caps->dwCaps & DDSCAPS_MIPMAP) && m_nextLevel) found = m_nextLevel;
    else if ((caps->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP)) && m_flipBack) found = m_flipBack;
    else if ((caps->dwCaps & DDSCAPS_ZBUFFER) && m_depth) found = m_depth;
    else if ((caps->dwCaps & DDSCAPS_TEXTURE) && m_nextLevel) found = m_nextLevel;
    if (!found) return DDERR_NOTFOUND;
    found->AddRef();
    *out = found;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::EnumAttachedSurfaces(LPVOID ctx, LPDDENUMSURFACESCALLBACK7 cb)
{
    if (!cb) return DDERR_INVALIDPARAMS;
    Surface *list[] = { m_nextLevel, m_flipBack, m_depth };
    for (Surface *s : list) {
        if (!s) continue;
        DDSURFACEDESC2 d;
        s->FillDesc(&d);
        s->AddRef();
        if (cb(s, &d, ctx) == DDENUMRET_CANCEL) break;
    }
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::AddOverlayDirtyRect(LPRECT rect) { (void)rect; return DDERR_UNSUPPORTED; }
HRESULT STDMETHODCALLTYPE Surface::EnumOverlayZOrders(DWORD flags, LPVOID ctx, LPDDENUMSURFACESCALLBACK7 cb)
{
    (void)flags; (void)ctx; (void)cb;
    return DDERR_UNSUPPORTED;
}

// ---- pixels ---------------------------------------------------------------------------

uint8_t *Surface::Pixels(uint32_t *pitch)
{
    if (m_kind == SurfaceKind::SystemMemory) {
        *pitch = m_pitch;
        return m_bits;
    }
    if (!m_r9) return nullptr;
    return r9::SurfaceData(m_r9, pitch);
}

bool Surface::SyncPixels()
{
    if (m_kind == SurfaceKind::SystemMemory) return true;
    if (!m_r9 || m_kind == SurfaceKind::Depth) return false;
    return r9::SurfaceSync(m_r9);
}

void Surface::UploadPixels(const RECT *rect)
{
    if (m_kind == SurfaceKind::SystemMemory || !m_r9 || m_kind == SurfaceKind::Depth) return;
    r9::SurfaceUpload(m_r9, rect);
}

// ---- locks ------------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Surface::Lock(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD flags, HANDLE event)
{
    (void)event;
    if (!desc || (desc->dwSize != sizeof(DDSURFACEDESC2) && desc->dwSize != sizeof(DDSURFACEDESC))) return DDERR_INVALIDPARAMS;
    if (m_locked) return DDERR_SURFACEBUSY;
    if (m_dc) return DDERR_DCALREADYCREATED;

    // A fullscreen primary locks as its backbuffer would: there is no
    // separate front buffer to hand out.
    Surface *target = (m_kind == SurfaceKind::Primary && m_flipBack) ? m_flipBack : this;
    if (target->m_kind == SurfaceKind::Primary) {
        DLOG_WARN_ONCE("ddraw: Lock of the primary surface is not supported");
        return DDERR_UNSUPPORTED;
    }
    if (target->m_kind == SurfaceKind::Depth) {
        DLOG_WARN_ONCE("ddraw: Lock of a depth buffer is not supported");
        return DDERR_UNSUPPORTED;
    }

    RECT r = rect ? *rect : FullRect(target->Width(), target->Height());
    if (!InBounds(r, target->Width(), target->Height())) return DDERR_INVALIDRECT;

    uint32_t pitch = 0;
    uint8_t *data = target->Pixels(&pitch);
    if (!data) return DDERR_OUTOFMEMORY;

    int lazy = -1;
    bool gpuNewer = target->m_kind != SurfaceKind::SystemMemory && target->m_r9 &&
                    (target->m_renderable || target->m_kind == SurfaceKind::BackBuffer);
    if (gpuNewer && !(flags & DDLOCK_DISCARDCONTENTS)) {
        lazy = LazyBegin(target, target->m_r9, data, pitch, target->Height());
        if (lazy < 0) target->SyncPixels();
    } else if (target->m_kind == SurfaceKind::Texture && !(flags & DDLOCK_DISCARDCONTENTS)) {
        // A texture something was copied into on the GPU.
        target->SyncPixels();
    }

    uint32_t bytes = r9::FormatBytes(target->m_format);
    DWORD size = desc->dwSize;
    DDSURFACEDESC2 d;
    target->FillDesc(&d);
    d.dwSize = size;
    d.dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
    d.lPitch = (LONG)pitch;
    d.lpSurface = data + (size_t)r.top * pitch + (size_t)r.left * bytes;
    memcpy(desc, &d, size);

    m_locked = true;
    m_lockRect = r;
    m_lazySlot = lazy;
    if (target != this) {
        target->m_locked = true;
        target->m_lockRect = r;
        target->m_lazySlot = lazy;
    }
    // The upload on Unlock is skipped for a read-only lock.
    if (flags & DDLOCK_READONLY) m_lockRect.right = m_lockRect.left;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::Unlock(LPRECT rect)
{
    (void)rect;
    if (!m_locked) return DDERR_NOTLOCKED;
    Surface *target = (m_kind == SurfaceKind::Primary && m_flipBack) ? m_flipBack : this;
    bool upload = m_lockRect.right > m_lockRect.left;
    if (m_lazySlot >= 0) upload = LazyEnd(m_lazySlot) && upload;
    if (upload) target->UploadPixels(&m_lockRect);
    m_locked = false;
    m_lazySlot = -1;
    if (target != this) {
        target->m_locked = false;
        target->m_lazySlot = -1;
    }
    ++m_uniqueness;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetDC(HDC *dc)
{
    if (!dc) return DDERR_INVALIDPARAMS;
    *dc = nullptr;
    if (m_dc) return DDERR_DCALREADYCREATED;
    if (m_locked) return DDERR_SURFACEBUSY;
    if (m_kind == SurfaceKind::SystemMemory) {
        m_dc = CreateCompatibleDC(nullptr);
        if (!m_dc) return DDERR_CANTCREATEDC;
        m_oldBitmap = SelectObject(m_dc, m_dib);
        m_dcFromR9 = false;
        *dc = m_dc;
        return DD_OK;
    }
    Surface *target = (m_kind == SurfaceKind::Primary && m_flipBack) ? m_flipBack : this;
    if (!target->m_r9 || target->m_kind == SurfaceKind::Depth) return DDERR_CANTCREATEDC;
    HDC h = nullptr;
    if (FAILED(r9::SurfaceGetDC(target->m_r9, &h)) || !h) return DDERR_CANTCREATEDC;
    m_dc = h;
    m_dcFromR9 = true;
    *dc = h;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::ReleaseDC(HDC dc)
{
    if (!m_dc || (dc && dc != m_dc)) return DDERR_NODC;
    if (m_dcFromR9) {
        Surface *target = (m_kind == SurfaceKind::Primary && m_flipBack) ? m_flipBack : this;
        r9::SurfaceReleaseDC(target->m_r9, m_dc);
    } else {
        GdiFlush();
        SelectObject(m_dc, m_oldBitmap);
        DeleteDC(m_dc);
    }
    m_dc = nullptr;
    m_oldBitmap = nullptr;
    ++m_uniqueness;
    return DD_OK;
}

// ---- blits --------------------------------------------------------------------------------

HRESULT Surface::PresentFrom(Surface *src)
{
    r9::Device *dev = m_dd->R9();
    Surface *bb = m_dd->BackBufferSurface();
    if (!dev || !bb) return DDERR_NODIRECTDRAWHW;
    if (src != bb) {
        RECT sr = FullRect(src->Width(), src->Height());
        RECT dr = FullRect(bb->Width(), bb->Height());
        HRESULT hr = bb->BltFrom(src, dr, sr, false, 0, 0);
        if (FAILED(hr)) return hr;
    }
    return r9::Present(dev);
}

HRESULT Surface::BltColorFill(const RECT &dst, DWORD color)
{
    switch (m_kind) {
    case SurfaceKind::Primary:
        if (m_flipBack) return m_flipBack->BltColorFill(dst, color);
        return DD_OK;
    case SurfaceKind::Depth:
        DLOG_WARN_ONCE("ddraw: colour fill of a depth buffer ignored");
        return DD_OK;
    case SurfaceKind::BackBuffer:
    case SurfaceKind::RenderTarget:
        return r9::ColorFill(m_dd->R9(), m_r9, &dst, ToARGB(m_format, color));
    case SurfaceKind::Texture:
        if (m_renderable) return r9::ColorFill(m_dd->R9(), m_r9, &dst, ToARGB(m_format, color));
        SyncPixels();
        break;
    case SurfaceKind::SystemMemory:
        break;
    }
    uint32_t pitch;
    uint8_t *p = Pixels(&pitch);
    if (!p) return DDERR_GENERIC;
    uint32_t bytes = r9::FormatBytes(m_format);
    for (LONG y = dst.top; y < dst.bottom; ++y) {
        uint8_t *row = p + (size_t)y * pitch + (size_t)dst.left * bytes;
        for (LONG x = dst.left; x < dst.right; ++x, row += bytes) WritePixel(row, bytes, color);
    }
    UploadPixels(&dst);
    return DD_OK;
}

// Plain pixels, on the CPU: a copy or a nearest-neighbour stretch, with the
// source colour key and a format conversion where those apply.
HRESULT Surface::BltCpu(Surface *src, const RECT &dst, const RECT &sr, bool keyed, DWORD keyLow, DWORD keyHigh)
{
    if (!src->SyncPixels()) return DDERR_GENERIC;
    // Only part of a texture may be written: the rest has to be current too.
    if (m_kind == SurfaceKind::Texture) SyncPixels();
    uint32_t sp, dp;
    const uint8_t *s = src->Pixels(&sp);
    uint8_t *d = Pixels(&dp);
    if (!s || !d) return DDERR_GENERIC;
    uint32_t sb = r9::FormatBytes(src->m_format), db = r9::FormatBytes(m_format);
    LONG dw = dst.right - dst.left, dh = dst.bottom - dst.top;
    LONG sw = sr.right - sr.left, sh = sr.bottom - sr.top;
    bool sameFormat = src->m_format == m_format;

    if (dw == sw && dh == sh && !keyed) {
        for (LONG y = 0; y < dh; ++y)
            ConvertRow(src->m_format, s + (size_t)(sr.top + y) * sp + (size_t)sr.left * sb, m_format,
                       d + (size_t)(dst.top + y) * dp + (size_t)dst.left * db, (uint32_t)dw);
    } else {
        for (LONG y = 0; y < dh; ++y) {
            LONG sy = sr.top + (LONG)((int64_t)y * sh / dh);
            const uint8_t *srow = s + (size_t)sy * sp;
            uint8_t *drow = d + (size_t)(dst.top + y) * dp + (size_t)dst.left * db;
            for (LONG x = 0; x < dw; ++x, drow += db) {
                LONG sx = sr.left + (LONG)((int64_t)x * sw / dw);
                uint32_t p = ReadPixel(srow + (size_t)sx * sb, sb);
                if (keyed && p >= keyLow && p <= keyHigh) continue;
                if (!sameFormat) {
                    uint8_t tmp[4];
                    WritePixel(tmp, sb, p);
                    ConvertRow(src->m_format, tmp, m_format, drow, 1);
                } else {
                    WritePixel(drow, db, p);
                }
            }
        }
    }
    UploadPixels(&dst);
    return DD_OK;
}

// From anything with pixels on the CPU into a render target: a temporary
// texture holding the source rectangle, drawn as a quad. The colour key
// becomes the alpha the quad is tested against.
HRESULT Surface::BltToRenderTarget(Surface *src, const RECT &dst, const RECT &sr, bool keyed, DWORD keyLow, DWORD keyHigh)
{
    r9::Device *dev = m_dd->R9();
    if (!dev || !src->SyncPixels()) return DDERR_GENERIC;
    uint32_t sp;
    const uint8_t *s = src->Pixels(&sp);
    if (!s) return DDERR_GENERIC;
    uint32_t w = (uint32_t)(sr.right - sr.left), h = (uint32_t)(sr.bottom - sr.top);
    r9::Texture *tex = r9::CreateTexture(dev, w, h, 1, r9::FMT_A8R8G8B8, false);
    if (!tex) return DDERR_OUTOFVIDEOMEMORY;
    r9::Surface *level = r9::TextureLevel(tex, 0);
    uint32_t tp;
    uint8_t *t = r9::SurfaceData(level, &tp);
    uint32_t sb = r9::FormatBytes(src->m_format);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t *srow = s + (size_t)(sr.top + y) * sp + (size_t)sr.left * sb;
        uint32_t *trow = (uint32_t *)(t + (size_t)y * tp);
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t p = ReadPixel(srow + (size_t)x * sb, sb);
            trow[x] = (keyed && p >= keyLow && p <= keyHigh) ? 0 : (ToARGB(src->m_format, p) | 0xff000000u);
        }
    }
    r9::SurfaceUpload(level, nullptr);
    RECT whole = FullRect(w, h);
    HRESULT hr;
    if (!keyed) hr = r9::StretchRect(dev, level, &whole, m_r9, &dst, false);
    else {
        // The quad goes to the current render target; point it at this one
        // for the draw when it is not.
        hr = r9::DrawTextureRect(dev, tex, &whole, &dst, true, m_r9);
    }
    r9::Release(tex);
    return hr;
}

HRESULT Surface::BltFrom(Surface *src, const RECT &dst, const RECT &sr, bool keyed, DWORD keyLow, DWORD keyHigh)
{
    // A fullscreen primary is drawn into through its backbuffer.
    if (m_kind == SurfaceKind::Primary) return PresentFrom(src);
    if (src->m_kind == SurfaceKind::Primary) {
        if (!src->m_flipBack) {
            DLOG_WARN_ONCE("ddraw: Blt from the primary surface is not supported");
            return DDERR_UNSUPPORTED;
        }
        src = src->m_flipBack;
    }
    if (m_kind == SurfaceKind::Depth || src->m_kind == SurfaceKind::Depth) {
        DLOG_WARN_ONCE("ddraw: Blt between depth buffers is not supported");
        return DDERR_UNSUPPORTED;
    }
    r9::Device *dev = m_dd->R9();
    bool dstGpu = m_r9 && m_kind != SurfaceKind::SystemMemory;
    bool srcGpu = src->m_r9 && src->m_kind != SurfaceKind::SystemMemory;

    if (dstGpu && m_renderable) {
        if (srcGpu && !keyed) return r9::StretchRect(dev, src->m_r9, &sr, m_r9, &dst, false);
        if (srcGpu && keyed && src->m_kind == SurfaceKind::Texture && src->m_level == 0)
            return r9::DrawTextureRect(dev, src->m_texture, &sr, &dst, true, m_r9);
        return BltToRenderTarget(src, dst, sr, keyed, keyLow, keyHigh);
    }
    if (dstGpu && srcGpu && src->m_renderable && !keyed && m_format == src->m_format &&
        dst.right - dst.left == sr.right - sr.left && dst.bottom - dst.top == sr.bottom - sr.top) {
        // A render target into a texture, the same size: a copy on the GPU,
        // as the client's render-to-texture does.
        return r9::StretchRect(dev, src->m_r9, &sr, m_r9, &dst, false);
    }
    return BltCpu(src, dst, sr, keyed, keyLow, keyHigh);
}

HRESULT STDMETHODCALLTYPE Surface::Blt(LPRECT dstRect, LPDIRECTDRAWSURFACE7 srcIface, LPRECT srcRect, DWORD flags, LPDDBLTFX fx)
{
    Surface *bounds = (m_kind == SurfaceKind::Primary && m_flipBack) ? m_flipBack : this;
    RECT dst = dstRect ? *dstRect : FullRect(bounds->Width(), bounds->Height());

    if (flags & DDBLT_COLORFILL) {
        if (!fx) return DDERR_INVALIDPARAMS;
        RECT unused = dst;
        if (!ClipBlt(&dst, &unused, bounds->Width(), bounds->Height())) return DD_OK;
        return BltColorFill(dst, fx->dwFillColor);
    }
    if (flags & DDBLT_DEPTHFILL) {
        DLOG_WARN_ONCE("ddraw: depth fill ignored");
        return DD_OK;
    }
    Surface *src = FromInterface(srcIface);
    if (!src) return DDERR_INVALIDPARAMS;

    // The primary is the window: a blit into it presents, wherever on the
    // screen the client says it goes.
    if (m_kind == SurfaceKind::Primary) return PresentFrom(src);

    Surface *srcBounds = (src->m_kind == SurfaceKind::Primary && src->m_flipBack) ? src->m_flipBack : src;
    RECT sr = srcRect ? *srcRect : FullRect(srcBounds->Width(), srcBounds->Height());
    if (!InBounds(sr, srcBounds->Width(), srcBounds->Height())) return DDERR_INVALIDRECT;
    if (!ClipBlt(&dst, &sr, bounds->Width(), bounds->Height())) return DD_OK;

    bool keyed = false;
    DWORD lo = 0, hi = 0;
    if ((flags & DDBLT_KEYSRCOVERRIDE) && fx) {
        keyed = true;
        lo = fx->ddckSrcColorkey.dwColorSpaceLowValue;
        hi = fx->ddckSrcColorkey.dwColorSpaceHighValue;
    } else if ((flags & DDBLT_KEYSRC) && src->m_hasSrcKey) {
        keyed = true;
        lo = src->m_srcKey.dwColorSpaceLowValue;
        hi = src->m_srcKey.dwColorSpaceHighValue;
    }
    if (keyed && hi < lo) hi = lo;
    return BltFrom(src, dst, sr, keyed, lo, hi);
}

HRESULT STDMETHODCALLTYPE Surface::BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE7 srcIface, LPRECT srcRect, DWORD trans)
{
    Surface *src = FromInterface(srcIface);
    if (!src) return DDERR_INVALIDPARAMS;
    if (m_kind == SurfaceKind::Primary) return PresentFrom(src);
    RECT sr = srcRect ? *srcRect : FullRect(src->Width(), src->Height());
    if (!InBounds(sr, src->Width(), src->Height())) return DDERR_INVALIDRECT;
    RECT dst = { (LONG)x, (LONG)y, (LONG)x + (sr.right - sr.left), (LONG)y + (sr.bottom - sr.top) };
    if (!InBounds(dst, Width(), Height())) return DDERR_INVALIDRECT;
    bool keyed = (trans & DDBLTFAST_SRCCOLORKEY) && src->m_hasSrcKey;
    DWORD lo = keyed ? src->m_srcKey.dwColorSpaceLowValue : 0;
    DWORD hi = keyed ? src->m_srcKey.dwColorSpaceHighValue : 0;
    if (keyed && hi < lo) hi = lo;
    if (trans & DDBLTFAST_DESTCOLORKEY) DLOG_WARN_ONCE("ddraw: destination colour keys are not supported");
    return BltFrom(src, dst, sr, keyed, lo, hi);
}

HRESULT STDMETHODCALLTYPE Surface::BltBatch(LPDDBLTBATCH batch, DWORD count, DWORD flags)
{
    (void)batch; (void)count; (void)flags;
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE Surface::Flip(LPDIRECTDRAWSURFACE7 target, DWORD flags)
{
    (void)target; (void)flags;
    if (m_kind != SurfaceKind::Primary || !m_flipBack) return DDERR_NOTFLIPPABLE;
    return PresentFrom(m_flipBack);
}

HRESULT STDMETHODCALLTYPE Surface::GetBltStatus(DWORD flags) { (void)flags; return DD_OK; }
HRESULT STDMETHODCALLTYPE Surface::GetFlipStatus(DWORD flags) { (void)flags; return DD_OK; }

// ---- the rest -------------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Surface::GetClipper(LPDIRECTDRAWCLIPPER *clipper)
{
    if (!clipper) return DDERR_INVALIDPARAMS;
    *clipper = m_clipper;
    if (!m_clipper) return DDERR_NOCLIPPERATTACHED;
    m_clipper->AddRef();
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::SetClipper(LPDIRECTDRAWCLIPPER clipper)
{
    Clipper *c = static_cast<Clipper *>(clipper);
    if (c) c->AddRef();
    if (m_clipper) m_clipper->Release();
    m_clipper = c;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetColorKey(DWORD flags, LPDDCOLORKEY key)
{
    if (!key) return DDERR_INVALIDPARAMS;
    if ((flags & DDCKEY_SRCBLT) && m_hasSrcKey) {
        *key = m_srcKey;
        return DD_OK;
    }
    return DDERR_NOCOLORKEY;
}

HRESULT STDMETHODCALLTYPE Surface::SetColorKey(DWORD flags, LPDDCOLORKEY key)
{
    if (flags & DDCKEY_SRCBLT) {
        m_hasSrcKey = key != nullptr;
        if (key) m_srcKey = *key;
        if (!(flags & DDCKEY_COLORSPACE) && key) m_srcKey.dwColorSpaceHighValue = key->dwColorSpaceLowValue;
        return DD_OK;
    }
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetOverlayPosition(LPLONG x, LPLONG y) { (void)x; (void)y; return DDERR_NOTAOVERLAYSURFACE; }
HRESULT STDMETHODCALLTYPE Surface::SetOverlayPosition(LONG x, LONG y) { (void)x; (void)y; return DDERR_NOTAOVERLAYSURFACE; }

HRESULT STDMETHODCALLTYPE Surface::UpdateOverlay(LPRECT srcRect, LPDIRECTDRAWSURFACE7 dst, LPRECT dstRect, DWORD flags, LPDDOVERLAYFX fx)
{
    (void)srcRect; (void)dst; (void)dstRect; (void)flags; (void)fx;
    return DDERR_NOTAOVERLAYSURFACE;
}

HRESULT STDMETHODCALLTYPE Surface::UpdateOverlayDisplay(DWORD flags) { (void)flags; return DDERR_NOTAOVERLAYSURFACE; }
HRESULT STDMETHODCALLTYPE Surface::UpdateOverlayZOrder(DWORD flags, LPDIRECTDRAWSURFACE7 reference)
{
    (void)flags; (void)reference;
    return DDERR_NOTAOVERLAYSURFACE;
}

HRESULT STDMETHODCALLTYPE Surface::GetPalette(LPDIRECTDRAWPALETTE *palette)
{
    if (palette) *palette = nullptr;
    return DDERR_NOPALETTEATTACHED;
}

HRESULT STDMETHODCALLTYPE Surface::SetPalette(LPDIRECTDRAWPALETTE palette)
{
    (void)palette;
    DDRAW_STUB();
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE Surface::Initialize(LPDIRECTDRAW dd, LPDDSURFACEDESC2 desc) { (void)dd; (void)desc; return DDERR_ALREADYINITIALIZED; }
HRESULT STDMETHODCALLTYPE Surface::IsLost() { return DD_OK; }
HRESULT STDMETHODCALLTYPE Surface::Restore() { return DD_OK; }

HRESULT STDMETHODCALLTYPE Surface::GetDDInterface(LPVOID *dd)
{
    if (!dd) return DDERR_INVALIDPARAMS;
    m_dd->AddRef();
    *dd = m_dd->DD7();
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::PageLock(DWORD flags) { (void)flags; return DD_OK; }
HRESULT STDMETHODCALLTYPE Surface::PageUnlock(DWORD flags) { (void)flags; return DD_OK; }

HRESULT STDMETHODCALLTYPE Surface::SetSurfaceDesc(LPDDSURFACEDESC2 desc, DWORD flags)
{
    (void)desc; (void)flags;
    DDRAW_STUB();
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE Surface::SetPrivateData(REFGUID tag, LPVOID data, DWORD size, DWORD flags)
{
    (void)tag; (void)data; (void)size; (void)flags;
    DDRAW_STUB();
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE Surface::GetPrivateData(REFGUID tag, LPVOID data, LPDWORD size)
{
    (void)tag; (void)data; (void)size;
    return DDERR_NOTFOUND;
}

HRESULT STDMETHODCALLTYPE Surface::FreePrivateData(REFGUID tag) { (void)tag; return DDERR_NOTFOUND; }

HRESULT STDMETHODCALLTYPE Surface::GetUniquenessValue(LPDWORD value)
{
    if (!value) return DDERR_INVALIDPARAMS;
    *value = m_uniqueness;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::ChangeUniquenessValue() { ++m_uniqueness; return DD_OK; }

HRESULT STDMETHODCALLTYPE Surface::SetPriority(DWORD prio) { m_priority = prio; return DD_OK; }

HRESULT STDMETHODCALLTYPE Surface::GetPriority(LPDWORD prio)
{
    if (!prio) return DDERR_INVALIDPARAMS;
    *prio = m_priority;
    return DD_OK;
}

HRESULT STDMETHODCALLTYPE Surface::SetLOD(DWORD lod) { m_lod = lod; return DD_OK; }

HRESULT STDMETHODCALLTYPE Surface::GetLOD(LPDWORD lod)
{
    if (!lod) return DDERR_INVALIDPARAMS;
    *lod = m_lod;
    return DD_OK;
}

} // namespace ddraw
