#include "resources.h"
#include "device.h"

#include <stdlib.h>

namespace rometal {

// ---- private data -----------------------------------------------------------------

PrivateDataStore::~PrivateDataStore()
{
    while (m_head) {
        Entry *e = m_head;
        m_head = e->next;
        if (e->unknown && e->data) (*(IUnknown **)e->data)->Release();
        free(e->data);
        free(e);
    }
}

HRESULT PrivateDataStore::Set(REFGUID guid, const void *data, DWORD size, DWORD flags)
{
    Free(guid);
    bool unknown = (flags & D3DSPD_IUNKNOWN) != 0;
    if (unknown && size != sizeof(IUnknown *)) return D3DERR_INVALIDCALL;
    Entry *e = (Entry *)calloc(1, sizeof(Entry));
    e->guid = guid;
    e->size = size;
    e->unknown = unknown;
    if (size) {
        e->data = malloc(size);
        memcpy(e->data, data, size);
    }
    if (unknown && e->data) (*(IUnknown **)e->data)->AddRef();
    e->next = m_head;
    m_head = e;
    return D3D_OK;
}

HRESULT PrivateDataStore::Get(REFGUID guid, void *data, DWORD *size)
{
    if (!size) return D3DERR_INVALIDCALL;
    for (Entry *e = m_head; e; e = e->next) {
        if (!IsEqualGUID(e->guid, guid)) continue;
        if (!data) { *size = e->size; return D3D_OK; }
        if (*size < e->size) { *size = e->size; return D3DERR_MOREDATA; }
        memcpy(data, e->data, e->size);
        if (e->unknown) (*(IUnknown **)data)->AddRef();
        *size = e->size;
        return D3D_OK;
    }
    return D3DERR_NOTFOUND;
}

HRESULT PrivateDataStore::Free(REFGUID guid)
{
    for (Entry **pp = &m_head; *pp; pp = &(*pp)->next) {
        Entry *e = *pp;
        if (!IsEqualGUID(e->guid, guid)) continue;
        *pp = e->next;
        if (e->unknown && e->data) (*(IUnknown **)e->data)->Release();
        free(e->data);
        free(e);
        return D3D_OK;
    }
    return D3DERR_NOTFOUND;
}

// Shared IUnknown plumbing: a resource keeps its device alive while the
// client holds it.
#define ROMTL_DEVICE_CHILD_REFS(Class, DeviceExpr)                          \
    ULONG STDMETHODCALLTYPE Class::AddRef() {                               \
        ULONG r = AddRefPublic();                                           \
        if (r == 1) (DeviceExpr)->AddRef();                                 \
        return r;                                                           \
    }                                                                       \
    ULONG STDMETHODCALLTYPE Class::Release() {                              \
        Device *d = (DeviceExpr);                                           \
        ULONG r = ReleasePublic();                                          \
        if (r == 0) d->Release();                                           \
        return r;                                                           \
    }                                                                       \
    HRESULT STDMETHODCALLTYPE Class::GetDevice(IDirect3DDevice9 **device) { \
        if (!device) return D3DERR_INVALIDCALL;                             \
        *device = (DeviceExpr);                                             \
        (*device)->AddRef();                                                \
        return D3D_OK;                                                      \
    }

// ---- surfaces ---------------------------------------------------------------------

Surface::Surface(Device *device, TextureBase *container, IUnknown *containerIface, const D3DSURFACE_DESC &desc,
                 uint32_t gpuId, uint32_t face, uint32_t level, bool ownsGpu)
    : m_device(device), m_container(container), m_containerIface(containerIface), m_desc(desc),
      m_gpuId(gpuId), m_face(face), m_level(level), m_ownsGpu(ownsGpu)
{
    m_pitch = FormatPitch(desc.Format, desc.Width);
    m_rows = FormatRows(desc.Format, desc.Height);
}

Surface::~Surface()
{
    if (m_dc) ReleaseDC(m_dc);
    if (m_ownsGpu && m_gpuId) {
        romtl_cmd_id *c = m_device->Stream().Cmd<romtl_cmd_id>(ROMTL_OP_DESTROY_TEXTURE);
        c->id = m_gpuId;
        m_device->OnTextureDestroyed(m_gpuId);
        m_device->TextureIds().Free(m_gpuId);
    }
    if (m_data) VirtualFree(m_data, 0, MEM_RELEASE);
}

HRESULT STDMETHODCALLTYPE Surface::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DResource9) ||
        IsEqualGUID(riid, IID_IDirect3DSurface9)) {
        *out = static_cast<IDirect3DSurface9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Surface::AddRef()
{
    if (m_containerIface) return m_containerIface->AddRef();
    ULONG r = AddRefPublic();
    if (r == 1) m_device->AddRef();
    return r;
}

ULONG STDMETHODCALLTYPE Surface::Release()
{
    if (m_containerIface) return m_containerIface->Release();
    Device *d = m_device;
    ULONG r = ReleasePublic();
    if (r == 0) d->Release();
    return r;
}

void Surface::AddRefBound()
{
    if (m_container) m_container->AddRefPrivate();
    else AddRefPrivate();
}

void Surface::ReleaseBound()
{
    if (m_container) m_container->ReleasePrivate();
    else ReleasePrivate();
}

HRESULT STDMETHODCALLTYPE Surface::GetDevice(IDirect3DDevice9 **device)
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = m_device;
    m_device->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetContainer(REFIID riid, void **container)
{
    if (!container) return D3DERR_INVALIDCALL;
    if (m_containerIface) return m_containerIface->QueryInterface(riid, container);
    return m_device->QueryInterface(riid, container);
}

HRESULT STDMETHODCALLTYPE Surface::GetDesc(D3DSURFACE_DESC *desc)
{
    if (!desc) return D3DERR_INVALIDCALL;
    *desc = m_desc;
    return D3D_OK;
}

uint8_t *Surface::Data()
{
    if (!m_data) {
        size_t size = (size_t)m_pitch * m_rows;
        m_data = (uint8_t *)VirtualAlloc(nullptr, size ? size : 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
    return m_data;
}

static void ConvertFromBGRA8(D3DFORMAT fmt, const uint8_t *src, uint8_t *dst, uint32_t width)
{
    for (uint32_t x = 0; x < width; ++x) {
        uint32_t b = src[x * 4 + 0], g = src[x * 4 + 1], r = src[x * 4 + 2], a = src[x * 4 + 3];
        uint16_t p;
        switch ((DWORD)fmt) {
        case D3DFMT_R5G6B5: p = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); break;
        case D3DFMT_A1R5G5B5: p = (uint16_t)(((a >> 7) << 15) | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)); break;
        case D3DFMT_X1R5G5B5: p = (uint16_t)((1u << 15) | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)); break;
        default: p = (uint16_t)(((a >> 4) << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4)); break;
        }
        memcpy(dst + x * 2, &p, 2);
    }
}

