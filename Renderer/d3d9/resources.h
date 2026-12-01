// Direct3D 9 resources: what the client creates through the device.
//
// Every one of them keeps a system-memory copy of its contents — the client
// locks and writes that, and Unlock (or the next draw, for buffers) records
// an upload of what changed into the command stream. Nothing ever maps GPU
// memory into the 32-bit guest: it could not reach most of it anyway.
#pragma once

#include "common.h"

namespace rometal {

class Device;
class TextureBase;

// GUID-keyed blobs for Set/Get/FreePrivateData.
class PrivateDataStore {
public:
    ~PrivateDataStore();
    HRESULT Set(REFGUID guid, const void *data, DWORD size, DWORD flags);
    HRESULT Get(REFGUID guid, void *data, DWORD *size);
    HRESULT Free(REFGUID guid);
private:
    struct Entry { GUID guid; void *data; DWORD size; bool unknown; Entry *next; };
    Entry *m_head = nullptr;
};

// Implements IUnknown and the IDirect3DResource9 basics for a COM interface
// T on top of RefCounted. Holding a client reference to any resource keeps
// the device alive, as in D3D9.
#define ROMTL_RESOURCE_BASICS                                                          \
    PrivateDataStore m_privateData;                                                    \
    DWORD m_priority = 0;                                                              \
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, const void *d, DWORD s, DWORD f) override { return m_privateData.Set(g, d, s, f); } \
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, void *d, DWORD *s) override { return m_privateData.Get(g, d, s); } \
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID g) override { return m_privateData.Free(g); } \
    DWORD STDMETHODCALLTYPE SetPriority(DWORD p) override { DWORD o = m_priority; m_priority = p; return o; } \
    DWORD STDMETHODCALLTYPE GetPriority() override { return m_priority; }               \
    void STDMETHODCALLTYPE PreLoad() override {}

// ---- surfaces ---------------------------------------------------------------------

class Surface final : public IDirect3DSurface9, public RefCounted {
public:
    // A standalone surface (render target, depth buffer, offscreen plain,
    // backbuffer) owns its GPU texture; a texture level shares its
    // container's and is reference counted through it.
    Surface(Device *device, TextureBase *container, IUnknown *containerIface, const D3DSURFACE_DESC &desc,
            uint32_t gpuId, uint32_t face, uint32_t level, bool ownsGpu);
    ~Surface() override;

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    // IDirect3DResource9
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    ROMTL_RESOURCE_BASICS
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_SURFACE; }
    // IDirect3DSurface9
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID riid, void **container) override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC *desc) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect() override;
    HRESULT STDMETHODCALLTYPE GetDC(HDC *dc) override;
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC dc) override;

    // Private references go to the container when there is one.
    void AddRefBound();
    void ReleaseBound();

    const D3DSURFACE_DESC &Desc() const { return m_desc; }
    uint32_t GpuId() const { return m_gpuId; }
    uint32_t Face() const { return m_face; }
    uint32_t Level() const { return m_level; }
    bool HasGpu() const { return m_gpuId != 0; }
    bool IsRenderTarget() const { return (m_desc.Usage & D3DUSAGE_RENDERTARGET) != 0; }
    bool IsDepth() const { return (m_desc.Usage & D3DUSAGE_DEPTHSTENCIL) != 0; }

    // System-memory copy, allocated on first use.
    uint8_t *Data();
    uint32_t Pitch() const { return m_pitch; }
    // Records an upload of rect (the whole surface when null) from Data().
    void Upload(const RECT *rect);
    // Reads the GPU contents back into Data().
    bool Readback();
    // Marks the system copy as stale: the GPU has newer contents.
    void InvalidateSystemCopy() { m_systemStale = true; }
    // Whether the system copy is behind the GPU: always for a render target,
    // whose draws never reach it, and for anything copied into on the GPU.
    bool SystemStale() const { return m_gpuId && (m_systemStale || IsRenderTarget()); }

private:
    Device *m_device;
    TextureBase *m_container;
    IUnknown *m_containerIface;
    D3DSURFACE_DESC m_desc;
    uint32_t m_gpuId, m_face, m_level;
    bool m_ownsGpu;

    uint8_t *m_data = nullptr;
    uint32_t m_pitch = 0, m_rows = 0;
    bool m_locked = false;
    bool m_systemStale = false; // render targets: the GPU copy is newer
    bool m_lockReadOnly = false;
    RECT m_lockRect = {};

    HDC m_dc = nullptr;
    HBITMAP m_dib = nullptr, m_oldBitmap = nullptr;
    void *m_dibBits = nullptr;
};

