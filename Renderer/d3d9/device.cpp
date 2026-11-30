#include "device.h"
#include "interface.h"
#include "swapchain.h"
#include "stateblock.h"

#include <math.h>
#include <stdlib.h>

namespace rometal {

// ---- DeviceState ---------------------------------------------------------------------

void DeviceState::Init()
{
    memset(this, 0, sizeof(*this));
    MatrixIdentity(&world);
    MatrixIdentity(&view);
    MatrixIdentity(&proj);
    for (UINT i = 0; i < kStages; ++i) MatrixIdentity(&tex[i]);
    for (UINT i = 0; i < kStreams; ++i) streamFreq[i] = 1;
}

void DeviceState::ReleaseRefs()
{
    for (UINT i = 0; i < kSamplers; ++i) {
        if (textures[i]) GetTextureBase(textures[i])->ReleasePrivate();
        textures[i] = nullptr;
    }
    for (UINT i = 0; i < kStreams; ++i) {
        if (streams[i]) streams[i]->ReleasePrivate();
        streams[i] = nullptr;
    }
    if (decl) decl->ReleasePrivate();
    if (indices) indices->ReleasePrivate();
    if (vs) vs->ReleasePrivate();
    if (ps) ps->ReleasePrivate();
    decl = nullptr; indices = nullptr; vs = nullptr; ps = nullptr;
    free(lights);
    free(lightSet);
    lights = nullptr;
    lightSet = nullptr;
    lightCount = 0;
}

LightSlot *DeviceState::Light(DWORD index, bool create)
{
    if (index < lightCount && lightSet[index]) return &lights[index];
    if (!create) return nullptr;
    if (index >= 0x10000) return nullptr; // a sanity bound, far beyond any real client
    if (index >= lightCount) {
        UINT n = lightCount ? lightCount : 8;
        while (n <= index) n *= 2;
        lights = (LightSlot *)realloc(lights, n * sizeof(LightSlot));
        lightSet = (bool *)realloc(lightSet, n * sizeof(bool));
        memset(lights + lightCount, 0, (n - lightCount) * sizeof(LightSlot));
        memset(lightSet + lightCount, 0, (n - lightCount) * sizeof(bool));
        lightCount = n;
    }
    if (!lightSet[index]) {
        // D3D9's default light: white, directional, pointing down +z.
        D3DLIGHT9 &l = lights[index].light;
        memset(&l, 0, sizeof(l));
        l.Type = D3DLIGHT_DIRECTIONAL;
        l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 1.0f;
        l.Direction.z = 1.0f;
        lights[index].enabled = false;
        lightSet[index] = true;
    }
    return &lights[index];
}

// ---- defaults ----------------------------------------------------------------------

static void DefaultRenderStates(DWORD *rs, bool autoDepth)
{
    memset(rs, 0, sizeof(DWORD) * kRenderStates);
    rs[D3DRS_ZENABLE] = autoDepth ? D3DZB_TRUE : D3DZB_FALSE;
    rs[D3DRS_FILLMODE] = D3DFILL_SOLID;
    rs[D3DRS_SHADEMODE] = D3DSHADE_GOURAUD;
    rs[D3DRS_ZWRITEENABLE] = TRUE;
    rs[D3DRS_ALPHATESTENABLE] = FALSE;
    rs[D3DRS_LASTPIXEL] = TRUE;
    rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    rs[D3DRS_CULLMODE] = D3DCULL_CCW;
    rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
    rs[D3DRS_ALPHAREF] = 0;
    rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
    rs[D3DRS_DITHERENABLE] = FALSE;
    rs[D3DRS_ALPHABLENDENABLE] = FALSE;
    rs[D3DRS_FOGENABLE] = FALSE;
    rs[D3DRS_SPECULARENABLE] = FALSE;
    rs[D3DRS_FOGCOLOR] = 0;
    rs[D3DRS_FOGTABLEMODE] = D3DFOG_NONE;
    rs[D3DRS_FOGSTART] = FloatToDword(0.0f);
    rs[D3DRS_FOGEND] = FloatToDword(1.0f);
    rs[D3DRS_FOGDENSITY] = FloatToDword(1.0f);
    rs[D3DRS_RANGEFOGENABLE] = FALSE;
    rs[D3DRS_STENCILENABLE] = FALSE;
    rs[D3DRS_STENCILFAIL] = D3DSTENCILOP_KEEP;
    rs[D3DRS_STENCILZFAIL] = D3DSTENCILOP_KEEP;
    rs[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
    rs[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
    rs[D3DRS_STENCILREF] = 0;
    rs[D3DRS_STENCILMASK] = 0xffffffff;
    rs[D3DRS_STENCILWRITEMASK] = 0xffffffff;
    rs[D3DRS_TEXTUREFACTOR] = 0xffffffff;
    rs[D3DRS_CLIPPING] = TRUE;
    rs[D3DRS_LIGHTING] = TRUE;
    rs[D3DRS_AMBIENT] = 0;
    rs[D3DRS_FOGVERTEXMODE] = D3DFOG_NONE;
    rs[D3DRS_COLORVERTEX] = TRUE;
    rs[D3DRS_LOCALVIEWER] = TRUE;
    rs[D3DRS_NORMALIZENORMALS] = FALSE;
    rs[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1;
    rs[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2;
    rs[D3DRS_AMBIENTMATERIALSOURCE] = D3DMCS_MATERIAL;
    rs[D3DRS_EMISSIVEMATERIALSOURCE] = D3DMCS_MATERIAL;
    rs[D3DRS_VERTEXBLEND] = D3DVBF_DISABLE;
    rs[D3DRS_CLIPPLANEENABLE] = 0;
    rs[D3DRS_POINTSIZE] = FloatToDword(1.0f);
    rs[D3DRS_POINTSIZE_MIN] = FloatToDword(1.0f);
    rs[D3DRS_POINTSPRITEENABLE] = FALSE;
    rs[D3DRS_POINTSCALEENABLE] = FALSE;
    rs[D3DRS_POINTSCALE_A] = FloatToDword(1.0f);
    rs[D3DRS_POINTSCALE_B] = FloatToDword(0.0f);
    rs[D3DRS_POINTSCALE_C] = FloatToDword(0.0f);
    rs[D3DRS_MULTISAMPLEANTIALIAS] = TRUE;
    rs[D3DRS_MULTISAMPLEMASK] = 0xffffffff;
    rs[D3DRS_PATCHEDGESTYLE] = D3DPATCHEDGE_DISCRETE;
    rs[D3DRS_DEBUGMONITORTOKEN] = 0xbaadcafe;
    rs[D3DRS_POINTSIZE_MAX] = FloatToDword(256.0f);
    rs[D3DRS_INDEXEDVERTEXBLENDENABLE] = FALSE;
    rs[D3DRS_COLORWRITEENABLE] = 0xf;
    rs[D3DRS_TWEENFACTOR] = FloatToDword(0.0f);
    rs[D3DRS_BLENDOP] = D3DBLENDOP_ADD;
    rs[D3DRS_POSITIONDEGREE] = D3DDEGREE_CUBIC;
    rs[D3DRS_NORMALDEGREE] = D3DDEGREE_LINEAR;
    rs[D3DRS_SCISSORTESTENABLE] = FALSE;
    rs[D3DRS_SLOPESCALEDEPTHBIAS] = 0;
    rs[D3DRS_ANTIALIASEDLINEENABLE] = FALSE;
    rs[D3DRS_MINTESSELLATIONLEVEL] = FloatToDword(1.0f);
    rs[D3DRS_MAXTESSELLATIONLEVEL] = FloatToDword(1.0f);
    rs[D3DRS_ADAPTIVETESS_W] = FloatToDword(1.0f);
    rs[D3DRS_ENABLEADAPTIVETESSELLATION] = FALSE;
    rs[D3DRS_TWOSIDEDSTENCILMODE] = FALSE;
    rs[D3DRS_CCW_STENCILFAIL] = D3DSTENCILOP_KEEP;
    rs[D3DRS_CCW_STENCILZFAIL] = D3DSTENCILOP_KEEP;
    rs[D3DRS_CCW_STENCILPASS] = D3DSTENCILOP_KEEP;
    rs[D3DRS_CCW_STENCILFUNC] = D3DCMP_ALWAYS;
    rs[D3DRS_COLORWRITEENABLE1] = 0xf;
    rs[D3DRS_COLORWRITEENABLE2] = 0xf;
    rs[D3DRS_COLORWRITEENABLE3] = 0xf;
    rs[D3DRS_BLENDFACTOR] = 0xffffffff;
    rs[D3DRS_SRGBWRITEENABLE] = 0;
    rs[D3DRS_DEPTHBIAS] = 0;
    rs[D3DRS_SEPARATEALPHABLENDENABLE] = FALSE;
    rs[D3DRS_SRCBLENDALPHA] = D3DBLEND_ONE;
    rs[D3DRS_DESTBLENDALPHA] = D3DBLEND_ZERO;
    rs[D3DRS_BLENDOPALPHA] = D3DBLENDOP_ADD;
}

static void DefaultStageStates(DWORD tss[kStages][kStageStates])
{
    for (UINT s = 0; s < kStages; ++s) {
        DWORD *t = tss[s];
        memset(t, 0, sizeof(DWORD) * kStageStates);
        t[D3DTSS_COLOROP] = s == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
        t[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
        t[D3DTSS_COLORARG2] = D3DTA_CURRENT;
        t[D3DTSS_ALPHAOP] = s == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
        t[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
        t[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
        t[D3DTSS_TEXCOORDINDEX] = s;
        t[D3DTSS_TEXTURETRANSFORMFLAGS] = D3DTTFF_DISABLE;
        t[D3DTSS_COLORARG0] = D3DTA_CURRENT;
        t[D3DTSS_ALPHAARG0] = D3DTA_CURRENT;
        t[D3DTSS_RESULTARG] = D3DTA_CURRENT;
    }
}

static void DefaultSamplerStates(DWORD samp[kSamplers][kSamplerStates])
{
    for (UINT s = 0; s < kSamplers; ++s) {
        DWORD *t = samp[s];
        memset(t, 0, sizeof(DWORD) * kSamplerStates);
        t[D3DSAMP_ADDRESSU] = D3DTADDRESS_WRAP;
        t[D3DSAMP_ADDRESSV] = D3DTADDRESS_WRAP;
        t[D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP;
        t[D3DSAMP_MAGFILTER] = D3DTEXF_POINT;
        t[D3DSAMP_MINFILTER] = D3DTEXF_POINT;
        t[D3DSAMP_MIPFILTER] = D3DTEXF_NONE;
        t[D3DSAMP_MAXANISOTROPY] = 1;
    }
}

// ---- construction ------------------------------------------------------------------

Device::Device(Interface *d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, bool ex) : m_d3d(d3d), m_ex(ex)
{
    m_d3d->AddRef();
    m_create.AdapterOrdinal = adapter;
    m_create.DeviceType = type;
    m_create.hFocusWindow = focus;
    m_create.BehaviorFlags = flags;
    m_multithreaded = (flags & D3DCREATE_MULTITHREADED) != 0;
    InitializeCriticalSection(&m_cs);
    d3d->FillCaps(&m_caps);
    m_caps.DeviceType = type;
    m_state.Init();
    memset(&m_xf, 0, sizeof(m_xf));
    memset(&m_fixed, 0, sizeof(m_fixed));
    memset(&m_ps, 0, sizeof(m_ps));
    for (UINT i = 0; i < kStages; ++i) m_sentTexture[i] = UINT32_MAX;
}

HRESULT Device::Init(D3DPRESENT_PARAMETERS *pp)
{
    if (!m_stream.Init(4u << 20)) return E_OUTOFMEMORY;
    m_swapchain = new SwapChain(this, true);
    HRESULT hr = m_swapchain->Init(pp, m_create.hFocusWindow);
    if (FAILED(hr)) return hr;
    if (pp->EnableAutoDepthStencil) {
        IDirect3DSurface9 *ds = nullptr;
        if (SUCCEEDED(CreateSurfaceInternal(pp->BackBufferWidth, pp->BackBufferHeight, pp->AutoDepthStencilFormat,
                                            D3DPOOL_DEFAULT, D3DUSAGE_DEPTHSTENCIL, FALSE, &ds))) {
            m_autoDepth = static_cast<Surface *>(ds);
            m_autoDepth->AddRefBound();
            m_autoDepth->ReleasePublic();
        }
    }
    ResetState();
    SetDefaultTargets();
    RLOG_INFO("device created: %ux%u, flags %#lx", pp->BackBufferWidth, pp->BackBufferHeight, m_create.BehaviorFlags);
    return D3D_OK;
}

Device::~Device()
{
    for (UINT i = 0; i < kMaxRenderTargets; ++i) if (m_rt[i]) { m_rt[i]->ReleaseBound(); m_rt[i] = nullptr; }
    if (m_ds) { m_ds->ReleaseBound(); m_ds = nullptr; }
    m_state.ReleaseRefs();
    if (m_recording) { m_recording->ReleasePublic(); m_recording = nullptr; }
    if (m_autoDepth) { m_autoDepth->ReleaseBound(); m_autoDepth = nullptr; }
    if (m_swapchain) {
        m_swapchain->Teardown();
        delete m_swapchain;
        m_swapchain = nullptr;
    }
    m_stream.Submit(ROMTL_SUBMIT_COMMIT | ROMTL_SUBMIT_WAIT);
    DeleteCriticalSection(&m_cs);
    m_d3d->Release();
}

void Device::ResetState()
{
    m_state.ReleaseRefs();
    m_state.Init();
    DefaultRenderStates(m_state.rs, m_autoDepth != nullptr);
    DefaultStageStates(m_state.tss);
    DefaultSamplerStates(m_state.samp);
    m_dirty = D_ALL;
    m_dirtyTextureMask = m_dirtySamplerMask = 0xff;
    m_xfSent = m_fixedSent = m_psSent = false;
}

void Device::SetDefaultTargets()
{
    Surface *bb = m_swapchain->BackBuffer();
    for (UINT i = 0; i < kMaxRenderTargets; ++i) if (m_rt[i]) { m_rt[i]->ReleaseBound(); m_rt[i] = nullptr; }
    if (bb) { bb->AddRefBound(); m_rt[0] = bb; }
    if (m_ds) m_ds->ReleaseBound();
    m_ds = m_autoDepth;
    if (m_ds) m_ds->AddRefBound();
    const D3DPRESENT_PARAMETERS &pp = m_swapchain->Params();
    m_state.viewport = { 0, 0, pp.BackBufferWidth, pp.BackBufferHeight, 0.0f, 1.0f };
    m_state.scissor = { 0, 0, (LONG)pp.BackBufferWidth, (LONG)pp.BackBufferHeight };
    m_sentColorId = m_sentDepthId = UINT32_MAX;
    m_dirty |= D_TARGETS | D_VIEWPORT | D_SCISSOR | D_TRANSFORM;
}

// ---- IUnknown ----------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DDevice9) ||
        (m_ex && IsEqualGUID(riid, IID_IDirect3DDevice9Ex))) {
        *out = static_cast<IDirect3DDevice9Ex *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Device::AddRef() { return (ULONG)InterlockedIncrement(&m_refs); }

ULONG STDMETHODCALLTYPE Device::Release()
{
    LONG r = InterlockedDecrement(&m_refs);
    if (r == 0) delete this;
    return (ULONG)r;
}

// ---- device-wide queries -------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device::TestCooperativeLevel() { return D3D_OK; }

UINT STDMETHODCALLTYPE Device::GetAvailableTextureMem()
{
    // Kept below 2 GB: 32-bit clients do arithmetic on this as a signed int.
    return 0x7ff00000u;
}

HRESULT STDMETHODCALLTYPE Device::EvictManagedResources() { return D3D_OK; }

HRESULT STDMETHODCALLTYPE Device::GetDirect3D(IDirect3D9 **d3d9)
{
    if (!d3d9) return D3DERR_INVALIDCALL;
    *d3d9 = m_d3d;
    m_d3d->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetDeviceCaps(D3DCAPS9 *caps)
{
    if (!caps) return D3DERR_INVALIDCALL;
    *caps = m_caps;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetDisplayMode(UINT swapchain, D3DDISPLAYMODE *mode)
{
    if (swapchain != 0) return D3DERR_INVALIDCALL;
    return m_d3d->GetAdapterDisplayMode(0, mode);
}

HRESULT STDMETHODCALLTYPE Device::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS *params)
{
    if (!params) return D3DERR_INVALIDCALL;
    *params = m_create;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetCursorProperties(UINT x, UINT y, IDirect3DSurface9 *bitmap)
{
    (void)x; (void)y; (void)bitmap;
    ROMTL_STUB();
    return D3D_OK;
}

void STDMETHODCALLTYPE Device::SetCursorPosition(int x, int y, DWORD flags) { (void)x; (void)y; (void)flags; }

BOOL STDMETHODCALLTYPE Device::ShowCursor(BOOL show)
{
    static BOOL shown = FALSE;
    BOOL old = shown;
    shown = show;
    return old;
}

HRESULT STDMETHODCALLTYPE Device::CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS *pp, IDirect3DSwapChain9 **swapchain)
{
    if (!pp || !swapchain) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    SwapChain *sc = new SwapChain(this, false);
    HRESULT hr = sc->Init(pp, m_create.hFocusWindow);
    if (FAILED(hr)) { sc->ReleasePublic(); return hr; }
    AddRef();
    *swapchain = static_cast<IDirect3DSwapChain9Ex *>(sc);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetSwapChain(UINT index, IDirect3DSwapChain9 **swapchain)
{
    if (!swapchain || index != 0) return D3DERR_INVALIDCALL;
    *swapchain = static_cast<IDirect3DSwapChain9Ex *>(m_swapchain);
    m_swapchain->AddRef();
    return D3D_OK;
}

UINT STDMETHODCALLTYPE Device::GetNumberOfSwapChains() { return 1; }

HRESULT STDMETHODCALLTYPE Device::Reset(D3DPRESENT_PARAMETERS *pp)
{
    if (!pp) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RLOG_INFO("Reset to %ux%u, %s", pp->BackBufferWidth, pp->BackBufferHeight, pp->Windowed ? "windowed" : "fullscreen");
    if (m_recording) { m_recording->ReleasePublic(); m_recording = nullptr; }
    for (UINT i = 0; i < kMaxRenderTargets; ++i) if (m_rt[i]) { m_rt[i]->ReleaseBound(); m_rt[i] = nullptr; }
    if (m_ds) { m_ds->ReleaseBound(); m_ds = nullptr; }
    m_state.ReleaseRefs();
    if (m_autoDepth) { m_autoDepth->ReleaseBound(); m_autoDepth = nullptr; }
    m_swapchain->Teardown();
    HRESULT hr = m_swapchain->Init(pp, m_create.hFocusWindow);
    if (FAILED(hr)) return D3DERR_DEVICELOST;
    if (pp->EnableAutoDepthStencil) {
        IDirect3DSurface9 *ds = nullptr;
        if (SUCCEEDED(CreateSurfaceInternal(pp->BackBufferWidth, pp->BackBufferHeight, pp->AutoDepthStencilFormat,
                                            D3DPOOL_DEFAULT, D3DUSAGE_DEPTHSTENCIL, FALSE, &ds))) {
            m_autoDepth = static_cast<Surface *>(ds);
            m_autoDepth->AddRefBound();
            m_autoDepth->ReleasePublic();
        }
    }
    ResetState();
    SetDefaultTargets();
    for (UINT i = 0; i < kStages; ++i) m_sentTexture[i] = UINT32_MAX;
    m_sentVb = m_sentVbOffset = m_sentIb = UINT32_MAX;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::Present(const RECT *src, const RECT *dst, HWND wnd, const RGNDATA *dirty)
{
    return m_swapchain->Present(src, dst, wnd, dirty, 0);
}

HRESULT STDMETHODCALLTYPE Device::GetBackBuffer(UINT swapchain, UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **bb)
{
    if (swapchain != 0) return D3DERR_INVALIDCALL;
    return m_swapchain->GetBackBuffer(index, type, bb);
}

HRESULT STDMETHODCALLTYPE Device::GetRasterStatus(UINT swapchain, D3DRASTER_STATUS *status)
{
    if (swapchain != 0) return D3DERR_INVALIDCALL;
    return m_swapchain->GetRasterStatus(status);
}

HRESULT STDMETHODCALLTYPE Device::SetDialogBoxMode(BOOL enable) { (void)enable; return D3D_OK; }

void STDMETHODCALLTYPE Device::SetGammaRamp(UINT swapchain, DWORD flags, const D3DGAMMARAMP *ramp)
{
    (void)flags;
    if (swapchain == 0 && ramp) m_swapchain->SetGammaRamp(ramp);
}

void STDMETHODCALLTYPE Device::GetGammaRamp(UINT swapchain, D3DGAMMARAMP *ramp)
{
    if (swapchain == 0 && ramp) *ramp = m_swapchain->GammaRamp();
}

// ---- resource creation ----------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device::CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                IDirect3DTexture9 **tex, HANDLE *shared)
{
    (void)shared;
    if (!tex || !w || !h) return D3DERR_INVALIDCALL;
    *tex = nullptr;
    FormatInfo fi = GetFormatInfo(fmt);
    if (fi.romtl == ROMTL_FMT_NONE) {
        RLOG_WARN("CreateTexture: format %#x is not supported", (unsigned)fmt);
        return D3DERR_INVALIDCALL;
    }
    if ((usage & D3DUSAGE_RENDERTARGET) && !fi.renderable) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    Texture *t = new Texture(this, w, h, levels, usage, fmt, pool);
    t->Create(static_cast<IDirect3DTexture9 *>(t));
    AddRef();
    *tex = t;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateVolumeTexture(UINT w, UINT h, UINT d, UINT levels, DWORD usage, D3DFORMAT fmt,
                                                      D3DPOOL pool, IDirect3DVolumeTexture9 **tex, HANDLE *shared)
{
    (void)w; (void)h; (void)d; (void)levels; (void)usage; (void)fmt; (void)pool; (void)shared;
    if (tex) *tex = nullptr;
    ROMTL_STUB();
    return D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE Device::CreateCubeTexture(UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                    IDirect3DCubeTexture9 **tex, HANDLE *shared)
{
    (void)shared;
    if (!tex || !edge) return D3DERR_INVALIDCALL;
    *tex = nullptr;
    if (GetFormatInfo(fmt).romtl == ROMTL_FMT_NONE) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    CubeTexture *t = new CubeTexture(this, edge, levels, usage, fmt, pool);
    t->Create(static_cast<IDirect3DCubeTexture9 *>(t));
    AddRef();
    *tex = t;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
                                                     IDirect3DVertexBuffer9 **vb, HANDLE *shared)
{
    (void)shared;
    if (!vb || !length) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    VertexBuffer *b = new VertexBuffer(this, length, usage, fvf, pool);
    if (!b->Create()) { b->ReleasePublic(); return D3DERR_OUTOFVIDEOMEMORY; }
    AddRef();
    *vb = b;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                    IDirect3DIndexBuffer9 **ib, HANDLE *shared)
{
    (void)shared;
    if (!ib || !length || (fmt != D3DFMT_INDEX16 && fmt != D3DFMT_INDEX32)) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    IndexBuffer *b = new IndexBuffer(this, length, usage, fmt, pool);
    if (!b->Create()) { b->ReleasePublic(); return D3DERR_OUTOFVIDEOMEMORY; }
    AddRef();
    *ib = b;
    return D3D_OK;
}

uint32_t Device::DisplayScaledFlag(UINT w, UINT h, DWORD usage) const
{
    if (!(usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) || !m_swapchain) return 0;
    const D3DPRESENT_PARAMETERS &pp = m_swapchain->Params();
    return w == pp.BackBufferWidth && h == pp.BackBufferHeight ? ROMTL_TEX_DISPLAY_SCALED : 0;
}

HRESULT Device::CreateSurfaceInternal(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool, DWORD usage, BOOL lockable,
                                      IDirect3DSurface9 **out)
{
    (void)lockable;
    FormatInfo fi = GetFormatInfo(fmt);
    if (fi.romtl == ROMTL_FMT_NONE || !w || !h) return D3DERR_INVALIDCALL;
    D3DSURFACE_DESC d;
    d.Format = fmt;
    d.Type = D3DRTYPE_SURFACE;
    d.Usage = usage;
    d.Pool = pool;
    d.MultiSampleType = D3DMULTISAMPLE_NONE;
    d.MultiSampleQuality = 0;
    d.Width = w;
    d.Height = h;
    uint32_t id = 0;
    if (pool != D3DPOOL_SYSTEMMEM && pool != D3DPOOL_SCRATCH) {
        id = m_textureIds.Alloc();
        romtl_cmd_create_texture *c = m_stream.Cmd<romtl_cmd_create_texture>(ROMTL_OP_CREATE_TEXTURE);
        c->id = id;
        c->format = fi.romtl;
        c->width = w;
        c->height = h;
        c->levels = 1;
        c->flags = (usage & D3DUSAGE_RENDERTARGET ? ROMTL_TEX_RENDER_TARGET : 0) |
                   (usage & D3DUSAGE_DEPTHSTENCIL ? ROMTL_TEX_DEPTH_STENCIL : 0) |
                   DisplayScaledFlag(w, h, usage);
    }
    *out = new Surface(this, nullptr, nullptr, d, id, 0, 0, true);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateRenderTarget(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality,
                                                     BOOL lockable, IDirect3DSurface9 **surface, HANDLE *shared)
{
    (void)ms; (void)quality; (void)shared;
    if (!surface) return D3DERR_INVALIDCALL;
    if (!GetFormatInfo(fmt).renderable) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    HRESULT hr = CreateSurfaceInternal(w, h, fmt, D3DPOOL_DEFAULT, D3DUSAGE_RENDERTARGET, lockable, surface);
    if (SUCCEEDED(hr)) AddRef();
    return hr;
}

HRESULT STDMETHODCALLTYPE Device::CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms,
                                                            DWORD quality, BOOL discard, IDirect3DSurface9 **surface,
                                                            HANDLE *shared)
{
    (void)ms; (void)quality; (void)discard; (void)shared;
    if (!surface) return D3DERR_INVALIDCALL;
    if (!GetFormatInfo(fmt).depth) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    HRESULT hr = CreateSurfaceInternal(w, h, fmt, D3DPOOL_DEFAULT, D3DUSAGE_DEPTHSTENCIL, FALSE, surface);
    if (SUCCEEDED(hr)) AddRef();
    return hr;
}

HRESULT STDMETHODCALLTYPE Device::CreateOffscreenPlainSurface(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool,
                                                              IDirect3DSurface9 **surface, HANDLE *shared)
{
    (void)shared;
    if (!surface) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    // A default-pool plain surface is a StretchRect and ColorFill target,
    // so where the format allows it ROMetal makes it renderable.
    DWORD usage = (pool == D3DPOOL_DEFAULT && GetFormatInfo(fmt).renderable) ? D3DUSAGE_RENDERTARGET : 0;
    HRESULT hr = CreateSurfaceInternal(w, h, fmt, pool, usage, TRUE, surface);
    if (SUCCEEDED(hr)) {
        // The client sees no RENDERTARGET usage it did not ask for.
        AddRef();
    }
    return hr;
}

// ---- copies -----------------------------------------------------------------------

static RECT FullRect(const D3DSURFACE_DESC &d) { return RECT{ 0, 0, (LONG)d.Width, (LONG)d.Height }; }

static void CopyRect(Surface *src, const RECT &sr, Surface *dst, LONG dx, LONG dy)
{
    FormatInfo fi = GetFormatInfo(src->Desc().Format);
    uint8_t *s = src->Data(), *d = dst->Data();
    if (!s || !d) return;
    LONG w = sr.right - sr.left, h = sr.bottom - sr.top;
    if (fi.block) {
        LONG rows = (h + 3) / 4, bytes = ((w + 3) / 4) * fi.bpp;
        for (LONG y = 0; y < rows; ++y)
            memcpy(d + (size_t)(dy / 4 + y) * dst->Pitch() + (dx / 4) * fi.bpp,
                   s + (size_t)(sr.top / 4 + y) * src->Pitch() + (sr.left / 4) * fi.bpp, bytes);
    } else {
        for (LONG y = 0; y < h; ++y)
            memcpy(d + (size_t)(dy + y) * dst->Pitch() + dx * fi.bpp,
                   s + (size_t)(sr.top + y) * src->Pitch() + sr.left * fi.bpp, (size_t)w * fi.bpp);
    }
}

HRESULT STDMETHODCALLTYPE Device::UpdateSurface(IDirect3DSurface9 *srcIface, const RECT *srcRect, IDirect3DSurface9 *dstIface,
                                                const POINT *dstPoint)
{
    if (!srcIface || !dstIface) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    Surface *src = static_cast<Surface *>(srcIface), *dst = static_cast<Surface *>(dstIface);
    if (src->Desc().Format != dst->Desc().Format) return D3DERR_INVALIDCALL;
    RECT sr = srcRect ? *srcRect : FullRect(src->Desc());
    LONG dx = dstPoint ? dstPoint->x : 0, dy = dstPoint ? dstPoint->y : 0;
    LONG w = sr.right - sr.left, h = sr.bottom - sr.top;
    if (w <= 0 || h <= 0 || dx + w > (LONG)dst->Desc().Width || dy + h > (LONG)dst->Desc().Height)
        return D3DERR_INVALIDCALL;
    CopyRect(src, sr, dst, dx, dy);
    RECT dr = { dx, dy, dx + w, dy + h };
    dst->Upload(&dr);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::UpdateTexture(IDirect3DBaseTexture9 *srcIface, IDirect3DBaseTexture9 *dstIface)
{
    TextureBase *src = GetTextureBase(srcIface), *dst = GetTextureBase(dstIface);
    if (!src || !dst || src->ResType() != dst->ResType() || src->Format() != dst->Format()) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    UINT faces = src->ResType() == D3DRTYPE_CUBETEXTURE ? 6 : 1;
    UINT dstLevels = dst->AutoGenMips() ? 1 : dst->Levels();
    UINT srcLevels = src->Levels();
    if (srcLevels < dstLevels) return D3DERR_INVALIDCALL;
    UINT skip = srcLevels - dstLevels;
    for (UINT f = 0; f < faces; ++f) {
        for (UINT l = 0; l < dstLevels; ++l) {
            Surface *s = src->GetSurface(f, l + skip), *d = dst->GetSurface(f, l);
            if (!s || !d || s->Desc().Width != d->Desc().Width || s->Desc().Height != d->Desc().Height) continue;
            CopyRect(s, FullRect(s->Desc()), d, 0, 0);
            d->Upload(nullptr);
        }
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetRenderTargetData(IDirect3DSurface9 *rtIface, IDirect3DSurface9 *dstIface)
{
    if (!rtIface || !dstIface) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    Surface *rt = static_cast<Surface *>(rtIface), *dst = static_cast<Surface *>(dstIface);
    if (rt->Desc().Format != dst->Desc().Format || rt->Desc().Width != dst->Desc().Width ||
        rt->Desc().Height != dst->Desc().Height)
        return D3DERR_INVALIDCALL;
    if (!rt->Readback()) return D3DERR_INVALIDCALL;
    CopyRect(rt, FullRect(rt->Desc()), dst, 0, 0);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetFrontBufferData(UINT swapchain, IDirect3DSurface9 *dst)
{
    if (swapchain != 0) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    return m_swapchain->GetFrontBufferData(dst);
}

HRESULT STDMETHODCALLTYPE Device::StretchRect(IDirect3DSurface9 *srcIface, const RECT *srcRect, IDirect3DSurface9 *dstIface,
                                              const RECT *dstRect, D3DTEXTUREFILTERTYPE filter)
{
    if (!srcIface || !dstIface) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    Surface *src = static_cast<Surface *>(srcIface), *dst = static_cast<Surface *>(dstIface);
    RECT sr = srcRect ? *srcRect : FullRect(src->Desc());
    RECT dr = dstRect ? *dstRect : FullRect(dst->Desc());
    if (!src->HasGpu()) {
        // From system memory: only a same-size copy, done as an upload.
        if (sr.right - sr.left != dr.right - dr.left || sr.bottom - sr.top != dr.bottom - dr.top ||
            src->Desc().Format != dst->Desc().Format)
            return D3DERR_INVALIDCALL;
        CopyRect(src, sr, dst, dr.left, dr.top);
        dst->Upload(&dr);
        return D3D_OK;
    }
    if (!dst->HasGpu()) return D3DERR_INVALIDCALL;
    romtl_cmd_stretch_rect *c = m_stream.Cmd<romtl_cmd_stretch_rect>(ROMTL_OP_STRETCH_RECT);
    c->src_id = src->GpuId(); c->src_face = src->Face(); c->src_level = src->Level();
    c->src_rect[0] = sr.left; c->src_rect[1] = sr.top; c->src_rect[2] = sr.right; c->src_rect[3] = sr.bottom;
    c->dst_id = dst->GpuId(); c->dst_face = dst->Face(); c->dst_level = dst->Level();
    c->dst_rect[0] = dr.left; c->dst_rect[1] = dr.top; c->dst_rect[2] = dr.right; c->dst_rect[3] = dr.bottom;
    c->linear = filter == D3DTEXF_LINEAR || filter == D3DTEXF_ANISOTROPIC;
    dst->InvalidateSystemCopy();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::ColorFill(IDirect3DSurface9 *surfaceIface, const RECT *rect, D3DCOLOR color)
{
    if (!surfaceIface) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    Surface *s = static_cast<Surface *>(surfaceIface);
    RECT r = rect ? *rect : FullRect(s->Desc());
    if (!s->HasGpu()) {
        FormatInfo fi = GetFormatInfo(s->Desc().Format);
        if (fi.bpp != 4 || fi.block) return D3DERR_INVALIDCALL;
        uint8_t *d = s->Data();
        for (LONG y = r.top; y < r.bottom; ++y)
            for (LONG x = r.left; x < r.right; ++x) memcpy(d + (size_t)y * s->Pitch() + x * 4, &color, 4);
        return D3D_OK;
    }
    romtl_cmd_color_fill *c = m_stream.Cmd<romtl_cmd_color_fill>(ROMTL_OP_COLOR_FILL);
    c->id = s->GpuId(); c->face = s->Face(); c->level = s->Level();
    c->rect[0] = r.left; c->rect[1] = r.top; c->rect[2] = r.right; c->rect[3] = r.bottom;
    c->color = color;
    s->InvalidateSystemCopy();
    return D3D_OK;
}

// ---- targets ------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device::SetRenderTarget(DWORD index, IDirect3DSurface9 *rtIface)
{
    if (index >= kMaxRenderTargets) return D3DERR_INVALIDCALL;
    if (index == 0 && !rtIface) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    Surface *rt = static_cast<Surface *>(rtIface);
    if (rt && !rt->IsRenderTarget()) return D3DERR_INVALIDCALL;
    if (index > 0) {
        if (rt) { RLOG_WARN_ONCE("multiple render targets are not supported"); return D3DERR_INVALIDCALL; }
        if (m_rt[index]) { m_rt[index]->ReleaseBound(); m_rt[index] = nullptr; }
        return D3D_OK;
    }
    if (rt != m_rt[0]) {
        rt->AddRefBound();
        if (m_rt[0]) m_rt[0]->ReleaseBound();
        m_rt[0] = rt;
    }
    // D3D9 resets the viewport and scissor to the new target's size.
    m_state.viewport = { 0, 0, rt->Desc().Width, rt->Desc().Height, 0.0f, 1.0f };
    m_state.scissor = FullRect(rt->Desc());
    Dirty(D_TARGETS | D_VIEWPORT | D_SCISSOR | D_TRANSFORM | D_BLEND);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetRenderTarget(DWORD index, IDirect3DSurface9 **rt)
{
    if (!rt || index >= kMaxRenderTargets) return D3DERR_INVALIDCALL;
    *rt = m_rt[index];
    if (!*rt) return D3DERR_NOTFOUND;
    (*rt)->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetDepthStencilSurface(IDirect3DSurface9 *dsIface)
{
    ScopedLock lock(this);
    Surface *ds = static_cast<Surface *>(dsIface);
    if (ds == m_ds) return D3D_OK;
    if (ds) ds->AddRefBound();
    if (m_ds) m_ds->ReleaseBound();
    m_ds = ds;
    Dirty(D_TARGETS | D_RASTER);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetDepthStencilSurface(IDirect3DSurface9 **ds)
{
    if (!ds) return D3DERR_INVALIDCALL;
    *ds = m_ds;
    if (!m_ds) return D3DERR_NOTFOUND;
    m_ds->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::BeginScene()
{
    if (m_inScene) return D3DERR_INVALIDCALL;
    m_inScene = true;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::EndScene()
{
    if (!m_inScene) return D3DERR_INVALIDCALL;
    m_inScene = false;
    return D3D_OK;
}

static bool Intersect(RECT *r, const RECT &with)
{
    if (r->left < with.left) r->left = with.left;
    if (r->top < with.top) r->top = with.top;
    if (r->right > with.right) r->right = with.right;
    if (r->bottom > with.bottom) r->bottom = with.bottom;
    return r->right > r->left && r->bottom > r->top;
}

HRESULT STDMETHODCALLTYPE Device::Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
    ScopedLock lock(this);
    if (rects == nullptr) count = 0;
    uint32_t f = (flags & D3DCLEAR_TARGET ? ROMTL_CLEAR_COLOR : 0) |
                 (flags & D3DCLEAR_ZBUFFER ? ROMTL_CLEAR_DEPTH : 0) |
                 (flags & D3DCLEAR_STENCIL ? ROMTL_CLEAR_STENCIL : 0);
    if (!f) return D3D_OK;
    if ((m_dirty & D_TARGETS)) EmitTargets();

    // Clears are clipped to the viewport, and to the scissor when it is on.
    const D3DVIEWPORT9 &vp = m_state.viewport;
    RECT bound = { (LONG)vp.X, (LONG)vp.Y, (LONG)(vp.X + vp.Width), (LONG)(vp.Y + vp.Height) };
    if (m_state.rs[D3DRS_SCISSORTESTENABLE] && !Intersect(&bound, m_state.scissor)) return D3D_OK;

    UINT n = count ? count : 1;
    romtl_cmd_clear *c = m_stream.Cmd<romtl_cmd_clear>(ROMTL_OP_CLEAR, n * 16);
    c->flags = f;
    c->color = color;
    c->depth = z;
    c->stencil = stencil;
    int32_t *out = reinterpret_cast<int32_t *>(c + 1);
    UINT written = 0;
    if (!count) {
        out[0] = bound.left; out[1] = bound.top; out[2] = bound.right; out[3] = bound.bottom;
        written = 1;
    } else {
        for (DWORD i = 0; i < count; ++i) {
            RECT r = { rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2 };
            if (!Intersect(&r, bound)) continue;
            out[written * 4 + 0] = r.left; out[written * 4 + 1] = r.top;
            out[written * 4 + 2] = r.right; out[written * 4 + 3] = r.bottom;
            ++written;
        }
    }
    c->rect_count = written;
    if (m_rt[0]) m_rt[0]->InvalidateSystemCopy();
    return D3D_OK;
}

// ---- state ---------------------------------------------------------------------------

#define RECORD_OR_APPLY(call) do { if (m_recording) { m_recording->call; return D3D_OK; } } while (0)

HRESULT STDMETHODCALLTYPE Device::SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m)
{
    if (!m) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordTransform(state, *m));
    D3DMATRIX *slot;
    uint32_t bits;
    if (state == D3DTS_WORLD) { slot = &m_state.world; bits = D_TRANSFORM; }
    else if (state == D3DTS_VIEW) { slot = &m_state.view; bits = D_TRANSFORM | D_LIGHTS; }
    else if (state == D3DTS_PROJECTION) { slot = &m_state.proj; bits = D_TRANSFORM; }
    else if (state >= D3DTS_TEXTURE0 && state <= D3DTS_TEXTURE7) { slot = &m_state.tex[state - D3DTS_TEXTURE0]; bits = D_FIXED; }
    else return D3D_OK; // further world matrices: vertex blending, unsupported
    // Clients set the same matrix over and over; only a change costs anything.
    if (!memcmp(slot, m, sizeof(*m))) return D3D_OK;
    *slot = *m;
    Dirty(bits);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *m)
{
    if (!m) return D3DERR_INVALIDCALL;
    if (state == D3DTS_WORLD) *m = m_state.world;
    else if (state == D3DTS_VIEW) *m = m_state.view;
    else if (state == D3DTS_PROJECTION) *m = m_state.proj;
    else if (state >= D3DTS_TEXTURE0 && state <= D3DTS_TEXTURE7) *m = m_state.tex[state - D3DTS_TEXTURE0];
    else MatrixIdentity(m);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::MultiplyTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m)
{
    if (!m) return D3DERR_INVALIDCALL;
    D3DMATRIX cur, out;
    GetTransform(state, &cur);
    MatrixMultiply(&out, *m, cur);
    return SetTransform(state, &out);
}

HRESULT STDMETHODCALLTYPE Device::SetViewport(const D3DVIEWPORT9 *vp)
{
    if (!vp) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordViewport(*vp));
    if (!memcmp(&m_state.viewport, vp, sizeof(*vp))) return D3D_OK;
    m_state.viewport = *vp;
    Dirty(D_VIEWPORT | D_TRANSFORM);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetViewport(D3DVIEWPORT9 *vp)
{
    if (!vp) return D3DERR_INVALIDCALL;
    *vp = m_state.viewport;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetMaterial(const D3DMATERIAL9 *m)
{
    if (!m) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordMaterial(*m));
    m_state.material = *m;
    Dirty(D_FIXED);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetMaterial(D3DMATERIAL9 *m)
{
    if (!m) return D3DERR_INVALIDCALL;
    *m = m_state.material;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetLight(DWORD index, const D3DLIGHT9 *light)
{
    if (!light) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordLight(index, *light));
    LightSlot *slot = m_state.Light(index, true);
    if (!slot) return D3DERR_INVALIDCALL;
    slot->light = *light;
    Dirty(D_LIGHTS | D_FIXED);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetLight(DWORD index, D3DLIGHT9 *light)
{
    LightSlot *slot = m_state.Light(index, false);
    if (!light || !slot) return D3DERR_INVALIDCALL;
    *light = slot->light;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::LightEnable(DWORD index, BOOL enable)
{
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordLightEnable(index, enable));
    LightSlot *slot = m_state.Light(index, true);
    if (!slot) return D3DERR_INVALIDCALL;
    slot->enabled = enable != FALSE;
    Dirty(D_LIGHTS | D_FIXED);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetLightEnable(DWORD index, BOOL *enable)
{
    LightSlot *slot = m_state.Light(index, false);
    if (!enable || !slot) return D3DERR_INVALIDCALL;
    *enable = slot->enabled ? 128 : FALSE; // D3D9 reports 128 for enabled
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetClipPlane(DWORD index, const float *plane)
{
    if (!plane || index >= 6) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordClipPlane(index, plane));
    memcpy(m_state.clip[index], plane, sizeof(float) * 4);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetClipPlane(DWORD index, float *plane)
{
    if (!plane || index >= 6) return D3DERR_INVALIDCALL;
    memcpy(plane, m_state.clip[index], sizeof(float) * 4);
    return D3D_OK;
}

void Device::DirtyRenderState(D3DRENDERSTATETYPE s)
{
    switch (s) {
    case D3DRS_ALPHABLENDENABLE: case D3DRS_SRCBLEND: case D3DRS_DESTBLEND: case D3DRS_BLENDOP:
    case D3DRS_SEPARATEALPHABLENDENABLE: case D3DRS_SRCBLENDALPHA: case D3DRS_DESTBLENDALPHA:
    case D3DRS_BLENDOPALPHA: case D3DRS_COLORWRITEENABLE: case D3DRS_BLENDFACTOR:
        Dirty(D_BLEND); break;
    case D3DRS_ZENABLE: case D3DRS_ZWRITEENABLE: case D3DRS_ZFUNC: case D3DRS_STENCILENABLE:
    case D3DRS_STENCILFAIL: case D3DRS_STENCILZFAIL: case D3DRS_STENCILPASS: case D3DRS_STENCILFUNC:
    case D3DRS_STENCILREF: case D3DRS_STENCILMASK: case D3DRS_STENCILWRITEMASK: case D3DRS_TWOSIDEDSTENCILMODE:
    case D3DRS_CCW_STENCILFAIL: case D3DRS_CCW_STENCILZFAIL: case D3DRS_CCW_STENCILPASS: case D3DRS_CCW_STENCILFUNC:
        Dirty(D_DEPTH); break;
    case D3DRS_CULLMODE: case D3DRS_FILLMODE: case D3DRS_DEPTHBIAS: case D3DRS_SLOPESCALEDEPTHBIAS:
        Dirty(D_RASTER); break;
    case D3DRS_SCISSORTESTENABLE:
        Dirty(D_SCISSOR); break;
    case D3DRS_ALPHATESTENABLE: case D3DRS_ALPHAREF: case D3DRS_ALPHAFUNC: case D3DRS_TEXTUREFACTOR:
    case D3DRS_FOGCOLOR:
        Dirty(D_PIXEL); break;
    case D3DRS_FOGENABLE: case D3DRS_FOGTABLEMODE: case D3DRS_FOGVERTEXMODE: case D3DRS_FOGSTART:
    case D3DRS_FOGEND: case D3DRS_FOGDENSITY: case D3DRS_SPECULARENABLE:
        Dirty(D_PIXEL | D_FIXED); break;
    case D3DRS_LIGHTING:
        Dirty(D_FIXED | D_LIGHTS); break;
    case D3DRS_AMBIENT: case D3DRS_COLORVERTEX: case D3DRS_LOCALVIEWER: case D3DRS_NORMALIZENORMALS:
    case D3DRS_DIFFUSEMATERIALSOURCE: case D3DRS_SPECULARMATERIALSOURCE: case D3DRS_AMBIENTMATERIALSOURCE:
    case D3DRS_EMISSIVEMATERIALSOURCE: case D3DRS_RANGEFOGENABLE:
        Dirty(D_FIXED); break;
    case D3DRS_POINTSIZE: case D3DRS_POINTSIZE_MIN: case D3DRS_POINTSIZE_MAX:
        Dirty(D_TRANSFORM); break;
    case D3DRS_CLIPPLANEENABLE:
        if (m_state.rs[s]) RLOG_WARN_ONCE("user clip planes are not supported");
        break;
    case D3DRS_VERTEXBLEND:
        if (m_state.rs[s]) RLOG_WARN_ONCE("vertex blending is not supported");
        break;
    case D3DRS_POINTSPRITEENABLE:
        if (m_state.rs[s]) RLOG_WARN_ONCE("point sprites are not supported");
        break;
    default:
        break;
    }
}

HRESULT STDMETHODCALLTYPE Device::SetRenderState(D3DRENDERSTATETYPE state, DWORD value)
{
    if ((UINT)state >= kRenderStates) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordRenderState(state, value));
    if (m_state.rs[state] == value) return D3D_OK;
    m_state.rs[state] = value;
    DirtyRenderState(state);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetRenderState(D3DRENDERSTATETYPE state, DWORD *value)
{
    if (!value || (UINT)state >= kRenderStates) return D3DERR_INVALIDCALL;
    *value = m_state.rs[state];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateStateBlock(D3DSTATEBLOCKTYPE type, IDirect3DStateBlock9 **sb)
{
    if (!sb || (type != D3DSBT_ALL && type != D3DSBT_PIXELSTATE && type != D3DSBT_VERTEXSTATE)) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    StateBlock *b = new StateBlock(this, type, false);
    AddRef();
    *sb = b;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::BeginStateBlock()
{
    ScopedLock lock(this);
    if (m_recording) return D3DERR_INVALIDCALL;
    m_recording = new StateBlock(this, D3DSBT_ALL, true);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::EndStateBlock(IDirect3DStateBlock9 **sb)
{
    if (!sb) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    if (!m_recording) return D3DERR_INVALIDCALL;
    *sb = m_recording;
    m_recording = nullptr;
    AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetClipStatus(const D3DCLIPSTATUS9 *status) { (void)status; return D3D_OK; }

HRESULT STDMETHODCALLTYPE Device::GetClipStatus(D3DCLIPSTATUS9 *status)
{
    if (!status) return D3DERR_INVALIDCALL;
    memset(status, 0, sizeof(*status));
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetTexture(DWORD stage, IDirect3DBaseTexture9 **tex)
{
    int idx = SamplerIndex(stage);
    if (!tex || idx < 0) return D3DERR_INVALIDCALL;
    *tex = m_state.textures[idx];
    if (*tex) (*tex)->AddRef();
    return D3D_OK;
}

void Device::SetTextureBinding(DWORD idx, IDirect3DBaseTexture9 *tex)
{
    IDirect3DBaseTexture9 *&slot = m_state.textures[idx];
    if (slot == tex) return;
    if (tex) GetTextureBase(tex)->AddRefPrivate();
    if (slot) GetTextureBase(slot)->ReleasePrivate();
    slot = tex;
    if (idx < kStages) {
        Dirty(D_TEXTURES | D_PIXEL);
        m_dirtyTextureMask |= 1u << idx;
    }
}

HRESULT STDMETHODCALLTYPE Device::SetTexture(DWORD stage, IDirect3DBaseTexture9 *tex)
{
    int idx = SamplerIndex(stage);
    if (idx < 0) return D3DERR_INVALIDCALL;
    if (tex && !GetTextureBase(tex)) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordTexture(idx, tex));
    SetTextureBinding(idx, tex);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD *value)
{
    if (!value || stage >= kStages || (UINT)type >= kStageStates) return D3DERR_INVALIDCALL;
    *value = m_state.tss[stage][type];
    return D3D_OK;
}

void Device::DirtyStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type)
{
    (void)stage;
    switch (type) {
    case D3DTSS_TEXCOORDINDEX: case D3DTSS_TEXTURETRANSFORMFLAGS:
        Dirty(D_FIXED | D_PIXEL); break;
    case D3DTSS_BUMPENVMAT00: case D3DTSS_BUMPENVMAT01: case D3DTSS_BUMPENVMAT10: case D3DTSS_BUMPENVMAT11:
    case D3DTSS_BUMPENVLSCALE: case D3DTSS_BUMPENVLOFFSET:
        break;
    default:
        Dirty(D_PIXEL); break;
    }
}

HRESULT STDMETHODCALLTYPE Device::SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value)
{
    if (stage >= kStages || (UINT)type >= kStageStates) return D3D_OK; // D3D9 ignores out-of-range stages
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordStageState(stage, type, value));
    if (m_state.tss[stage][type] == value) return D3D_OK;
    m_state.tss[stage][type] = value;
    DirtyStageState(stage, type);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD *value)
{
    int idx = SamplerIndex(sampler);
    if (!value || idx < 0 || (UINT)type >= kSamplerStates) return D3DERR_INVALIDCALL;
    *value = m_state.samp[idx][type];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value)
{
    int idx = SamplerIndex(sampler);
    if (idx < 0 || (UINT)type >= kSamplerStates) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordSamplerState(idx, type, value));
    if (m_state.samp[idx][type] == value) return D3D_OK;
    m_state.samp[idx][type] = value;
    if ((UINT)idx < kStages) {
        Dirty(D_SAMPLERS);
        m_dirtySamplerMask |= 1u << idx;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::ValidateDevice(DWORD *passes)
{
    if (passes) *passes = 1;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetPaletteEntries(UINT palette, const PALETTEENTRY *entries) { (void)palette; (void)entries; return D3D_OK; }

HRESULT STDMETHODCALLTYPE Device::GetPaletteEntries(UINT palette, PALETTEENTRY *entries)
{
    (void)palette;
    if (!entries) return D3DERR_INVALIDCALL;
    memset(entries, 0, sizeof(PALETTEENTRY) * 256);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetCurrentTexturePalette(UINT palette) { m_texturePalette = palette; return D3D_OK; }

HRESULT STDMETHODCALLTYPE Device::GetCurrentTexturePalette(UINT *palette)
{
    if (!palette) return D3DERR_INVALIDCALL;
    *palette = m_texturePalette;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetScissorRect(const RECT *rect)
{
    if (!rect) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordScissor(*rect));
    m_state.scissor = *rect;
    Dirty(D_SCISSOR);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetScissorRect(RECT *rect)
{
    if (!rect) return D3DERR_INVALIDCALL;
    *rect = m_state.scissor;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetSoftwareVertexProcessing(BOOL software) { m_softwareVP = software; return D3D_OK; }
BOOL STDMETHODCALLTYPE Device::GetSoftwareVertexProcessing() { return m_softwareVP; }
HRESULT STDMETHODCALLTYPE Device::SetNPatchMode(float segments) { m_npatch = segments; return D3D_OK; }
float STDMETHODCALLTYPE Device::GetNPatchMode() { return m_npatch; }

HRESULT STDMETHODCALLTYPE Device::CreateVertexDeclaration(const D3DVERTEXELEMENT9 *elements, IDirect3DVertexDeclaration9 **decl)
{
    if (!elements || !decl) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    *decl = new VertexDeclaration(this, elements, 0);
    AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetVertexDeclaration(IDirect3DVertexDeclaration9 *declIface)
{
    ScopedLock lock(this);
    VertexDeclaration *decl = static_cast<VertexDeclaration *>(declIface);
    RECORD_OR_APPLY(RecordDecl(decl));
    if (decl == m_state.decl) return D3D_OK;
    if (decl) decl->AddRefPrivate();
    if (m_state.decl) m_state.decl->ReleasePrivate();
    m_state.decl = decl;
    m_state.fvf = decl ? decl->Fvf() : 0;
    Dirty(D_LAYOUT);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetVertexDeclaration(IDirect3DVertexDeclaration9 **decl)
{
    if (!decl) return D3DERR_INVALIDCALL;
    *decl = m_state.decl;
    if (*decl) (*decl)->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetFVF(DWORD fvf)
{
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordFVF(fvf));
    if (fvf == m_state.fvf && !m_state.decl) return D3D_OK;
    if (m_state.decl) { m_state.decl->ReleasePrivate(); m_state.decl = nullptr; }
    m_state.fvf = fvf;
    Dirty(D_LAYOUT);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetFVF(DWORD *fvf)
{
    if (!fvf) return D3DERR_INVALIDCALL;
    *fvf = m_state.fvf;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateVertexShader(const DWORD *code, IDirect3DVertexShader9 **shader)
{
    if (!code || !shader) return D3DERR_INVALIDCALL;
    RLOG_WARN_ONCE("the client created a vertex shader; ROMetal draws fixed-function only");
    *shader = new VertexShader(this, code);
    AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetVertexShader(IDirect3DVertexShader9 *shaderIface)
{
    ScopedLock lock(this);
    VertexShader *vs = static_cast<VertexShader *>(shaderIface);
    RECORD_OR_APPLY(RecordVS(vs));
    if (vs == m_state.vs) return D3D_OK;
    if (vs) vs->AddRefPrivate();
    if (m_state.vs) m_state.vs->ReleasePrivate();
    m_state.vs = vs;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetVertexShader(IDirect3DVertexShader9 **shader)
{
    if (!shader) return D3DERR_INVALIDCALL;
    *shader = m_state.vs;
    if (*shader) (*shader)->AddRef();
    return D3D_OK;
}

#define CONSTANT_ACCESSORS(Name, Type, Field, Limit, Width, Record)                                   \
    HRESULT STDMETHODCALLTYPE Device::Set##Name(UINT reg, const Type *data, UINT count) {             \
        if (!data || reg + count > Limit) return D3DERR_INVALIDCALL;                                  \
        ScopedLock lock(this);                                                                        \
        RECORD_OR_APPLY(Record(reg, data, count));                                                    \
        memcpy(&m_state.Field[reg], data, sizeof(Type) * Width * count);                              \
        return D3D_OK;                                                                                \
    }                                                                                                 \
    HRESULT STDMETHODCALLTYPE Device::Get##Name(UINT reg, Type *data, UINT count) {                   \
        if (!data || reg + count > Limit) return D3DERR_INVALIDCALL;                                  \
        memcpy(data, &m_state.Field[reg], sizeof(Type) * Width * count);                              \
        return D3D_OK;                                                                                \
    }

CONSTANT_ACCESSORS(VertexShaderConstantF, float, vsF, kVsConstants, 4, RecordVsF)
CONSTANT_ACCESSORS(VertexShaderConstantI, int, vsI, 16, 4, RecordVsI)
CONSTANT_ACCESSORS(VertexShaderConstantB, BOOL, vsB, 16, 1, RecordVsB)
CONSTANT_ACCESSORS(PixelShaderConstantF, float, psF, kPsConstants, 4, RecordPsF)
CONSTANT_ACCESSORS(PixelShaderConstantI, int, psI, 16, 4, RecordPsI)
CONSTANT_ACCESSORS(PixelShaderConstantB, BOOL, psB, 16, 1, RecordPsB)

HRESULT STDMETHODCALLTYPE Device::SetStreamSource(UINT stream, IDirect3DVertexBuffer9 *vbIface, UINT offset, UINT stride)
{
    if (stream >= kStreams) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    VertexBuffer *vb = static_cast<VertexBuffer *>(vbIface);
    RECORD_OR_APPLY(RecordStream(stream, vb, offset, stride));
    if (vb != m_state.streams[stream]) {
        if (vb) vb->AddRefPrivate();
        if (m_state.streams[stream]) m_state.streams[stream]->ReleasePrivate();
        m_state.streams[stream] = vb;
    }
    if (stream == 0 && stride != m_state.streamStride[0]) Dirty(D_LAYOUT);
    m_state.streamOffset[stream] = offset;
    m_state.streamStride[stream] = stride;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetStreamSource(UINT stream, IDirect3DVertexBuffer9 **vb, UINT *offset, UINT *stride)
{
    if (stream >= kStreams || !vb || !offset || !stride) return D3DERR_INVALIDCALL;
    *vb = m_state.streams[stream];
    if (*vb) (*vb)->AddRef();
    *offset = m_state.streamOffset[stream];
    *stride = m_state.streamStride[stream];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetStreamSourceFreq(UINT stream, UINT divider)
{
    if (stream >= kStreams) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    RECORD_OR_APPLY(RecordStreamFreq(stream, divider));
    if (divider != 1) RLOG_WARN_ONCE("instancing (SetStreamSourceFreq) is not supported");
    m_state.streamFreq[stream] = divider;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetStreamSourceFreq(UINT stream, UINT *divider)
{
    if (stream >= kStreams || !divider) return D3DERR_INVALIDCALL;
    *divider = m_state.streamFreq[stream];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetIndices(IDirect3DIndexBuffer9 *ibIface)
{
    ScopedLock lock(this);
    IndexBuffer *ib = static_cast<IndexBuffer *>(ibIface);
    RECORD_OR_APPLY(RecordIndices(ib));
    if (ib == m_state.indices) return D3D_OK;
    if (ib) ib->AddRefPrivate();
    if (m_state.indices) m_state.indices->ReleasePrivate();
    m_state.indices = ib;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetIndices(IDirect3DIndexBuffer9 **ib)
{
    if (!ib) return D3DERR_INVALIDCALL;
    *ib = m_state.indices;
    if (*ib) (*ib)->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreatePixelShader(const DWORD *code, IDirect3DPixelShader9 **shader)
{
    if (!code || !shader) return D3DERR_INVALIDCALL;
    RLOG_WARN_ONCE("the client created a pixel shader; ROMetal draws fixed-function only");
    *shader = new PixelShader(this, code);
    AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetPixelShader(IDirect3DPixelShader9 *shaderIface)
{
    ScopedLock lock(this);
    PixelShader *ps = static_cast<PixelShader *>(shaderIface);
    RECORD_OR_APPLY(RecordPS(ps));
    if (ps == m_state.ps) return D3D_OK;
    if (ps) ps->AddRefPrivate();
    if (m_state.ps) m_state.ps->ReleasePrivate();
    m_state.ps = ps;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetPixelShader(IDirect3DPixelShader9 **shader)
{
    if (!shader) return D3DERR_INVALIDCALL;
    *shader = m_state.ps;
    if (*shader) (*shader)->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::DrawRectPatch(UINT handle, const float *segments, const D3DRECTPATCH_INFO *info)
{
    (void)handle; (void)segments; (void)info;
    ROMTL_STUB();
    return D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::DrawTriPatch(UINT handle, const float *segments, const D3DTRIPATCH_INFO *info)
{
    (void)handle; (void)segments; (void)info;
    ROMTL_STUB();
    return D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE Device::DeletePatch(UINT handle) { (void)handle; return D3D_OK; }

HRESULT STDMETHODCALLTYPE Device::CreateQuery(D3DQUERYTYPE type, IDirect3DQuery9 **query)
{
    if (type != D3DQUERYTYPE_EVENT) {
        RLOG_INFO("query type %u is not available", type);
        return D3DERR_NOTAVAILABLE;
    }
    if (!query) return D3D_OK;
    *query = new Query(this, type);
    AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::ProcessVertices(UINT srcStart, UINT dstIndex, UINT count, IDirect3DVertexBuffer9 *dst,
                                                  IDirect3DVertexDeclaration9 *decl, DWORD flags)
{
    (void)srcStart; (void)dstIndex; (void)count; (void)dst; (void)decl; (void)flags;
    ROMTL_STUB();
    return D3D_OK;
}

// ---- support for resources ------------------------------------------------------------

void Device::FlushAndWait()
{
    m_stream.Submit(ROMTL_SUBMIT_COMMIT | ROMTL_SUBMIT_WAIT);
}

void Device::OnTextureDestroyed(uint32_t gpuId)
{
    for (UINT i = 0; i < kStages; ++i) if (m_sentTexture[i] == gpuId) m_sentTexture[i] = UINT32_MAX;
    if (m_sentColorId == gpuId) m_sentColorId = UINT32_MAX;
    if (m_sentDepthId == gpuId) m_sentDepthId = UINT32_MAX;
}

void Device::OnBufferDestroyed(uint32_t gpuId)
{
    if (m_sentVb == gpuId) m_sentVb = UINT32_MAX;
    if (m_sentIb == gpuId) m_sentIb = UINT32_MAX;
}

// ---- translating state ------------------------------------------------------------------

const VertexLayout *Device::CurrentLayout()
{
    if (m_state.decl) return &m_state.decl->Layout();
    if (!m_state.fvf) return nullptr;
    // A few recent FVFs, since clients alternate between a handful of them.
    for (UINT i = 0; i < kLayoutCache; ++i)
        if (m_layoutCache[i].valid && m_layoutCache[i].fvf == m_state.fvf) return &m_layoutCache[i].layout;
    LayoutCacheEntry &e = m_layoutCache[m_layoutCacheNext];
    m_layoutCacheNext = (m_layoutCacheNext + 1) % kLayoutCache;
    e.valid = true;
    e.fvf = m_state.fvf;
    LayoutFromFVF(m_state.fvf, &e.layout);
    return &e.layout;
}

void Device::EmitTargets()
{
    uint32_t color = m_rt[0] ? m_rt[0]->GpuId() : 0;
    uint32_t depth = m_ds ? m_ds->GpuId() : 0;
    m_dirty &= ~D_TARGETS;
    if (color == m_sentColorId && depth == m_sentDepthId) return;
    romtl_cmd_set_targets *c = m_stream.Cmd<romtl_cmd_set_targets>(ROMTL_OP_SET_TARGETS);
    c->color_id = color;
    c->depth_id = depth;
    m_sentColorId = color;
    m_sentDepthId = depth;
}

// A render target without an alpha channel reads destination alpha as one,
// whatever was written: D3D9 drops alpha writes to X8R8G8B8, and the client's
// glow and aura effects blend against it. ROMetal stores those targets as
// BGRA8 with whatever alpha the draws wrote, so the factors that read it are
// folded here instead, as DXVK does.
static DWORD FoldDestAlpha(DWORD factor, bool targetHasAlpha)
{
    if (targetHasAlpha) return factor;
    if (factor == D3DBLEND_DESTALPHA) return D3DBLEND_ONE;
    if (factor == D3DBLEND_INVDESTALPHA) return D3DBLEND_ZERO;
    return factor;
}

static bool FormatHasAlpha(D3DFORMAT f)
{
    switch ((DWORD)f) {
    case D3DFMT_X8R8G8B8: case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_X4R4G4B4:
    case D3DFMT_X8B8G8R8:
        return false;
    default:
        return true;
    }
}

void Device::EmitBlend()
{
    const DWORD *rs = m_state.rs;
    bool alpha = !m_rt[0] || FormatHasAlpha(m_rt[0]->Desc().Format);
    romtl_cmd_set_blend *c = m_stream.Cmd<romtl_cmd_set_blend>(ROMTL_OP_SET_BLEND);
    c->enable = rs[D3DRS_ALPHABLENDENABLE] ? 1 : 0;
    DWORD src = rs[D3DRS_SRCBLEND], dst = rs[D3DRS_DESTBLEND];
    // The two "both" factors set source and destination at once.
    if (src == D3DBLEND_BOTHSRCALPHA) { src = D3DBLEND_SRCALPHA; dst = D3DBLEND_INVSRCALPHA; }
    else if (src == D3DBLEND_BOTHINVSRCALPHA) { src = D3DBLEND_INVSRCALPHA; dst = D3DBLEND_SRCALPHA; }
    c->src_rgb = src;
    c->dst_rgb = dst;
    c->op_rgb = rs[D3DRS_BLENDOP];
    if (rs[D3DRS_SEPARATEALPHABLENDENABLE]) {
        DWORD sa = rs[D3DRS_SRCBLENDALPHA], da = rs[D3DRS_DESTBLENDALPHA];
        if (sa == D3DBLEND_BOTHSRCALPHA) { sa = D3DBLEND_SRCALPHA; da = D3DBLEND_INVSRCALPHA; }
        else if (sa == D3DBLEND_BOTHINVSRCALPHA) { sa = D3DBLEND_INVSRCALPHA; da = D3DBLEND_SRCALPHA; }
        c->src_alpha = sa;
        c->dst_alpha = da;
        c->op_alpha = rs[D3DRS_BLENDOPALPHA];
    } else {
        c->src_alpha = src;
        c->dst_alpha = dst;
        c->op_alpha = rs[D3DRS_BLENDOP];
    }
    c->src_rgb = FoldDestAlpha(c->src_rgb, alpha);
    c->dst_rgb = FoldDestAlpha(c->dst_rgb, alpha);
    c->src_alpha = FoldDestAlpha(c->src_alpha, alpha);
    c->dst_alpha = FoldDestAlpha(c->dst_alpha, alpha);
    c->write_mask = rs[D3DRS_COLORWRITEENABLE] & 0xf;
    c->blend_factor = rs[D3DRS_BLENDFACTOR];
}

void Device::EmitDepthStencil()
{
    const DWORD *rs = m_state.rs;
    romtl_cmd_set_depth_stencil *c = m_stream.Cmd<romtl_cmd_set_depth_stencil>(ROMTL_OP_SET_DEPTH_STENCIL);
    c->depth_enable = rs[D3DRS_ZENABLE] != D3DZB_FALSE;
    c->depth_write = rs[D3DRS_ZWRITEENABLE] ? 1 : 0;
    c->depth_func = rs[D3DRS_ZFUNC];
    c->stencil_enable = rs[D3DRS_STENCILENABLE] ? 1 : 0;
    c->two_sided = rs[D3DRS_TWOSIDEDSTENCILMODE] ? 1 : 0;
    c->stencil_ref = rs[D3DRS_STENCILREF] & 0xff;
    c->stencil_read_mask = rs[D3DRS_STENCILMASK] & 0xff;
    c->stencil_write_mask = rs[D3DRS_STENCILWRITEMASK] & 0xff;
    c->front_func = rs[D3DRS_STENCILFUNC];
    c->front_fail = rs[D3DRS_STENCILFAIL];
    c->front_depth_fail = rs[D3DRS_STENCILZFAIL];
    c->front_pass = rs[D3DRS_STENCILPASS];
    c->back_func = rs[D3DRS_CCW_STENCILFUNC];
    c->back_fail = rs[D3DRS_CCW_STENCILFAIL];
    c->back_depth_fail = rs[D3DRS_CCW_STENCILZFAIL];
    c->back_pass = rs[D3DRS_CCW_STENCILPASS];
}

void Device::EmitRaster()
{
    const DWORD *rs = m_state.rs;
    romtl_cmd_set_raster *c = m_stream.Cmd<romtl_cmd_set_raster>(ROMTL_OP_SET_RASTER);
    switch (rs[D3DRS_CULLMODE]) {
    case D3DCULL_CW: c->cull = ROMTL_CULL_CW; break;
    case D3DCULL_CCW: c->cull = ROMTL_CULL_CCW; break;
    default: c->cull = ROMTL_CULL_NONE; break;
    }
    c->wireframe = rs[D3DRS_FILLMODE] == D3DFILL_WIREFRAME;
    // D3D9's depth bias is in depth-buffer units; Metal's in units of the
    // smallest resolvable difference, which is what 2^-24 is for the 24-bit
    // formats clients ask for, and 2^-16 for D16.
    float scale = (m_ds && m_ds->Desc().Format == D3DFMT_D16) ? 65535.0f : 16777215.0f;
    c->depth_bias = DwordToFloat(rs[D3DRS_DEPTHBIAS]) * scale;
    c->slope_scale_bias = DwordToFloat(rs[D3DRS_SLOPESCALEDEPTHBIAS]);
}

void Device::EmitViewport()
{
    const D3DVIEWPORT9 &vp = m_state.viewport;
    romtl_cmd_set_viewport *c = m_stream.Cmd<romtl_cmd_set_viewport>(ROMTL_OP_SET_VIEWPORT);
    c->x = (float)vp.X;
    c->y = (float)vp.Y;
    c->width = (float)vp.Width;
    c->height = (float)vp.Height;
    c->min_z = vp.MinZ;
    c->max_z = vp.MaxZ;
}

void Device::EmitScissor()
{
    romtl_cmd_set_scissor *c = m_stream.Cmd<romtl_cmd_set_scissor>(ROMTL_OP_SET_SCISSOR);
    if (m_state.rs[D3DRS_SCISSORTESTENABLE]) {
        c->left = m_state.scissor.left;
        c->top = m_state.scissor.top;
        c->right = m_state.scissor.right;
        c->bottom = m_state.scissor.bottom;
    } else {
        c->left = 0;
        c->top = 0;
        c->right = 0x7fffffff;
        c->bottom = 0x7fffffff;
    }
}

// A stage whose operation reads a texture that is not there passes the
// current colour through instead, as Windows drivers do (Wine's FFP encodes
// the same rule). Untextured UI quads drawn with the default MODULATE
// therefore come out in their vertex colour rather than black.
static bool ReadsMissingTexture(DWORD op, DWORD arg0, DWORD arg1, DWORD arg2)
{
    if (op == D3DTOP_DISABLE) return false;
    if ((arg1 & D3DTA_SELECTMASK) == D3DTA_TEXTURE && op != D3DTOP_SELECTARG2) return true;
    if ((arg2 & D3DTA_SELECTMASK) == D3DTA_TEXTURE && op != D3DTOP_SELECTARG1) return true;
    if ((arg0 & D3DTA_SELECTMASK) == D3DTA_TEXTURE && (op == D3DTOP_MULTIPLYADD || op == D3DTOP_LERP)) return true;
    return false;
}

static uint32_t StageTextureId(IDirect3DBaseTexture9 *tex)
{
    TextureBase *t = GetTextureBase(tex);
    if (!t || t->ResType() != D3DRTYPE_TEXTURE) return 0;
    return t->GpuId();
}

void Device::EmitTextures()
{
    for (UINT s = 0; s < kStages; ++s) {
        if (!(m_dirtyTextureMask & (1u << s))) continue;
        uint32_t id = StageTextureId(m_state.textures[s]);
        if (id == m_sentTexture[s]) continue;
        romtl_cmd_set_texture *c = m_stream.Cmd<romtl_cmd_set_texture>(ROMTL_OP_SET_TEXTURE);
        c->stage = s;
        c->id = id;
        m_sentTexture[s] = id;
    }
    m_dirtyTextureMask = 0;
}

void Device::EmitSamplers()
{
    for (UINT s = 0; s < kStages; ++s) {
        if (!(m_dirtySamplerMask & (1u << s))) continue;
        const DWORD *t = m_state.samp[s];
        romtl_cmd_set_sampler *c = m_stream.Cmd<romtl_cmd_set_sampler>(ROMTL_OP_SET_SAMPLER);
        c->stage = s;
        c->min_filter = t[D3DSAMP_MINFILTER];
        c->mag_filter = t[D3DSAMP_MAGFILTER];
        c->mip_filter = t[D3DSAMP_MIPFILTER];
        c->address_u = t[D3DSAMP_ADDRESSU];
        c->address_v = t[D3DSAMP_ADDRESSV];
        c->address_w = t[D3DSAMP_ADDRESSW];
        c->max_anisotropy = t[D3DSAMP_MAXANISOTROPY];
        c->border_color = t[D3DSAMP_BORDERCOLOR];
        c->lod_bias = DwordToFloat(t[D3DSAMP_MIPMAPLODBIAS]);
        c->max_mip_level = t[D3DSAMP_MAXMIPLEVEL];
    }
    m_dirtySamplerMask = 0;
}

void Device::EmitTransform()
{
    romtl_vs_transform x;
    memset(&x, 0, sizeof(x));
    if (!m_layoutRhw) {
        D3DMATRIX wv, wvp;
        MatrixMultiply(&wv, m_state.world, m_state.view);
        MatrixMultiply(&wvp, wv, m_state.proj);
        memcpy(x.world_view_proj, &wvp, sizeof(wvp));
        memcpy(x.world_view, &wv, sizeof(wv));
        NormalMatrix(x.normal_matrix, wv);
    }
    const D3DVIEWPORT9 &vp = m_state.viewport;
    x.viewport[0] = (float)vp.X;
    x.viewport[1] = (float)vp.Y;
    x.viewport[2] = vp.Width ? (float)vp.Width : 1.0f;
    x.viewport[3] = vp.Height ? (float)vp.Height : 1.0f;
    x.depth_range[0] = vp.MinZ;
    x.depth_range[1] = vp.MaxZ;
    x.depth_range[2] = vp.MaxZ != vp.MinZ ? 1.0f / (vp.MaxZ - vp.MinZ) : 0.0f;
    x.point_size[0] = DwordToFloat(m_state.rs[D3DRS_POINTSIZE]);
    x.point_size[1] = DwordToFloat(m_state.rs[D3DRS_POINTSIZE_MIN]);
    x.point_size[2] = DwordToFloat(m_state.rs[D3DRS_POINTSIZE_MAX]);
    x.flags = m_layoutRhw ? ROMTL_XF_RHW : 0;
    if (m_xfSent && !memcmp(&x, &m_xf, sizeof(x))) return;
    m_xf = x;
    m_xfSent = true;
    romtl_cmd_set_vs_transform *c = m_stream.Cmd<romtl_cmd_set_vs_transform>(ROMTL_OP_SET_VS_TRANSFORM);
    c->data = x;
}

// Which fog the vertex and pixel shaders have to produce, by D3D9's rules.
static void FogMode(const DWORD *rs, bool rhw, uint32_t *mode, uint32_t *formula)
{
    *mode = ROMTL_FOG_NONE;
    *formula = 0;
    if (!rs[D3DRS_FOGENABLE]) return;
    if (rs[D3DRS_FOGTABLEMODE] != D3DFOG_NONE) {
        *mode = ROMTL_FOG_TABLE;
        *formula = rs[D3DRS_FOGTABLEMODE];
    } else if (rs[D3DRS_FOGVERTEXMODE] != D3DFOG_NONE && !rhw) {
        *mode = ROMTL_FOG_VERTEX;
        *formula = rs[D3DRS_FOGVERTEXMODE];
    } else {
        // No fog formula, or pre-transformed vertices: the client computed
        // the fog factor itself and put it in the specular alpha.
        *mode = ROMTL_FOG_SPECULAR;
    }
}

static void FogParams(const DWORD *rs, float out[4])
{
    float start = DwordToFloat(rs[D3DRS_FOGSTART]), end = DwordToFloat(rs[D3DRS_FOGEND]);
    out[0] = start;
    out[1] = end;
    out[2] = DwordToFloat(rs[D3DRS_FOGDENSITY]);
    out[3] = end != start ? 1.0f / (end - start) : 0.0f;
}

void Device::EmitFixed(UINT stride)
{
    const VertexLayout *L = CurrentLayout();
    const DWORD *rs = m_state.rs;
    romtl_vs_fixed f;
    memset(&f, 0, sizeof(f));

    f.stride = stride;
    f.position_type = L->positionType; f.position_offset = L->positionOffset;
    f.normal_type = L->normalType;     f.normal_offset = L->normalOffset;
    f.diffuse_type = L->diffuseType;   f.diffuse_offset = L->diffuseOffset;
    f.specular_type = L->specularType; f.specular_offset = L->specularOffset;
    f.psize_type = L->psizeType;       f.psize_offset = L->psizeOffset;
    for (UINT i = 0; i < 8; ++i) {
        f.texcoord_type[i] = L->texType[i];
        f.texcoord_offset[i] = L->texOffset[i];
    }
    for (UINT s = 0; s < kStages; ++s) {
        DWORD tci = m_state.tss[s][D3DTSS_TEXCOORDINDEX];
        f.stage_texcoord_index[s] = tci & 0xffff;
        switch (tci & 0xffff0000) {
        case D3DTSS_TCI_CAMERASPACENORMAL: f.stage_texgen[s] = ROMTL_TCG_CAMERANORMAL; break;
        case D3DTSS_TCI_CAMERASPACEPOSITION: f.stage_texgen[s] = ROMTL_TCG_CAMERAPOS; break;
        case D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR: f.stage_texgen[s] = ROMTL_TCG_REFLECTION; break;
        case D3DTSS_TCI_SPHEREMAP: f.stage_texgen[s] = ROMTL_TCG_SPHEREMAP; break;
        default: f.stage_texgen[s] = ROMTL_TCG_PASSTHRU; break;
        }
        DWORD ttf = m_state.tss[s][D3DTSS_TEXTURETRANSFORMFLAGS];
        // Pre-transformed vertices skip texture transforms; the projection
        // flag still applies, and the pixel shader handles it.
        if (!L->rhw && (ttf & 0xff)) {
            f.stage_transform[s] = ttf & 0x1ff;
            memcpy(f.tex_matrix[s], &m_state.tex[s], sizeof(D3DMATRIX));
        }
    }

    bool lighting = rs[D3DRS_LIGHTING] && !L->rhw;
    f.lighting = lighting;
    if (lighting) {
        ColorValueToFloat4(m_state.material.Diffuse, f.material_diffuse);
        ColorValueToFloat4(m_state.material.Ambient, f.material_ambient);
        ColorValueToFloat4(m_state.material.Specular, f.material_specular);
        f.material_specular[3] = m_state.material.Power;
        ColorValueToFloat4(m_state.material.Emissive, f.material_emissive);
        ColorToFloat4(rs[D3DRS_AMBIENT], f.global_ambient);
        UINT n = 0;
        for (UINT i = 0; i < m_state.lightCount && n < ROMTL_MAX_LIGHTS; ++i)
            if (m_state.lightSet[i] && m_state.lights[i].enabled) ++n;
        f.light_count = n;
        f.specular_enable = rs[D3DRS_SPECULARENABLE] ? 1 : 0;
        f.local_viewer = rs[D3DRS_LOCALVIEWER] ? 1 : 0;
        f.normalize_normals = rs[D3DRS_NORMALIZENORMALS] ? 1 : 0;
        // COLORVERTEX only matters when the vertex has the colour it names.
        f.color_vertex = rs[D3DRS_COLORVERTEX] ? 1 : 0;
        f.diffuse_source = rs[D3DRS_DIFFUSEMATERIALSOURCE];
        f.ambient_source = rs[D3DRS_AMBIENTMATERIALSOURCE];
        f.specular_source = rs[D3DRS_SPECULARMATERIALSOURCE];
        f.emissive_source = rs[D3DRS_EMISSIVEMATERIALSOURCE];
        if (L->diffuseType == ROMTL_DECL_NONE) {
            if (f.diffuse_source == D3DMCS_COLOR1) f.diffuse_source = D3DMCS_MATERIAL;
            if (f.ambient_source == D3DMCS_COLOR1) f.ambient_source = D3DMCS_MATERIAL;
            if (f.specular_source == D3DMCS_COLOR1) f.specular_source = D3DMCS_MATERIAL;
            if (f.emissive_source == D3DMCS_COLOR1) f.emissive_source = D3DMCS_MATERIAL;
        }
        if (L->specularType == ROMTL_DECL_NONE) {
            if (f.diffuse_source == D3DMCS_COLOR2) f.diffuse_source = D3DMCS_MATERIAL;
            if (f.ambient_source == D3DMCS_COLOR2) f.ambient_source = D3DMCS_MATERIAL;
            if (f.specular_source == D3DMCS_COLOR2) f.specular_source = D3DMCS_MATERIAL;
            if (f.emissive_source == D3DMCS_COLOR2) f.emissive_source = D3DMCS_MATERIAL;
        }
    }
    FogMode(rs, L->rhw, &f.fog_mode, &f.fog_formula);
    if (f.fog_mode == ROMTL_FOG_VERTEX) {
        FogParams(rs, f.fog_params);
        f.fog_range = rs[D3DRS_RANGEFOGENABLE] ? 1 : 0;
    }

    if (m_fixedSent && !memcmp(&f, &m_fixed, sizeof(f))) return;
    m_fixed = f;
    m_fixedSent = true;
    romtl_cmd_set_vs_fixed *c = m_stream.Cmd<romtl_cmd_set_vs_fixed>(ROMTL_OP_SET_VS_FIXED);
    c->data = f;
}

void Device::EmitLights()
{
    romtl_cmd_set_vs_lights *c = m_stream.Cmd<romtl_cmd_set_vs_lights>(ROMTL_OP_SET_VS_LIGHTS);
    const D3DMATRIX &v = m_state.view;
    UINT n = 0;
    for (UINT i = 0; i < m_state.lightCount && n < ROMTL_MAX_LIGHTS; ++i) {
        if (!m_state.lightSet[i] || !m_state.lights[i].enabled) continue;
        const D3DLIGHT9 &l = m_state.lights[i].light;
        romtl_light &o = c->data.light[n++];
        ColorValueToFloat4(l.Diffuse, o.diffuse);
        ColorValueToFloat4(l.Specular, o.specular);
        ColorValueToFloat4(l.Ambient, o.ambient);
        // Lights are given in world space; the shader lights in eye space.
        const D3DVECTOR &p = l.Position, &d = l.Direction;
        o.position[0] = p.x * v._11 + p.y * v._21 + p.z * v._31 + v._41;
        o.position[1] = p.x * v._12 + p.y * v._22 + p.z * v._32 + v._42;
        o.position[2] = p.x * v._13 + p.y * v._23 + p.z * v._33 + v._43;
        float dx = d.x * v._11 + d.y * v._21 + d.z * v._31;
        float dy = d.x * v._12 + d.y * v._22 + d.z * v._32;
        float dz = d.x * v._13 + d.y * v._23 + d.z * v._33;
        float len = sqrtf(dx * dx + dy * dy + dz * dz);
        if (len > 0.0f) { dx /= len; dy /= len; dz /= len; }
        // The shader wants the direction towards the light.
        o.direction[0] = -dx; o.direction[1] = -dy; o.direction[2] = -dz;
        o.attenuation[0] = l.Attenuation0;
        o.attenuation[1] = l.Attenuation1;
        o.attenuation[2] = l.Attenuation2;
        o.attenuation[3] = l.Type == D3DLIGHT_DIRECTIONAL ? 3.0e38f : l.Range;
        o.spot[0] = cosf(l.Theta * 0.5f);
        o.spot[1] = cosf(l.Phi * 0.5f);
        o.spot[2] = l.Falloff;
        o.type = l.Type;
    }
}

void Device::EmitPixel()
{
    const DWORD *rs = m_state.rs;
    const VertexLayout *L = CurrentLayout();
    romtl_ps_constants p;
    memset(&p, 0, sizeof(p));
    bool disabled = false;
    for (UINT s = 0; s < kStages; ++s) {
        romtl_ps_stage &st = p.stage[s];
        const DWORD *t = m_state.tss[s];
        if (disabled || t[D3DTSS_COLOROP] == D3DTOP_DISABLE) {
            // Everything from the first disabled stage on is left out, so
            // state nobody reads cannot make two blocks differ.
            st.color_op = D3DTOP_DISABLE;
            disabled = true;
            continue;
        }
        ColorToFloat4(t[D3DTSS_CONSTANT], st.constant);
        st.color_op = t[D3DTSS_COLOROP];
        st.color_arg0 = t[D3DTSS_COLORARG0];
        st.color_arg1 = t[D3DTSS_COLORARG1];
        st.color_arg2 = t[D3DTSS_COLORARG2];
        st.alpha_op = t[D3DTSS_ALPHAOP];
        st.alpha_arg0 = t[D3DTSS_ALPHAARG0];
        st.alpha_arg1 = t[D3DTSS_ALPHAARG1];
        st.alpha_arg2 = t[D3DTSS_ALPHAARG2];
        st.result_temp = t[D3DTSS_RESULTARG] == D3DTA_TEMP;
        st.texture_bound = StageTextureId(m_state.textures[s]) != 0;
        if (!st.texture_bound) {
            if (ReadsMissingTexture(st.color_op, st.color_arg0, st.color_arg1, st.color_arg2)) {
                st.color_op = D3DTOP_SELECTARG1;
                st.color_arg1 = D3DTA_CURRENT;
            }
            if (ReadsMissingTexture(st.alpha_op, st.alpha_arg0, st.alpha_arg1, st.alpha_arg2)) {
                st.alpha_op = D3DTOP_SELECTARG1;
                st.alpha_arg1 = D3DTA_CURRENT;
            }
        }
        DWORD ttf = t[D3DTSS_TEXTURETRANSFORMFLAGS];
        if (ttf & D3DTTFF_PROJECTED) {
            st.projected = 1;
            UINT count = ttf & 0xff;
            if (!count) {
                UINT set = t[D3DTSS_TEXCOORDINDEX] & 0xffff;
                count = set < 8 && L ? L->texComponents[set] : 4;
            }
            st.coord_count = count;
        }
    }
    ColorToFloat4(rs[D3DRS_TEXTUREFACTOR], p.texture_factor);
    ColorToFloat4(rs[D3DRS_FOGCOLOR], p.fog_color);
    p.alpha_func = rs[D3DRS_ALPHATESTENABLE] ? rs[D3DRS_ALPHAFUNC] : (DWORD)D3DCMP_ALWAYS;
    p.alpha_ref = rs[D3DRS_ALPHATESTENABLE] ? (rs[D3DRS_ALPHAREF] & 0xff) / 255.0f : 0.0f;
    FogMode(rs, L && L->rhw, &p.fog_mode, &p.fog_formula);
    if (p.fog_mode == ROMTL_FOG_TABLE) FogParams(rs, p.fog_params);
    else p.fog_formula = 0;
    p.specular_enable = rs[D3DRS_SPECULARENABLE] ? 1 : 0;

    if (m_psSent && !memcmp(&p, &m_ps, sizeof(p))) return;
    m_ps = p;
    m_psSent = true;
    romtl_cmd_set_ps_constants *c = m_stream.Cmd<romtl_cmd_set_ps_constants>(ROMTL_OP_SET_PS_CONSTANTS);
    c->data = p;
}

bool Device::PrepareDraw(UINT stride)
{
    if (m_state.vs || m_state.ps) {
        RLOG_WARN_ONCE("a draw needed a %s shader; ROMetal draws fixed-function only, and skips it",
                       m_state.vs ? "vertex" : "pixel");
        return false;
    }
    const VertexLayout *L = CurrentLayout();
    if (!L || L->positionType == ROMTL_DECL_NONE) {
        RLOG_WARN_ONCE("a draw had no vertex position (FVF %#lx); skipped", m_state.fvf);
        return false;
    }
    if (L->rhw != m_layoutRhw) {
        m_layoutRhw = L->rhw;
        m_dirty |= D_TRANSFORM | D_FIXED | D_PIXEL;
    }
    if (stride != m_layoutStride) {
        m_layoutStride = stride;
        m_dirty |= D_FIXED;
    }
    if (m_dirty & D_LAYOUT) m_dirty |= D_FIXED | D_PIXEL;
    if (!m_dirty) return true;

    if (m_dirty & D_TARGETS) EmitTargets();
    if (m_dirty & D_BLEND) EmitBlend();
    if (m_dirty & D_DEPTH) EmitDepthStencil();
    if (m_dirty & D_RASTER) EmitRaster();
    if (m_dirty & D_VIEWPORT) EmitViewport();
    if (m_dirty & D_SCISSOR) EmitScissor();
    if (m_dirty & D_TEXTURES) EmitTextures();
    if (m_dirty & D_SAMPLERS) EmitSamplers();
    if (m_dirty & D_TRANSFORM) EmitTransform();
    if (m_dirty & D_FIXED) EmitFixed(stride);
    if ((m_dirty & D_LIGHTS) && m_state.rs[D3DRS_LIGHTING] && !m_layoutRhw) {
        EmitLights();
        m_dirty &= ~D_LIGHTS;
    }
    if (m_dirty & D_PIXEL) EmitPixel();
    // Lights stay dirty while lighting is off, so turning it on sends them.
    m_dirty &= D_LIGHTS;
    if (m_rt[0]) m_rt[0]->InvalidateSystemCopy();
    return true;
}

// ---- draws -----------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device::DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count)
{
    ScopedLock lock(this);
    UINT verts = VertexCount(type, count);
    if (!verts) return D3D_OK;
    VertexBuffer *vb = m_state.streams[0];
    if (!vb) return D3DERR_INVALIDCALL;
    UINT stride = m_state.streamStride[0];
    if (!vb->m_core.m_gpuId) {
        // A system-memory vertex buffer: send the vertices inline.
        size_t off = (size_t)m_state.streamOffset[0] + (size_t)start * stride;
        if (off + (size_t)verts * stride > vb->m_core.m_size) return D3DERR_INVALIDCALL;
        if (!PrepareDraw(stride)) return D3D_OK;
        romtl_cmd_draw_up *c = m_stream.Cmd<romtl_cmd_draw_up>(ROMTL_OP_DRAW_UP, verts * stride);
        c->primitive = type;
        c->vertex_count = verts;
        c->stride = stride;
        memcpy(c + 1, vb->m_core.m_data + off, (size_t)verts * stride);
        return D3D_OK;
    }
    vb->m_core.Flush();
    if (!PrepareDraw(stride)) return D3D_OK;
    if (vb->m_core.m_gpuId != m_sentVb || m_state.streamOffset[0] != m_sentVbOffset) {
        romtl_cmd_set_vertex_buffer *c = m_stream.Cmd<romtl_cmd_set_vertex_buffer>(ROMTL_OP_SET_VERTEX_BUFFER);
        c->id = vb->m_core.m_gpuId;
        c->offset = m_state.streamOffset[0];
        m_sentVb = c->id;
        m_sentVbOffset = c->offset;
    }
    romtl_cmd_draw *c = m_stream.Cmd<romtl_cmd_draw>(ROMTL_OP_DRAW);
    c->primitive = type;
    c->start_vertex = start;
    c->vertex_count = verts;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT numVertices,
                                                       UINT startIndex, UINT count)
{
    ScopedLock lock(this);
    UINT indices = VertexCount(type, count);
    if (!indices) return D3D_OK;
    VertexBuffer *vb = m_state.streams[0];
    IndexBuffer *ib = m_state.indices;
    if (!vb || !ib) return D3DERR_INVALIDCALL;
    UINT stride = m_state.streamStride[0];
    UINT isize = ib->m_format == D3DFMT_INDEX32 ? 4 : 2;
    if ((size_t)(startIndex + indices) * isize > ib->m_core.m_size) return D3DERR_INVALIDCALL;

    if (!vb->m_core.m_gpuId || !ib->m_core.m_gpuId) {
        // System memory on either side: send both inline, as an indexed UP
        // draw over the vertex range the client named.
        size_t first = (size_t)m_state.streamOffset[0] + (size_t)((INT)minIndex + baseVertex) * stride;
        if (first + (size_t)numVertices * stride > vb->m_core.m_size) return D3DERR_INVALIDCALL;
        if (!PrepareDraw(stride)) return D3D_OK;
        uint32_t vbytes = numVertices * stride, ibytes = indices * isize;
        romtl_cmd_draw_indexed_up *c = m_stream.Cmd<romtl_cmd_draw_indexed_up>(ROMTL_OP_DRAW_INDEXED_UP, vbytes + ibytes);
        c->primitive = type;
        c->min_index = minIndex;
        c->vertex_count = numVertices;
        c->index_count = indices;
        c->index_size = isize;
        c->stride = stride;
        memcpy(c + 1, vb->m_core.m_data + first, vbytes);
        memcpy(reinterpret_cast<uint8_t *>(c + 1) + vbytes, ib->m_core.m_data + (size_t)startIndex * isize, ibytes);
        return D3D_OK;
    }
    vb->m_core.Flush();
    ib->m_core.Flush();
    if (!PrepareDraw(stride)) return D3D_OK;
    if (vb->m_core.m_gpuId != m_sentVb || m_state.streamOffset[0] != m_sentVbOffset) {
        romtl_cmd_set_vertex_buffer *c = m_stream.Cmd<romtl_cmd_set_vertex_buffer>(ROMTL_OP_SET_VERTEX_BUFFER);
        c->id = vb->m_core.m_gpuId;
        c->offset = m_state.streamOffset[0];
        m_sentVb = c->id;
        m_sentVbOffset = c->offset;
    }
    if (ib->m_core.m_gpuId != m_sentIb || isize != m_sentIbSize) {
        romtl_cmd_set_index_buffer *c = m_stream.Cmd<romtl_cmd_set_index_buffer>(ROMTL_OP_SET_INDEX_BUFFER);
        c->id = ib->m_core.m_gpuId;
        c->index_size = isize;
        m_sentIb = c->id;
        m_sentIbSize = isize;
    }
    romtl_cmd_draw_indexed *c = m_stream.Cmd<romtl_cmd_draw_indexed>(ROMTL_OP_DRAW_INDEXED);
    c->primitive = type;
    c->base_vertex = baseVertex;
    c->start_index = startIndex;
    c->index_count = indices;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void *data, UINT stride)
{
    if (!data || !stride) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    UINT verts = VertexCount(type, count);
    if (verts && PrepareDraw(stride)) {
        romtl_cmd_draw_up *c = m_stream.Cmd<romtl_cmd_draw_up>(ROMTL_OP_DRAW_UP, verts * stride);
        c->primitive = type;
        c->vertex_count = verts;
        c->stride = stride;
        memcpy(c + 1, data, (size_t)verts * stride);
    }
    // D3D9 leaves stream 0 unset after a UP draw.
    if (m_state.streams[0]) { m_state.streams[0]->ReleasePrivate(); m_state.streams[0] = nullptr; }
    m_state.streamOffset[0] = 0;
    m_state.streamStride[0] = 0;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT minIndex, UINT numVertices, UINT count,
                                                         const void *indexData, D3DFORMAT indexFormat, const void *data,
                                                         UINT stride)
{
    if (!indexData || !data || !stride) return D3DERR_INVALIDCALL;
    ScopedLock lock(this);
    UINT indices = VertexCount(type, count);
    if (indices && numVertices && PrepareDraw(stride)) {
        UINT isize = indexFormat == D3DFMT_INDEX32 ? 4 : 2;
        uint32_t vbytes = numVertices * stride, ibytes = indices * isize;
        romtl_cmd_draw_indexed_up *c = m_stream.Cmd<romtl_cmd_draw_indexed_up>(ROMTL_OP_DRAW_INDEXED_UP, vbytes + ibytes);
        c->primitive = type;
        c->min_index = minIndex;
        c->vertex_count = numVertices;
        c->index_count = indices;
        c->index_size = isize;
        c->stride = stride;
        memcpy(c + 1, (const uint8_t *)data + (size_t)minIndex * stride, vbytes);
        memcpy(reinterpret_cast<uint8_t *>(c + 1) + vbytes, indexData, ibytes);
    }
    if (m_state.streams[0]) { m_state.streams[0]->ReleasePrivate(); m_state.streams[0] = nullptr; }
    m_state.streamOffset[0] = 0;
    m_state.streamStride[0] = 0;
    if (m_state.indices) { m_state.indices->ReleasePrivate(); m_state.indices = nullptr; }
    return D3D_OK;
}

// ---- IDirect3DDevice9Ex -----------------------------------------------------------------
//
// D3D9Ex is the same device with a few more entry points: no lost devices
// (which ROMetal never has anyway), present flags, frame latency and *Ex
// creation calls that take a usage. The client asks for it, so it is here.

HRESULT STDMETHODCALLTYPE Device::SetConvolutionMonoKernel(UINT w, UINT h, float *rows, float *columns)
{
    (void)w; (void)h; (void)rows; (void)columns;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::ComposeRects(IDirect3DSurface9 *src, IDirect3DSurface9 *dst, IDirect3DVertexBuffer9 *srcDescs,
                                               UINT count, IDirect3DVertexBuffer9 *dstDescs, D3DCOMPOSERECTSOP op, INT x, INT y)
{
    (void)src; (void)dst; (void)srcDescs; (void)count; (void)dstDescs; (void)op; (void)x; (void)y;
    ROMTL_STUB();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::PresentEx(const RECT *src, const RECT *dst, HWND wnd, const RGNDATA *dirty, DWORD flags)
{
    return m_swapchain->Present(src, dst, wnd, dirty, flags);
}

HRESULT STDMETHODCALLTYPE Device::GetGPUThreadPriority(INT *priority)
{
    if (!priority) return D3DERR_INVALIDCALL;
    *priority = m_gpuThreadPriority;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetGPUThreadPriority(INT priority)
{
    if (priority < -7 || priority > 7) return D3DERR_INVALIDCALL;
    m_gpuThreadPriority = priority;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::WaitForVBlank(UINT swapchain)
{
    if (swapchain != 0) return D3DERR_INVALIDCALL;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CheckResourceResidency(IDirect3DResource9 **resources, UINT32 count)
{
    (void)resources; (void)count;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::SetMaximumFrameLatency(UINT latency)
{
    // rometal.so keeps at most three frames in flight whatever is asked.
    m_maxFrameLatency = latency ? latency : 3;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::GetMaximumFrameLatency(UINT *latency)
{
    if (!latency) return D3DERR_INVALIDCALL;
    *latency = m_maxFrameLatency;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CheckDeviceState(HWND wnd)
{
    (void)wnd;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device::CreateRenderTargetEx(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality,
                                                       BOOL lockable, IDirect3DSurface9 **surface, HANDLE *shared, DWORD usage)
{
    (void)usage;
    return CreateRenderTarget(w, h, fmt, ms, quality, lockable, surface, shared);
}

HRESULT STDMETHODCALLTYPE Device::CreateOffscreenPlainSurfaceEx(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool,
                                                                IDirect3DSurface9 **surface, HANDLE *shared, DWORD usage)
{
    (void)usage;
    return CreateOffscreenPlainSurface(w, h, fmt, pool, surface, shared);
}

HRESULT STDMETHODCALLTYPE Device::CreateDepthStencilSurfaceEx(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality,
                                                              BOOL discard, IDirect3DSurface9 **surface, HANDLE *shared, DWORD usage)
{
    (void)usage;
    return CreateDepthStencilSurface(w, h, fmt, ms, quality, discard, surface, shared);
}

HRESULT STDMETHODCALLTYPE Device::ResetEx(D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *mode)
{
    (void)mode;
    return Reset(pp);
}

HRESULT STDMETHODCALLTYPE Device::GetDisplayModeEx(UINT swapchain, D3DDISPLAYMODEEX *mode, D3DDISPLAYROTATION *rotation)
{
    if (swapchain != 0) return D3DERR_INVALIDCALL;
    return m_d3d->GetAdapterDisplayModeEx(0, mode, rotation);
}

} // namespace rometal