bool Surface::Readback()
{
    if (!m_gpuId || IsDepth()) return false;
    uint8_t *data = Data();
    if (!data) return false;
    FormatInfo fi = GetFormatInfo(m_desc.Format);
    m_device->FlushAndWait();
    romtl_readback_params p;
    memset(&p, 0, sizeof(p));
    p.texture_id = m_gpuId;
    p.face = m_face;
    p.level = m_level;
    p.width = m_desc.Width;
    p.height = m_desc.Height;
    if (fi.bpp == 2 && !fi.block) {
        // Stored widened to BGRA8: read that, then narrow it.
        uint32_t widePitch = m_desc.Width * 4;
        uint8_t *tmp = (uint8_t *)malloc((size_t)widePitch * m_desc.Height);
        p.dst = GuestAddress(tmp);
        p.dst_pitch = widePitch;
        BridgeCall(ROMTL_CALL_READBACK, &p);
        if (p.status == ROMTL_OK)
            for (UINT y = 0; y < m_desc.Height; ++y)
                ConvertFromBGRA8(m_desc.Format, tmp + (size_t)y * widePitch, data + (size_t)y * m_pitch, m_desc.Width);
        free(tmp);
    } else {
        p.dst = GuestAddress(data);
        p.dst_pitch = m_pitch;
        BridgeCall(ROMTL_CALL_READBACK, &p);
    }
    if (p.status != ROMTL_OK) {
        RLOG_WARN_ONCE("readback of texture %u failed (%u)", m_gpuId, p.status);
        return false;
    }
    m_systemStale = false;
    return true;
}

void Surface::Upload(const RECT *rect)
{
    if (!m_gpuId || IsDepth()) return;
    uint8_t *data = Data();
    FormatInfo fi = GetFormatInfo(m_desc.Format);
    RECT r = rect ? *rect : RECT{ 0, 0, (LONG)m_desc.Width, (LONG)m_desc.Height };
    if (r.left < 0) r.left = 0;
    if (r.top < 0) r.top = 0;
    if (r.right > (LONG)m_desc.Width) r.right = m_desc.Width;
    if (r.bottom > (LONG)m_desc.Height) r.bottom = m_desc.Height;
    if (r.right <= r.left || r.bottom <= r.top) return;
    if (fi.block) {
        r.left &= ~3; r.top &= ~3;
        r.right = (r.right + 3) & ~3; r.bottom = (r.bottom + 3) & ~3;
        if (r.right > (LONG)((m_desc.Width + 3) & ~3u)) r.right = (m_desc.Width + 3) & ~3u;
        if (r.bottom > (LONG)((m_desc.Height + 3) & ~3u)) r.bottom = (m_desc.Height + 3) & ~3u;
    }
    uint32_t w = r.right - r.left, h = r.bottom - r.top;
    uint32_t rowBytes = fi.block ? ((w + 3) / 4) * fi.bpp : w * fi.bpp;
    uint32_t rows = fi.block ? (h + 3) / 4 : h;
    uint32_t firstRow = fi.block ? r.top / 4 : r.top;
    uint32_t colOffset = fi.block ? (r.left / 4) * fi.bpp : r.left * fi.bpp;

    romtl_cmd_upload_texture *c = m_device->Stream().Cmd<romtl_cmd_upload_texture>(ROMTL_OP_UPLOAD_TEXTURE, rowBytes * rows);
    c->id = m_gpuId;
    c->face = m_face;
    c->level = m_level;
    c->x = r.left;
    c->y = r.top;
    c->width = fi.block ? (uint32_t)(r.right > (LONG)m_desc.Width ? m_desc.Width - r.left : w) : w;
    c->height = fi.block ? (uint32_t)(r.bottom > (LONG)m_desc.Height ? m_desc.Height - r.top : h) : h;
    c->pitch = rowBytes;
    c->rows = rows;
    uint8_t *dst = reinterpret_cast<uint8_t *>(c + 1);
    for (uint32_t y = 0; y < rows; ++y)
        memcpy(dst + (size_t)y * rowBytes, data + (size_t)(firstRow + y) * m_pitch + colOffset, rowBytes);
    if (m_container) m_container->OnLevelUploaded(m_level);
}