// ---- textures ----------------------------------------------------------------------

// What 2D and cube textures share. Their COM interfaces differ, so each
// derives from its own interface first (for pointer identity) and from this
// second.
class TextureBase : public RefCounted {
public:
    TextureBase(Device *device, D3DRESOURCETYPE type, UINT width, UINT height, UINT levels,
                DWORD usage, D3DFORMAT format, D3DPOOL pool, UINT faces);
    ~TextureBase() override;

    bool Create(IUnknown *iface);
    uint32_t GpuId() const { return m_gpuId; }
    D3DRESOURCETYPE ResType() const { return m_type; }
    Surface *GetSurface(UINT face, UINT level) const;
    UINT Levels() const { return m_levels; }
    DWORD Usage() const { return m_usage; }
    D3DFORMAT Format() const { return m_format; }
    D3DPOOL Pool() const { return m_pool; }
    bool AutoGenMips() const { return (m_usage & D3DUSAGE_AUTOGENMIPMAP) != 0; }
    void OnLevelUploaded(UINT level);

    Device *m_device;
    DWORD m_lod = 0;
    D3DTEXTUREFILTERTYPE m_autoGenFilter = D3DTEXF_LINEAR;

protected:
    void OnPublicZero() override;

    D3DRESOURCETYPE m_type;
    UINT m_width, m_height, m_levels, m_faces;
    DWORD m_usage;
    D3DFORMAT m_format;
    D3DPOOL m_pool;
    uint32_t m_gpuId = 0;
    Surface **m_surfaces = nullptr; // m_faces * m_levels, face-major
};

// IDirect3DBaseTexture9 → TextureBase.
TextureBase *GetTextureBase(IDirect3DBaseTexture9 *tex);

#define ROMTL_BASETEX_METHODS                                                                   \
    DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) override { DWORD o = m_lod; m_lod = lod; return o; } \
    DWORD STDMETHODCALLTYPE GetLOD() override { return m_lod; }                                  \
    DWORD STDMETHODCALLTYPE GetLevelCount() override { return AutoGenMips() ? 1 : m_levels; }    \
    HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE f) override { m_autoGenFilter = f; return D3D_OK; } \
    D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return m_autoGenFilter; } \
    void STDMETHODCALLTYPE GenerateMipSubLevels() override;

class Texture final : public IDirect3DTexture9, public TextureBase {
public:
    Texture(Device *d, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool)
        : TextureBase(d, D3DRTYPE_TEXTURE, w, h, levels, usage, fmt, pool, 1) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    ROMTL_RESOURCE_BASICS
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_TEXTURE; }
    ROMTL_BASETEX_METHODS
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC *desc) override;
    HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT level, IDirect3DSurface9 **surface) override;
    HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT *rect) override;
};

class CubeTexture final : public IDirect3DCubeTexture9, public TextureBase {
public:
    CubeTexture(Device *d, UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool)
        : TextureBase(d, D3DRTYPE_CUBETEXTURE, edge, edge, levels, usage, fmt, pool, 6) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    ROMTL_RESOURCE_BASICS
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_CUBETEXTURE; }
    ROMTL_BASETEX_METHODS
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC *desc) override;
    HRESULT STDMETHODCALLTYPE GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level, IDirect3DSurface9 **surface) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT *locked, const RECT *rect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect(D3DCUBEMAP_FACES face, UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyRect(D3DCUBEMAP_FACES face, const RECT *rect) override;
};

// ---- buffers ----------------------------------------------------------------------

// Vertex and index buffers. Locks write the system copy and widen a dirty
// range; the range is uploaded when a draw is about to read the buffer, so a
// dynamic buffer filled by many small locks costs one upload per draw, not
// one per lock.
class BufferCore {
public:
    BufferCore(Device *device, UINT size, DWORD usage, D3DPOOL pool);
    ~BufferCore();
    bool Create();
    HRESULT Lock(UINT offset, UINT size, void **data, DWORD flags);
    HRESULT Unlock();
    // Records the pending upload, if any. Called before every draw that reads it.
    void Flush();
    bool HasPending() const { return m_dirtyEnd > m_dirtyBegin; }

    Device *m_device;
    uint32_t m_gpuId = 0;
    UINT m_size;
    DWORD m_usage;
    D3DPOOL m_pool;
    uint8_t *m_data = nullptr;
private:
    uint32_t m_dirtyBegin = 0, m_dirtyEnd = 0;
    uint32_t m_pendingFlags = 0; // ROMTL_UPLOAD_*, for what is pending
    bool m_pendingAnyPlain = false;
    int m_lockCount = 0;
};