HRESULT STDMETHODCALLTYPE Surface::LockRect(D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags)
{
    if (!locked) return D3DERR_INVALIDCALL;
    Device::ScopedLock lock(m_device);
    if (m_locked) return D3DERR_INVALIDCALL;
    // A render target's contents live on the GPU: every lock that wants
    // them reads them back, since any draw since the last lock changed them.
    if (m_gpuId && !(flags & D3DLOCK_DISCARD) && (m_systemStale || IsRenderTarget())) {
        if (!Readback()) Data();
    }
    uint8_t *data = Data();
    if (!data) return D3DERR_OUTOFVIDEOMEMORY;
    FormatInfo fi = GetFormatInfo(m_desc.Format);
    RECT r = rect ? *rect : RECT{ 0, 0, (LONG)m_desc.Width, (LONG)m_desc.Height };
    uint32_t offset;
    if (fi.block) offset = (r.top / 4) * m_pitch + (r.left / 4) * fi.bpp;
    else offset = r.top * m_pitch + r.left * (fi.bpp ? fi.bpp : 4);
    locked->pBits = data + offset;
    locked->Pitch = (INT)m_pitch;
    m_locked = true;
    m_lockReadOnly = (flags & D3DLOCK_READONLY) != 0;
    m_lockRect = (flags & D3DLOCK_DISCARD) ? RECT{ 0, 0, (LONG)m_desc.Width, (LONG)m_desc.Height } : r;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Surface::UnlockRect()
{
    Device::ScopedLock lock(m_device);
    if (!m_locked) return D3DERR_INVALIDCALL;
    m_locked = false;
    if (!m_lockReadOnly && m_desc.Pool != D3DPOOL_SYSTEMMEM && m_desc.Pool != D3DPOOL_SCRATCH)
        Upload(&m_lockRect);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Surface::GetDC(HDC *dc)
{
    if (!dc) return D3DERR_INVALIDCALL;
    if (m_dc || m_locked) return D3DERR_INVALIDCALL;
    WORD bits;
    switch ((DWORD)m_desc.Format) {
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: bits = 32; break;
    case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: bits = 16; break;
    default: return D3DERR_INVALIDCALL;
    }
    D3DLOCKED_RECT lr;
    if (FAILED(LockRect(&lr, nullptr, 0))) return D3DERR_INVALIDCALL;

    // A DIB section the size of the surface, holding a copy of it: GDI draws
    // into that, and ReleaseDC copies the result back and uploads it.
    struct { BITMAPINFOHEADER h; DWORD masks[3]; } bi;
    memset(&bi, 0, sizeof(bi));
    bi.h.biSize = sizeof(bi.h);
    bi.h.biWidth = m_desc.Width;
    bi.h.biHeight = -(LONG)m_desc.Height;
    bi.h.biPlanes = 1;
    bi.h.biBitCount = bits;
    if (m_desc.Format == D3DFMT_R5G6B5) {
        bi.h.biCompression = BI_BITFIELDS;
        bi.masks[0] = 0xf800; bi.masks[1] = 0x07e0; bi.masks[2] = 0x001f;
    } else {
        bi.h.biCompression = BI_RGB;
    }
    m_dc = CreateCompatibleDC(nullptr);
    m_dib = CreateDIBSection(m_dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &m_dibBits, nullptr, 0);
    if (!m_dc || !m_dib) {
        if (m_dib) DeleteObject(m_dib);
        if (m_dc) DeleteDC(m_dc);
        m_dc = nullptr; m_dib = nullptr;
        UnlockRect();
        return D3DERR_INVALIDCALL;
    }
    m_oldBitmap = (HBITMAP)SelectObject(m_dc, m_dib);
    uint32_t dibPitch = ((m_desc.Width * bits / 8) + 3) & ~3u;
    uint32_t row = m_desc.Width * bits / 8;
    for (UINT y = 0; y < m_desc.Height; ++y)
        memcpy((uint8_t *)m_dibBits + (size_t)y * dibPitch, (uint8_t *)lr.pBits + (size_t)y * lr.Pitch, row);
    *dc = m_dc;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Surface::ReleaseDC(HDC dc)
{
    if (!m_dc || dc != m_dc) return D3DERR_INVALIDCALL;
    GdiFlush();
    WORD bits = (m_desc.Format == D3DFMT_A8R8G8B8 || m_desc.Format == D3DFMT_X8R8G8B8) ? 32 : 16;
    uint32_t dibPitch = ((m_desc.Width * bits / 8) + 3) & ~3u;
    uint32_t row = m_desc.Width * bits / 8;
    for (UINT y = 0; y < m_desc.Height; ++y)
        memcpy(m_data + (size_t)y * m_pitch, (uint8_t *)m_dibBits + (size_t)y * dibPitch, row);
    SelectObject(m_dc, m_oldBitmap);
    DeleteObject(m_dib);
    DeleteDC(m_dc);
    m_dc = nullptr; m_dib = nullptr; m_dibBits = nullptr;
    return UnlockRect();
}

// ---- textures ----------------------------------------------------------------------

TextureBase *GetTextureBase(IDirect3DBaseTexture9 *tex)
{
    if (!tex) return nullptr;
    switch (tex->GetType()) {
    case D3DRTYPE_TEXTURE: return static_cast<Texture *>(static_cast<IDirect3DTexture9 *>(tex));
    case D3DRTYPE_CUBETEXTURE: return static_cast<CubeTexture *>(static_cast<IDirect3DCubeTexture9 *>(tex));
    default: return nullptr;
    }
}

static UINT MaxLevels(UINT w, UINT h)
{
    UINT levels = 1;
    while (w > 1 || h > 1) { w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; ++levels; }
    return levels;
}

TextureBase::TextureBase(Device *device, D3DRESOURCETYPE type, UINT width, UINT height, UINT levels,
                         DWORD usage, D3DFORMAT format, D3DPOOL pool, UINT faces)
    : m_device(device), m_type(type), m_width(width), m_height(height), m_faces(faces),
      m_usage(usage), m_format(format), m_pool(pool)
{
    UINT maxLevels = MaxLevels(width, height);
    m_levels = (levels == 0 || levels > maxLevels) ? maxLevels : levels;
    if (usage & D3DUSAGE_AUTOGENMIPMAP) m_levels = maxLevels;
}

bool TextureBase::Create(IUnknown *iface)
{
    FormatInfo fi = GetFormatInfo(m_format);
    bool gpu = m_pool != D3DPOOL_SYSTEMMEM && m_pool != D3DPOOL_SCRATCH;
    if (gpu) {
        m_gpuId = m_device->TextureIds().Alloc();
        romtl_cmd_create_texture *c = m_device->Stream().Cmd<romtl_cmd_create_texture>(ROMTL_OP_CREATE_TEXTURE);
        c->id = m_gpuId;
        c->format = fi.romtl;
        c->width = m_width;
        c->height = m_height;
        c->levels = m_levels;
        c->flags = (m_usage & D3DUSAGE_RENDERTARGET ? ROMTL_TEX_RENDER_TARGET : 0) |
                   (m_usage & D3DUSAGE_DEPTHSTENCIL ? ROMTL_TEX_DEPTH_STENCIL : 0) |
                   (m_type == D3DRTYPE_CUBETEXTURE ? ROMTL_TEX_CUBE : m_device->DisplayScaledFlag(m_width, m_height, m_usage));
    }
    m_surfaces = (Surface **)calloc(m_faces * m_levels, sizeof(Surface *));
    for (UINT f = 0; f < m_faces; ++f) {
        for (UINT l = 0; l < m_levels; ++l) {
            D3DSURFACE_DESC d;
            d.Format = m_format;
            d.Type = D3DRTYPE_SURFACE;
            d.Usage = m_usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_DYNAMIC);
            d.Pool = m_pool;
            d.MultiSampleType = D3DMULTISAMPLE_NONE;
            d.MultiSampleQuality = 0;
            d.Width = m_width >> l ? m_width >> l : 1;
            d.Height = m_height >> l ? m_height >> l : 1;
            m_surfaces[f * m_levels + l] = new Surface(m_device, this, iface, d, m_gpuId, f, l, false);
        }
    }
    return true;
}

TextureBase::~TextureBase()
{
    if (m_surfaces) {
        for (UINT i = 0; i < m_faces * m_levels; ++i) delete m_surfaces[i];
        free(m_surfaces);
    }
    if (m_gpuId) {
        romtl_cmd_id *c = m_device->Stream().Cmd<romtl_cmd_id>(ROMTL_OP_DESTROY_TEXTURE);
        c->id = m_gpuId;
        m_device->OnTextureDestroyed(m_gpuId);
        m_device->TextureIds().Free(m_gpuId);
    }
}

void TextureBase::OnPublicZero() {}

Surface *TextureBase::GetSurface(UINT face, UINT level) const
{
    if (face >= m_faces || level >= m_levels) return nullptr;
    return m_surfaces[face * m_levels + level];
}

void TextureBase::OnLevelUploaded(UINT level)
{
    if (level == 0 && AutoGenMips() && m_gpuId) {
        romtl_cmd_id *c = m_device->Stream().Cmd<romtl_cmd_id>(ROMTL_OP_GENERATE_MIPS);
        c->id = m_gpuId;
    }
}

// Texture ------------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Texture::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DResource9) ||
        IsEqualGUID(riid, IID_IDirect3DBaseTexture9) || IsEqualGUID(riid, IID_IDirect3DTexture9)) {
        *out = static_cast<IDirect3DTexture9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ROMTL_DEVICE_CHILD_REFS(Texture, m_device)

void STDMETHODCALLTYPE Texture::GenerateMipSubLevels()
{
    if (!AutoGenMips() || !m_gpuId) return;
    Device::ScopedLock lock(m_device);
    romtl_cmd_id *c = m_device->Stream().Cmd<romtl_cmd_id>(ROMTL_OP_GENERATE_MIPS);
    c->id = m_gpuId;
}

HRESULT STDMETHODCALLTYPE Texture::GetLevelDesc(UINT level, D3DSURFACE_DESC *desc)
{
    Surface *s = GetSurface(0, level);
    if (!s || !desc) return D3DERR_INVALIDCALL;
    return s->GetDesc(desc);
}

HRESULT STDMETHODCALLTYPE Texture::GetSurfaceLevel(UINT level, IDirect3DSurface9 **surface)
{
    Surface *s = GetSurface(0, level);
    if (!s || !surface) return D3DERR_INVALIDCALL;
    *surface = s;
    s->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Texture::LockRect(UINT level, D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags)
{
    Surface *s = GetSurface(0, level);
    return s ? s->LockRect(locked, rect, flags) : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Texture::UnlockRect(UINT level)
{
    Surface *s = GetSurface(0, level);
    return s ? s->UnlockRect() : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Texture::AddDirtyRect(const RECT *rect)
{
    (void)rect; // UpdateTexture uploads whole levels
    return D3D_OK;
}

// CubeTexture ---------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE CubeTexture::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DResource9) ||
        IsEqualGUID(riid, IID_IDirect3DBaseTexture9) || IsEqualGUID(riid, IID_IDirect3DCubeTexture9)) {
        *out = static_cast<IDirect3DCubeTexture9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ROMTL_DEVICE_CHILD_REFS(CubeTexture, m_device)

void STDMETHODCALLTYPE CubeTexture::GenerateMipSubLevels()
{
    if (!AutoGenMips() || !m_gpuId) return;
    Device::ScopedLock lock(m_device);
    romtl_cmd_id *c = m_device->Stream().Cmd<romtl_cmd_id>(ROMTL_OP_GENERATE_MIPS);
    c->id = m_gpuId;
}

HRESULT STDMETHODCALLTYPE CubeTexture::GetLevelDesc(UINT level, D3DSURFACE_DESC *desc)
{
    Surface *s = GetSurface(0, level);
    if (!s || !desc) return D3DERR_INVALIDCALL;
    return s->GetDesc(desc);
}

HRESULT STDMETHODCALLTYPE CubeTexture::GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level, IDirect3DSurface9 **surface)
{
    Surface *s = GetSurface(face, level);
    if (!s || !surface) return D3DERR_INVALIDCALL;
    *surface = s;
    s->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE CubeTexture::LockRect(D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags)
{
    Surface *s = GetSurface(face, level);
    return s ? s->LockRect(locked, rect, flags) : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE CubeTexture::UnlockRect(D3DCUBEMAP_FACES face, UINT level)
{
    Surface *s = GetSurface(face, level);
    return s ? s->UnlockRect() : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE CubeTexture::AddDirtyRect(D3DCUBEMAP_FACES face, const RECT *rect)
{
    (void)face; (void)rect;
    return D3D_OK;
}

// ---- buffers ----------------------------------------------------------------------

BufferCore::BufferCore(Device *device, UINT size, DWORD usage, D3DPOOL pool)
    : m_device(device), m_size(size), m_usage(usage), m_pool(pool) {}

bool BufferCore::Create()
{
    m_data = (uint8_t *)VirtualAlloc(nullptr, m_size ? m_size : 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!m_data) return false;
    if (m_pool != D3DPOOL_SYSTEMMEM && m_pool != D3DPOOL_SCRATCH) {
        m_gpuId = m_device->BufferIds().Alloc();
        romtl_cmd_create_buffer *c = m_device->Stream().Cmd<romtl_cmd_create_buffer>(ROMTL_OP_CREATE_BUFFER);
        c->id = m_gpuId;
        c->size = m_size;
    }
    return true;
}

BufferCore::~BufferCore()
{
    if (m_gpuId) {
        romtl_cmd_id *c = m_device->Stream().Cmd<romtl_cmd_id>(ROMTL_OP_DESTROY_BUFFER);
        c->id = m_gpuId;
        m_device->OnBufferDestroyed(m_gpuId);
        m_device->BufferIds().Free(m_gpuId);
    }
    if (m_data) VirtualFree(m_data, 0, MEM_RELEASE);
}

HRESULT BufferCore::Lock(UINT offset, UINT size, void **data, DWORD flags)
{
    if (!data) return D3DERR_INVALIDCALL;
    if (offset > m_size) return D3DERR_INVALIDCALL;
    if (size == 0 || offset + size > m_size) size = m_size - offset;
    *data = m_data + offset;
    m_lockCount++;
    if (flags & D3DLOCK_READONLY) return D3D_OK;

    Device::ScopedLock lock(m_device);
    if (flags & D3DLOCK_DISCARD) {
        // Whatever was pending was never drawn, and the client has just said
        // the old contents do not matter.
        m_dirtyBegin = offset;
        m_dirtyEnd = offset + size;
        m_pendingFlags = ROMTL_UPLOAD_DISCARD;
        m_pendingAnyPlain = false;
        return D3D_OK;
    }
    if (!HasPending()) {
        m_dirtyBegin = offset;
        m_dirtyEnd = offset + size;
        m_pendingFlags = (flags & D3DLOCK_NOOVERWRITE) ? ROMTL_UPLOAD_NOOVERWRITE : 0;
        m_pendingAnyPlain = !(flags & D3DLOCK_NOOVERWRITE);
    } else {
        if (offset < m_dirtyBegin) m_dirtyBegin = offset;
        if (offset + size > m_dirtyEnd) m_dirtyEnd = offset + size;
        if (!(flags & D3DLOCK_NOOVERWRITE)) m_pendingAnyPlain = true;
    }
    return D3D_OK;
}

HRESULT BufferCore::Unlock()
{
    if (m_lockCount > 0) m_lockCount--;
    return D3D_OK;
}

void BufferCore::Flush()
{
    if (!HasPending() || !m_gpuId) return;
    uint32_t size = m_dirtyEnd - m_dirtyBegin;
    romtl_cmd_upload_buffer *c = m_device->Stream().Cmd<romtl_cmd_upload_buffer>(ROMTL_OP_UPLOAD_BUFFER, size);
    c->id = m_gpuId;
    c->offset = m_dirtyBegin;
    c->size = size;
    if (m_pendingFlags & ROMTL_UPLOAD_DISCARD) c->flags = ROMTL_UPLOAD_DISCARD;
    else if (!m_pendingAnyPlain) c->flags = ROMTL_UPLOAD_NOOVERWRITE;
    else c->flags = 0;
    memcpy(c + 1, m_data + m_dirtyBegin, size);
    m_dirtyBegin = m_dirtyEnd = 0;
    m_pendingFlags = 0;
    m_pendingAnyPlain = false;
}

HRESULT STDMETHODCALLTYPE VertexBuffer::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DResource9) ||
        IsEqualGUID(riid, IID_IDirect3DVertexBuffer9)) {
        *out = static_cast<IDirect3DVertexBuffer9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ROMTL_DEVICE_CHILD_REFS(VertexBuffer, m_core.m_device)

void VertexBuffer::OnPublicZero() {}

HRESULT STDMETHODCALLTYPE VertexBuffer::GetDesc(D3DVERTEXBUFFER_DESC *desc)
{
    if (!desc) return D3DERR_INVALIDCALL;
    desc->Format = D3DFMT_VERTEXDATA;
    desc->Type = D3DRTYPE_VERTEXBUFFER;
    desc->Usage = m_core.m_usage;
    desc->Pool = m_core.m_pool;
    desc->Size = m_core.m_size;
    desc->FVF = m_fvf;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE IndexBuffer::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DResource9) ||
        IsEqualGUID(riid, IID_IDirect3DIndexBuffer9)) {
        *out = static_cast<IDirect3DIndexBuffer9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ROMTL_DEVICE_CHILD_REFS(IndexBuffer, m_core.m_device)

void IndexBuffer::OnPublicZero() {}

HRESULT STDMETHODCALLTYPE IndexBuffer::GetDesc(D3DINDEXBUFFER_DESC *desc)
{
    if (!desc) return D3DERR_INVALIDCALL;
    desc->Format = m_format;
    desc->Type = D3DRTYPE_INDEXBUFFER;
    desc->Usage = m_core.m_usage;
    desc->Pool = m_core.m_pool;
    desc->Size = m_core.m_size;
    return D3D_OK;
}

// ---- vertex layouts -------------------------------------------------------------------

static void ClearLayout(VertexLayout *l)
{
    memset(l, 0, sizeof(*l));
    l->positionType = ROMTL_DECL_NONE;
    l->normalType = l->diffuseType = l->specularType = l->psizeType = ROMTL_DECL_NONE;
    for (int i = 0; i < 8; ++i) l->texType[i] = ROMTL_DECL_NONE;
}

UINT FVFStride(DWORD fvf)
{
    VertexLayout l;
    LayoutFromFVF(fvf, &l);
    return l.stride;
}

bool LayoutFromFVF(DWORD fvf, VertexLayout *l)
{
    ClearLayout(l);
    uint32_t off = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
    case D3DFVF_XYZ: l->positionType = ROMTL_DECL_FLOAT3; l->positionOffset = 0; off = 12; break;
    case D3DFVF_XYZRHW: l->positionType = ROMTL_DECL_FLOAT4; l->positionOffset = 0; off = 16; l->rhw = true; break;
    case D3DFVF_XYZW: l->positionType = ROMTL_DECL_FLOAT4; l->positionOffset = 0; off = 16; break;
    case D3DFVF_XYZB1: case D3DFVF_XYZB2: case D3DFVF_XYZB3: case D3DFVF_XYZB4: case D3DFVF_XYZB5: {
        // Blend weights are skipped: vertex blending is not supported.
        UINT betas = ((fvf & D3DFVF_POSITION_MASK) - D3DFVF_XYZB1) / 2 + 1;
        l->positionType = ROMTL_DECL_FLOAT3;
        off = 12 + betas * 4;
        RLOG_WARN_ONCE("vertex blending (FVF %#lx) is not supported; blend weights are ignored", fvf);
        break;
    }
    default: break;
    }
    if (fvf & D3DFVF_NORMAL) { l->normalType = ROMTL_DECL_FLOAT3; l->normalOffset = off; off += 12; }
    if (fvf & D3DFVF_PSIZE) { l->psizeType = ROMTL_DECL_FLOAT1; l->psizeOffset = off; off += 4; }
    if (fvf & D3DFVF_DIFFUSE) { l->diffuseType = ROMTL_DECL_D3DCOLOR; l->diffuseOffset = off; off += 4; }
    if (fvf & D3DFVF_SPECULAR) { l->specularType = ROMTL_DECL_D3DCOLOR; l->specularOffset = off; off += 4; }
    UINT count = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    if (count > 8) count = 8;
    for (UINT i = 0; i < count; ++i) {
        UINT fmt = (fvf >> (16 + i * 2)) & 3;
        UINT comps = fmt == D3DFVF_TEXTUREFORMAT1 ? 1 : fmt == D3DFVF_TEXTUREFORMAT3 ? 3 : fmt == D3DFVF_TEXTUREFORMAT4 ? 4 : 2;
        l->texType[i] = ROMTL_DECL_FLOAT1 + (comps - 1);
        l->texOffset[i] = off;
        l->texComponents[i] = comps;
        off += comps * 4;
    }
    l->stride = off;
    return true;
}

static UINT DeclTypeComponents(BYTE type)
{
    switch (type) {
    case D3DDECLTYPE_FLOAT1: return 1;
    case D3DDECLTYPE_FLOAT2: case D3DDECLTYPE_SHORT2: case D3DDECLTYPE_SHORT2N:
    case D3DDECLTYPE_USHORT2N: case D3DDECLTYPE_FLOAT16_2: return 2;
    case D3DDECLTYPE_FLOAT3: return 3;
    default: return 4;
    }
}

static bool SupportedDeclType(BYTE type)
{
    return type <= D3DDECLTYPE_USHORT4N || type == D3DDECLTYPE_FLOAT16_2 || type == D3DDECLTYPE_FLOAT16_4;
}

VertexDeclaration::VertexDeclaration(Device *d, const D3DVERTEXELEMENT9 *elements, DWORD fvf)
    : m_device(d), m_count(0), m_fvf(fvf)
{
    ClearLayout(&m_layout);
    while (m_count < MAXD3DDECLLENGTH && elements[m_count].Stream != 0xff) {
        m_elements[m_count] = elements[m_count];
        ++m_count;
    }
    m_elements[m_count] = D3DVERTEXELEMENT9 D3DDECL_END();

    uint32_t end = 0;
    for (UINT i = 0; i < m_count; ++i) {
        const D3DVERTEXELEMENT9 &e = m_elements[i];
        if (e.Stream != 0) { m_layout.otherStreams = true; continue; }
        if (!SupportedDeclType(e.Type)) {
            RLOG_WARN_ONCE("vertex element type %u is not supported", e.Type);
            continue;
        }
        uint32_t type = e.Type, off = e.Offset;
        switch (e.Usage) {
        case D3DDECLUSAGE_POSITION:
            if (e.UsageIndex == 0) { m_layout.positionType = type; m_layout.positionOffset = off; }
            break;
        case D3DDECLUSAGE_POSITIONT:
            m_layout.positionType = type; m_layout.positionOffset = off; m_layout.rhw = true;
            break;
        case D3DDECLUSAGE_NORMAL:
            if (e.UsageIndex == 0) { m_layout.normalType = type; m_layout.normalOffset = off; }
            break;
        case D3DDECLUSAGE_PSIZE:
            m_layout.psizeType = type; m_layout.psizeOffset = off;
            break;
        case D3DDECLUSAGE_COLOR:
            if (e.UsageIndex == 0) { m_layout.diffuseType = type; m_layout.diffuseOffset = off; }
            else if (e.UsageIndex == 1) { m_layout.specularType = type; m_layout.specularOffset = off; }
            break;
        case D3DDECLUSAGE_TEXCOORD:
            if (e.UsageIndex < 8) {
                m_layout.texType[e.UsageIndex] = type;
                m_layout.texOffset[e.UsageIndex] = off;
                m_layout.texComponents[e.UsageIndex] = DeclTypeComponents(e.Type);
            }
            break;
        default:
            break;
        }
        uint32_t size = e.Type == D3DDECLTYPE_D3DCOLOR || e.Type == D3DDECLTYPE_UBYTE4 || e.Type == D3DDECLTYPE_UBYTE4N ||
                        e.Type == D3DDECLTYPE_SHORT2 || e.Type == D3DDECLTYPE_SHORT2N || e.Type == D3DDECLTYPE_USHORT2N ||
                        e.Type == D3DDECLTYPE_FLOAT16_2 ? 4
                      : (e.Type == D3DDECLTYPE_SHORT4 || e.Type == D3DDECLTYPE_SHORT4N || e.Type == D3DDECLTYPE_USHORT4N ||
                         e.Type == D3DDECLTYPE_FLOAT16_4) ? 8
                      : DeclTypeComponents(e.Type) * 4;
        if (off + size > end) end = off + size;
    }
    m_layout.stride = end;
    if (m_layout.otherStreams) RLOG_WARN_ONCE("vertex declarations with more than one stream are not supported");
}

HRESULT STDMETHODCALLTYPE VertexDeclaration::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DVertexDeclaration9)) {
        *out = static_cast<IDirect3DVertexDeclaration9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ROMTL_DEVICE_CHILD_REFS(VertexDeclaration, m_device)

HRESULT STDMETHODCALLTYPE VertexDeclaration::GetDeclaration(D3DVERTEXELEMENT9 *elements, UINT *count)
{
    if (!count) return D3DERR_INVALIDCALL;
    if (elements) memcpy(elements, m_elements, (m_count + 1) * sizeof(D3DVERTEXELEMENT9));
    *count = m_count + 1;
    return D3D_OK;
}

// ---- shaders ------------------------------------------------------------------------

UINT ShaderByteSize(const DWORD *code)
{
    if (!code) return 0;
    const DWORD *p = code + 1; // version token
    while (*p != 0x0000FFFF) {
        DWORD token = *p;
        if ((token & 0xFFFF) == 0xFFFE) p += (token >> 16) + 1; // comment
        else ++p;
        if (p - code > (1 << 20)) break; // give up on a runaway shader
    }
    return (UINT)((p - code + 1) * sizeof(DWORD));
}

#define ROMTL_SHADER_IMPL(Class, Iface)                                                        \
    Class::Class(Device *d, const DWORD *code) : m_device(d) {                                 \
        m_size = ShaderByteSize(code);                                                         \
        m_code = (DWORD *)malloc(m_size ? m_size : 4);                                         \
        if (m_size) memcpy(m_code, code, m_size);                                              \
    }                                                                                          \
    HRESULT STDMETHODCALLTYPE Class::QueryInterface(REFIID riid, void **out) {                 \
        if (!out) return E_POINTER;                                                            \
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_##Iface)) {               \
            *out = static_cast<Iface *>(this); AddRef(); return S_OK;                          \
        }                                                                                      \
        *out = nullptr; return E_NOINTERFACE;                                                  \
    }                                                                                          \
    ROMTL_DEVICE_CHILD_REFS(Class, m_device)                                                   \
    HRESULT STDMETHODCALLTYPE Class::GetFunction(void *data, UINT *size) {                     \
        if (!size) return D3DERR_INVALIDCALL;                                                  \
        if (data) { if (*size < m_size) return D3DERR_INVALIDCALL; memcpy(data, m_code, m_size); } \
        *size = m_size;                                                                        \
        return D3D_OK;                                                                         \
    }

ROMTL_SHADER_IMPL(VertexShader, IDirect3DVertexShader9)
ROMTL_SHADER_IMPL(PixelShader, IDirect3DPixelShader9)

// ---- queries ------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Query::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DQuery9)) {
        *out = static_cast<IDirect3DQuery9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ROMTL_DEVICE_CHILD_REFS(Query, m_device)

DWORD STDMETHODCALLTYPE Query::GetDataSize()
{
    switch (m_type) {
    case D3DQUERYTYPE_EVENT: return sizeof(BOOL);
    case D3DQUERYTYPE_OCCLUSION: return sizeof(DWORD);
    default: return 0;
    }
}

HRESULT STDMETHODCALLTYPE Query::Issue(DWORD flags)
{
    if (flags & D3DISSUE_END) m_issued = true;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Query::GetData(void *data, DWORD size, DWORD flags)
{
    // Events are answered as soon as asked: with D3DGETDATA_FLUSH the stream
    // is submitted, and frame pacing is rometal.so's business, not the
    // client's spin loop's.
    if (!m_issued) return S_FALSE;
    if (flags & D3DGETDATA_FLUSH) {
        Device::ScopedLock lock(m_device);
        m_device->Stream().Submit(ROMTL_SUBMIT_COMMIT);
    }
    if (data && size) {
        if (m_type == D3DQUERYTYPE_EVENT && size >= sizeof(BOOL)) *(BOOL *)data = TRUE;
        else if (m_type == D3DQUERYTYPE_OCCLUSION && size >= sizeof(DWORD)) *(DWORD *)data = 1;
    }
    return S_OK;
}

} // namespace rometal