class VertexBuffer final : public IDirect3DVertexBuffer9, public RefCounted {
public:
    VertexBuffer(Device *d, UINT size, DWORD usage, DWORD fvf, D3DPOOL pool)
        : m_core(d, size, usage, pool), m_fvf(fvf) {}
    bool Create() { return m_core.Create(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    ROMTL_RESOURCE_BASICS
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_VERTEXBUFFER; }
    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT size, void **data, DWORD flags) override { return m_core.Lock(offset, size, data, flags); }
    HRESULT STDMETHODCALLTYPE Unlock() override { return m_core.Unlock(); }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC *desc) override;
    BufferCore m_core;
    DWORD m_fvf;
protected:
    void OnPublicZero() override;
};

class IndexBuffer final : public IDirect3DIndexBuffer9, public RefCounted {
public:
    IndexBuffer(Device *d, UINT size, DWORD usage, D3DFORMAT fmt, D3DPOOL pool)
        : m_core(d, size, usage, pool), m_format(fmt) {}
    bool Create() { return m_core.Create(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    ROMTL_RESOURCE_BASICS
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_INDEXBUFFER; }
    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT size, void **data, DWORD flags) override { return m_core.Lock(offset, size, data, flags); }
    HRESULT STDMETHODCALLTYPE Unlock() override { return m_core.Unlock(); }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC *desc) override;
    BufferCore m_core;
    D3DFORMAT m_format;
protected:
    void OnPublicZero() override;
};

// ---- vertex layouts -------------------------------------------------------------------

// A vertex layout decoded into what the vertex shader's fetch needs. Built
// from an FVF or from a declaration's stream-0 elements.
struct VertexLayout {
    uint32_t stride;                 // what an FVF implies; streams override it
    bool rhw;                        // POSITIONT / XYZRHW
    uint32_t positionType, positionOffset;
    uint32_t normalType, normalOffset;
    uint32_t diffuseType, diffuseOffset;
    uint32_t specularType, specularOffset;
    uint32_t psizeType, psizeOffset;
    uint32_t texType[8], texOffset[8];
    uint32_t texComponents[8];
    bool otherStreams;               // elements outside stream 0, which are ignored
};

bool LayoutFromFVF(DWORD fvf, VertexLayout *out);
UINT FVFStride(DWORD fvf);

class VertexDeclaration final : public IDirect3DVertexDeclaration9, public RefCounted {
public:
    VertexDeclaration(Device *d, const D3DVERTEXELEMENT9 *elements, DWORD fvf);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    HRESULT STDMETHODCALLTYPE GetDeclaration(D3DVERTEXELEMENT9 *elements, UINT *count) override;
    const VertexLayout &Layout() const { return m_layout; }
    DWORD Fvf() const { return m_fvf; }
private:
    Device *m_device;
    D3DVERTEXELEMENT9 m_elements[MAXD3DDECLLENGTH + 1];
    UINT m_count;
    VertexLayout m_layout;
    DWORD m_fvf;
};

// ---- shaders ------------------------------------------------------------------------

// Shaders are kept, not translated: ROMetal draws the fixed-function
// pipeline only, and says so once when a draw would need a shader.
class VertexShader final : public IDirect3DVertexShader9, public RefCounted {
public:
    VertexShader(Device *d, const DWORD *code);
    ~VertexShader() override { free(m_code); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    HRESULT STDMETHODCALLTYPE GetFunction(void *data, UINT *size) override;
private:
    Device *m_device;
    DWORD *m_code = nullptr;
    UINT m_size = 0;
};

class PixelShader final : public IDirect3DPixelShader9, public RefCounted {
public:
    PixelShader(Device *d, const DWORD *code);
    ~PixelShader() override { free(m_code); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    HRESULT STDMETHODCALLTYPE GetFunction(void *data, UINT *size) override;
private:
    Device *m_device;
    DWORD *m_code = nullptr;
    UINT m_size = 0;
};

UINT ShaderByteSize(const DWORD *code);

// ---- queries ------------------------------------------------------------------------

class Query final : public IDirect3DQuery9, public RefCounted {
public:
    Query(Device *d, D3DQUERYTYPE type) : m_device(d), m_type(type) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    D3DQUERYTYPE STDMETHODCALLTYPE GetType() override { return m_type; }
    DWORD STDMETHODCALLTYPE GetDataSize() override;
    HRESULT STDMETHODCALLTYPE Issue(DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetData(void *data, DWORD size, DWORD flags) override;
private:
    Device *m_device;
    D3DQUERYTYPE m_type;
    bool m_issued = false;
};

} // namespace rometal
