// IDirect3DDevice7 on the Direct3D 9 device, and IDirect3DVertexBuffer7.
//
// Most of Direct3D 7 is Direct3D 9 with other names: the render states,
// texture stage operations, primitive types, matrices, viewports, lights and
// materials kept their numbers and layouts, and go straight through. What
// moved is translated here: the filtering and addressing D3D7 keeps among
// the stage states (D3D9's sampler states), the world matrix's number, the
// vertex-pointer draws (D3D9's UP draws), and the render states D3D9 dropped.
#include "ddraw_private.h"

#include <new>
#include <stdlib.h>

namespace ddraw {

namespace {

// D3D9 sampler states.
enum {
    SAMP_ADDRESSU = 1, SAMP_ADDRESSV = 2, SAMP_BORDERCOLOR = 4, SAMP_MAGFILTER = 5, SAMP_MINFILTER = 6,
    SAMP_MIPFILTER = 7, SAMP_MIPMAPLODBIAS = 8, SAMP_MAXMIPLEVEL = 9, SAMP_MAXANISOTROPY = 10,
};
// D3D9 filter types.
enum { TEXF_NONE = 0, TEXF_POINT = 1, TEXF_LINEAR = 2, TEXF_ANISOTROPIC = 3 };

DWORD MagFilter(DWORD v)
{
    switch (v) {
    case D3DTFG_POINT: return TEXF_POINT;
    case D3DTFG_ANISOTROPIC: return TEXF_ANISOTROPIC;
    default: return TEXF_LINEAR; // LINEAR and the two cubic filters
    }
}

DWORD MinFilter(DWORD v)
{
    switch (v) {
    case D3DTFN_POINT: return TEXF_POINT;
    case D3DTFN_ANISOTROPIC: return TEXF_ANISOTROPIC;
    default: return TEXF_LINEAR;
    }
}

DWORD MipFilter(DWORD v)
{
    switch (v) {
    case D3DTFP_POINT: return TEXF_POINT;
    case D3DTFP_LINEAR: return TEXF_LINEAR;
    default: return TEXF_NONE;
    }
}

// The render states Direct3D 9 still has, under the same numbers. The rest
// of D3D7's are kept here and have no effect: texture perspective (always
// on), colour keying, anti-aliasing modes, stipple and the like.
bool PassThrough(DWORD s)
{
    switch (s) {
    case 7: case 8: case 9: case 14: case 15: case 16: case 19: case 20:
    case 22: case 23: case 24: case 25: case 26: case 27: case 28: case 29:
    case 34: case 35: case 36: case 37: case 38: case 48:
    case 136: case 137: case 139: case 140: case 141: case 142: case 143:
    case 145: case 146: case 147: case 148: case 151: case 152:
        return true;
    default:
        return (s >= 52 && s <= 60) || (s >= 128 && s <= 135);
    }
}

// D3D7 numbers the world matrices 1 and 4..6; D3D9 256..259.
DWORD TransformState(DWORD s)
{
    switch (s) {
    case D3DTRANSFORMSTATE_WORLD: return 256;
    case D3DTRANSFORMSTATE_WORLD1: return 257;
    case D3DTRANSFORMSTATE_WORLD2: return 258;
    case D3DTRANSFORMSTATE_WORLD3: return 259;
    default: return s; // VIEW 2, PROJECTION 3, TEXTURE0..7 16..23: the same
    }
}

UINT PrimitiveCount(D3DPRIMITIVETYPE type, DWORD n)
{
    switch (type) {
    case D3DPT_POINTLIST: return n;
    case D3DPT_LINELIST: return n / 2;
    case D3DPT_LINESTRIP: return n >= 2 ? n - 1 : 0;
    case D3DPT_TRIANGLELIST: return n / 3;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN: return n >= 3 ? n - 2 : 0;
    default: return 0;
    }
}

} // namespace

Device7::Device7(DirectDraw *dd, Surface *target, const GUID &guid)
    : m_dd(dd), m_r9(dd->R9()), m_guid(guid), m_target(target)
{
    m_dd->AddRef();
    m_target->AddRef();
    // D3D7's defaults for the render states it alone has.
    m_rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] = TRUE;
    m_rs[D3DRENDERSTATE_COLORKEYENABLE] = FALSE;
    ResetStageStates();
}

Device7::~Device7()
{
    for (DWORD i = 0; i < kStages; ++i)
        if (m_textures[i]) m_textures[i]->Release();
    for (DWORD i = 0; i < kStateBlocks; ++i)
        if (m_blocks[i]) r9::Release(m_blocks[i]);
    if (m_target) m_target->Release();
    m_dd->Release();
}

void Device7::ResetStageStates()
{
    for (DWORD s = 0; s < kStages; ++s) {
        m_tss[s][D3DTSS_ADDRESS] = m_tss[s][D3DTSS_ADDRESSU] = m_tss[s][D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
        m_tss[s][D3DTSS_BORDERCOLOR] = 0;
        m_tss[s][D3DTSS_MAGFILTER] = D3DTFG_POINT;
        m_tss[s][D3DTSS_MINFILTER] = D3DTFN_POINT;
        m_tss[s][D3DTSS_MIPFILTER] = D3DTFP_NONE;
        m_tss[s][D3DTSS_MIPMAPLODBIAS] = 0;
        m_tss[s][D3DTSS_MAXMIPLEVEL] = 0;
        m_tss[s][D3DTSS_MAXANISOTROPY] = 1;
        r9::SetSamplerState(m_r9, s, SAMP_MAGFILTER, TEXF_POINT);
        r9::SetSamplerState(m_r9, s, SAMP_MINFILTER, TEXF_POINT);
        r9::SetSamplerState(m_r9, s, SAMP_MIPFILTER, TEXF_NONE);
    }
}

HRESULT Device7::Init()
{
    if (!m_r9) return DDERR_NODIRECTDRAWHW;
    Surface *depth = m_target->AttachedDepth();
    HRESULT hr = r9::SetRenderTarget(m_r9, m_target->R9Surface(), depth ? depth->R9Surface() : nullptr);
    if (FAILED(hr)) return hr;
    m_viewport = D3DVIEWPORT7{ 0, 0, m_target->Width(), m_target->Height(), 0.0f, 1.0f };
    // D3D7 turns the depth test on when the target came with a depth buffer.
    r9::SetRenderState(m_r9, D3DRENDERSTATE_ZENABLE, depth ? D3DZB_TRUE : D3DZB_FALSE);
    DLOG_INFO("ddraw: Direct3D 7 device on a %ux%u target", m_target->Width(), m_target->Height());
    return D3D_OK;
}

// ---- IUnknown ----------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device7::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DDevice7)) {
        *out = this;
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Device7::AddRef() { return (ULONG)InterlockedIncrement(&m_refs); }

ULONG STDMETHODCALLTYPE Device7::Release()
{
    LONG r = InterlockedDecrement(&m_refs);
    if (r == 0) delete this;
    return (ULONG)r;
}

// ---- device ------------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device7::GetCaps(D3DDEVICEDESC7 *desc)
{
    if (!desc) return DDERR_INVALIDPARAMS;
    m_dd->FillDeviceDesc(desc, m_guid);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::EnumTextureFormats(LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx)
{
    if (!cb) return DDERR_INVALIDPARAMS;
    const r9::Format formats[] = { r9::FMT_A1R5G5B5, r9::FMT_A4R4G4B4, r9::FMT_R5G6B5, r9::FMT_X1R5G5B5,
                                   r9::FMT_A8R8G8B8, r9::FMT_X8R8G8B8 };
    for (r9::Format f : formats) {
        DDPIXELFORMAT pf;
        FillPixelFormat(f, &pf);
        if (cb(&pf, ctx) == D3DENUMRET_CANCEL) break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::BeginScene() { return r9::BeginScene(m_r9); }
HRESULT STDMETHODCALLTYPE Device7::EndScene() { return r9::EndScene(m_r9); }

HRESULT STDMETHODCALLTYPE Device7::GetDirect3D(IDirect3D7 **d3d)
{
    if (!d3d) return DDERR_INVALIDPARAMS;
    m_dd->AddRef();
    *d3d = m_dd->D3D7();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::SetRenderTarget(IDirectDrawSurface7 *iface, DWORD flags)
{
    (void)flags;
    Surface *s = FromInterface(iface);
    if (!s || !s->IsRenderable()) return DDERR_INVALIDCAPS;
    Surface *depth = s->AttachedDepth();
    HRESULT hr = r9::SetRenderTarget(m_r9, s->R9Surface(), depth ? depth->R9Surface() : nullptr);
    if (FAILED(hr)) return hr;
    s->AddRef();
    if (m_target) m_target->Release();
    m_target = s;
    return ApplyViewport();
}

HRESULT Device7::ApplyViewport()
{
    // A viewport past the target's edge is clipped by the hardware in
    // D3D7; Metal wants it inside, so it is clipped here instead. A target
    // smaller than the viewport (the client's render-to-texture keeps the
    // screen's) then draws in its top-left, as it did on Windows.
    D3DVIEWPORT7 vp = m_viewport;
    DWORD w = m_target ? m_target->Width() : vp.dwWidth, h = m_target ? m_target->Height() : vp.dwHeight;
    if (vp.dwX >= w || vp.dwY >= h) { vp.dwX = 0; vp.dwY = 0; }
    if (vp.dwX + vp.dwWidth > w) vp.dwWidth = w - vp.dwX;
    if (vp.dwY + vp.dwHeight > h) vp.dwHeight = h - vp.dwY;
    return r9::SetViewport(m_r9, &vp);
}

HRESULT STDMETHODCALLTYPE Device7::GetRenderTarget(IDirectDrawSurface7 **out)
{
    if (!out) return DDERR_INVALIDPARAMS;
    *out = m_target;
    if (!m_target) return DDERR_NOTFOUND;
    m_target->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::Clear(DWORD count, D3DRECT *rects, DWORD flags, D3DCOLOR color, D3DVALUE z, DWORD stencil)
{
    return r9::Clear(m_r9, rects ? count : 0, rects, flags, color, z, stencil);
}

// ---- transforms, viewport, lights ------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device7::SetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *m)
{
    if (!m) return DDERR_INVALIDPARAMS;
    return r9::SetTransform(m_r9, TransformState(state), m);
}

HRESULT STDMETHODCALLTYPE Device7::GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *m)
{
    if (!m) return DDERR_INVALIDPARAMS;
    return r9::GetTransform(m_r9, TransformState(state), m);
}

HRESULT STDMETHODCALLTYPE Device7::MultiplyTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *m)
{
    if (!m) return DDERR_INVALIDPARAMS;
    return r9::MultiplyTransform(m_r9, TransformState(state), m);
}

// D3DVIEWPORT7, D3DMATERIAL7 and D3DLIGHT7 are laid out as their D3D9 namesakes.
HRESULT STDMETHODCALLTYPE Device7::SetViewport(D3DVIEWPORT7 *vp)
{
    if (!vp || !vp->dwWidth || !vp->dwHeight) return DDERR_INVALIDPARAMS;
    m_viewport = *vp;
    return ApplyViewport();
}

HRESULT STDMETHODCALLTYPE Device7::GetViewport(D3DVIEWPORT7 *vp)
{
    if (!vp) return DDERR_INVALIDPARAMS;
    *vp = m_viewport;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::SetMaterial(D3DMATERIAL7 *m)
{
    if (!m) return DDERR_INVALIDPARAMS;
    return r9::SetMaterial(m_r9, m);
}

HRESULT STDMETHODCALLTYPE Device7::GetMaterial(D3DMATERIAL7 *m)
{
    if (!m) return DDERR_INVALIDPARAMS;
    return r9::GetMaterial(m_r9, m);
}

HRESULT STDMETHODCALLTYPE Device7::SetLight(DWORD idx, D3DLIGHT7 *light)
{
    if (!light) return DDERR_INVALIDPARAMS;
    return r9::SetLight(m_r9, idx, light);
}

HRESULT STDMETHODCALLTYPE Device7::GetLight(DWORD idx, D3DLIGHT7 *light)
{
    if (!light) return DDERR_INVALIDPARAMS;
    return r9::GetLight(m_r9, idx, light);
}

HRESULT STDMETHODCALLTYPE Device7::LightEnable(DWORD index, WINBOOL enable) { return r9::LightEnable(m_r9, index, enable); }
HRESULT STDMETHODCALLTYPE Device7::GetLightEnable(DWORD index, WINBOOL *enable) { return r9::GetLightEnable(m_r9, index, enable); }
HRESULT STDMETHODCALLTYPE Device7::SetClipPlane(DWORD index, D3DVALUE *plane) { return r9::SetClipPlane(m_r9, index, plane); }
HRESULT STDMETHODCALLTYPE Device7::GetClipPlane(DWORD index, D3DVALUE *plane) { return r9::GetClipPlane(m_r9, index, plane); }

// ---- state -------------------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device7::SetRenderState(D3DRENDERSTATETYPE state, DWORD value)
{
    if (PassThrough(state)) return r9::SetRenderState(m_r9, state, value);
    if ((DWORD)state >= kRenderStates) return DDERR_INVALIDPARAMS;
    if (state == D3DRENDERSTATE_ZBIAS && value) DLOG_WARN_ONCE("ddraw: D3DRENDERSTATE_ZBIAS is ignored");
    m_rs[state] = value;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::GetRenderState(D3DRENDERSTATETYPE state, LPDWORD value)
{
    if (!value) return DDERR_INVALIDPARAMS;
    if (PassThrough(state)) return r9::GetRenderState(m_r9, state, value);
    if ((DWORD)state >= kRenderStates) return DDERR_INVALIDPARAMS;
    *value = m_rs[state];
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value)
{
    if (stage >= kStages || (DWORD)type >= kStageStates) return DDERR_INVALIDPARAMS;
    m_tss[stage][type] = value;
    switch (type) {
    case D3DTSS_ADDRESS:
        m_tss[stage][D3DTSS_ADDRESSU] = m_tss[stage][D3DTSS_ADDRESSV] = value;
        r9::SetSamplerState(m_r9, stage, SAMP_ADDRESSU, value);
        return r9::SetSamplerState(m_r9, stage, SAMP_ADDRESSV, value);
    case D3DTSS_ADDRESSU: return r9::SetSamplerState(m_r9, stage, SAMP_ADDRESSU, value);
    case D3DTSS_ADDRESSV: return r9::SetSamplerState(m_r9, stage, SAMP_ADDRESSV, value);
    case D3DTSS_BORDERCOLOR: return r9::SetSamplerState(m_r9, stage, SAMP_BORDERCOLOR, value);
    case D3DTSS_MAGFILTER: return r9::SetSamplerState(m_r9, stage, SAMP_MAGFILTER, MagFilter(value));
    case D3DTSS_MINFILTER: return r9::SetSamplerState(m_r9, stage, SAMP_MINFILTER, MinFilter(value));
    case D3DTSS_MIPFILTER: return r9::SetSamplerState(m_r9, stage, SAMP_MIPFILTER, MipFilter(value));
    case D3DTSS_MIPMAPLODBIAS: return r9::SetSamplerState(m_r9, stage, SAMP_MIPMAPLODBIAS, value);
    case D3DTSS_MAXMIPLEVEL: return r9::SetSamplerState(m_r9, stage, SAMP_MAXMIPLEVEL, value);
    case D3DTSS_MAXANISOTROPY: return r9::SetSamplerState(m_r9, stage, SAMP_MAXANISOTROPY, value);
    default:
        // COLOROP..TEXCOORDINDEX, BUMPENVLSCALE/LOFFSET, TEXTURETRANSFORMFLAGS:
        // the same numbers and values in D3D9.
        return r9::SetTextureStageState(m_r9, stage, type, value);
    }
}

HRESULT STDMETHODCALLTYPE Device7::GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, LPDWORD value)
{
    if (!value || stage >= kStages || (DWORD)type >= kStageStates) return DDERR_INVALIDPARAMS;
    if (type >= D3DTSS_ADDRESS && type <= D3DTSS_MAXANISOTROPY) {
        *value = m_tss[stage][type];
        return D3D_OK;
    }
    return r9::GetTextureStageState(m_r9, stage, type, value);
}

HRESULT STDMETHODCALLTYPE Device7::SetTexture(DWORD stage, IDirectDrawSurface7 *iface)
{
    if (stage >= kStages) return DDERR_INVALIDPARAMS;
    Surface *s = FromInterface(iface);
    if (s == m_textures[stage]) return D3D_OK;
    r9::Texture *tex = s ? s->R9Texture() : nullptr;
    if (s && !tex) {
        DLOG_WARN_ONCE("ddraw: SetTexture of a surface that is not a texture");
        return DDERR_INVALIDPARAMS;
    }
    HRESULT hr = r9::SetTexture(m_r9, stage, tex);
    if (FAILED(hr)) return hr;
    if (s) s->AddRef();
    if (m_textures[stage]) m_textures[stage]->Release();
    m_textures[stage] = s;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::GetTexture(DWORD stage, IDirectDrawSurface7 **out)
{
    if (!out || stage >= kStages) return DDERR_INVALIDPARAMS;
    *out = m_textures[stage];
    if (*out) (*out)->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::ValidateDevice(LPDWORD passes)
{
    if (passes) *passes = 1;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::PreLoad(IDirectDrawSurface7 *surface) { (void)surface; return D3D_OK; }

HRESULT STDMETHODCALLTYPE Device7::SetClipStatus(D3DCLIPSTATUS *status) { (void)status; return D3D_OK; }

HRESULT STDMETHODCALLTYPE Device7::GetClipStatus(D3DCLIPSTATUS *status)
{
    if (!status) return DDERR_INVALIDPARAMS;
    memset(status, 0, sizeof(*status));
    return D3D_OK;
}

// ---- state blocks ---------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE Device7::BeginStateBlock() { return r9::BeginStateBlock(m_r9); }

HRESULT STDMETHODCALLTYPE Device7::EndStateBlock(LPDWORD handle)
{
    if (!handle) return DDERR_INVALIDPARAMS;
    *handle = 0;
    r9::StateBlock *b = nullptr;
    HRESULT hr = r9::EndStateBlock(m_r9, &b);
    if (FAILED(hr)) return hr;
    for (DWORD i = 0; i < kStateBlocks; ++i) {
        if (!m_blocks[i]) {
            m_blocks[i] = b;
            *handle = i + 1;
            return D3D_OK;
        }
    }
    r9::Release(b);
    return DDERR_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE Device7::CreateStateBlock(D3DSTATEBLOCKTYPE type, LPDWORD handle)
{
    if (!handle) return DDERR_INVALIDPARAMS;
    *handle = 0;
    r9::StateBlock *b = nullptr;
    HRESULT hr = r9::CreateStateBlock(m_r9, type, &b);
    if (FAILED(hr)) return hr;
    for (DWORD i = 0; i < kStateBlocks; ++i) {
        if (!m_blocks[i]) {
            m_blocks[i] = b;
            *handle = i + 1;
            return D3D_OK;
        }
    }
    r9::Release(b);
    return DDERR_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE Device7::ApplyStateBlock(DWORD handle)
{
    if (!handle || handle > kStateBlocks || !m_blocks[handle - 1]) return D3DERR_INVALIDSTATEBLOCK;
    return r9::ApplyStateBlock(m_blocks[handle - 1]);
}

HRESULT STDMETHODCALLTYPE Device7::CaptureStateBlock(DWORD handle)
{
    if (!handle || handle > kStateBlocks || !m_blocks[handle - 1]) return D3DERR_INVALIDSTATEBLOCK;
    return r9::CaptureStateBlock(m_blocks[handle - 1]);
}

HRESULT STDMETHODCALLTYPE Device7::DeleteStateBlock(DWORD handle)
{
    if (!handle || handle > kStateBlocks || !m_blocks[handle - 1]) return D3DERR_INVALIDSTATEBLOCK;
    r9::Release(m_blocks[handle - 1]);
    m_blocks[handle - 1] = nullptr;
    return D3D_OK;
}

// ---- drawing --------------------------------------------------------------------------------

HRESULT Device7::Draw(D3DPRIMITIVETYPE type, DWORD fvf, const void *vertices, DWORD vertexCount, const WORD *indices,
                      DWORD indexCount)
{
    if (!vertices || !vertexCount) return DDERR_INVALIDPARAMS;
    UINT primitives = PrimitiveCount(type, indices ? indexCount : vertexCount);
    if (!primitives) return D3D_OK;
    UINT stride = r9::FVFStride(fvf);
    if (!stride) return DDERR_INVALIDPARAMS;
    if (fvf != m_fvf) {
        HRESULT hr = r9::SetFVF(m_r9, fvf);
        if (FAILED(hr)) return hr;
        m_fvf = fvf;
    }
    if (indices) return r9::DrawIndexedPrimitiveUP(m_r9, type, vertexCount, primitives, indices, vertices, stride);
    return r9::DrawPrimitiveUP(m_r9, type, primitives, vertices, stride);
}

HRESULT STDMETHODCALLTYPE Device7::DrawPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD count, DWORD flags)
{
    (void)flags;
    return Draw(type, fvf, vertices, count, nullptr, 0);
}

HRESULT STDMETHODCALLTYPE Device7::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD vertexCount,
                                                        WORD *indices, DWORD indexCount, DWORD flags)
{
    (void)flags;
    if (!indices) return DDERR_INVALIDPARAMS;
    return Draw(type, fvf, vertices, vertexCount, indices, indexCount);
}

// Strided vertices, interleaved into one buffer in the FVF's order.
static uint8_t *Interleave(DWORD fvf, const D3DDRAWPRIMITIVESTRIDEDDATA *d, DWORD count, UINT stride)
{
    uint8_t *out = (uint8_t *)malloc((size_t)stride * count);
    if (!out) return nullptr;
    UINT posSize;
    switch (fvf & D3DFVF_POSITION_MASK) {
    case D3DFVF_XYZRHW: posSize = 16; break;
    case D3DFVF_XYZB1: posSize = 16; break;
    case D3DFVF_XYZB2: posSize = 20; break;
    case D3DFVF_XYZB3: posSize = 24; break;
    case D3DFVF_XYZB4: posSize = 28; break;
    case D3DFVF_XYZB5: posSize = 32; break;
    default: posSize = 12; break;
    }
    UINT texCount = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    for (DWORD v = 0; v < count; ++v) {
        uint8_t *o = out + (size_t)v * stride;
        auto put = [&](const D3DDP_PTRSTRIDE &p, UINT size) {
            if (p.lpvData) memcpy(o, (const uint8_t *)p.lpvData + (size_t)v * p.dwStride, size);
            else memset(o, 0, size);
            o += size;
        };
        put(d->position, posSize);
        if (fvf & D3DFVF_NORMAL) put(d->normal, 12);
        if (fvf & D3DFVF_DIFFUSE) put(d->diffuse, 4);
        if (fvf & D3DFVF_SPECULAR) put(d->specular, 4);
        for (UINT t = 0; t < texCount && t < 8; ++t) {
            UINT fmt = (fvf >> (16 + t * 2)) & 3; // D3DFVF_TEXTUREFORMAT2 = 0, 3 = 1, 4 = 2, 1 = 3
            UINT comps = fmt == 0 ? 2 : fmt == 1 ? 3 : fmt == 2 ? 4 : 1;
            put(d->textureCoords[t], comps * 4);
        }
    }
    return out;
}

HRESULT STDMETHODCALLTYPE Device7::DrawPrimitiveStrided(D3DPRIMITIVETYPE type, DWORD fvf, D3DDRAWPRIMITIVESTRIDEDDATA *data,
                                                        DWORD count, DWORD flags)
{
    (void)flags;
    if (!data || !count) return DDERR_INVALIDPARAMS;
    UINT stride = r9::FVFStride(fvf);
    uint8_t *v = Interleave(fvf, data, count, stride);
    if (!v) return DDERR_OUTOFMEMORY;
    HRESULT hr = Draw(type, fvf, v, count, nullptr, 0);
    free(v);
    return hr;
}

HRESULT STDMETHODCALLTYPE Device7::DrawIndexedPrimitiveStrided(D3DPRIMITIVETYPE type, DWORD fvf, D3DDRAWPRIMITIVESTRIDEDDATA *data,
                                                               DWORD vertexCount, WORD *indices, DWORD indexCount, DWORD flags)
{
    (void)flags;
    if (!data || !vertexCount || !indices) return DDERR_INVALIDPARAMS;
    UINT stride = r9::FVFStride(fvf);
    uint8_t *v = Interleave(fvf, data, vertexCount, stride);
    if (!v) return DDERR_OUTOFMEMORY;
    HRESULT hr = Draw(type, fvf, v, vertexCount, indices, indexCount);
    free(v);
    return hr;
}

HRESULT STDMETHODCALLTYPE Device7::DrawPrimitiveVB(D3DPRIMITIVETYPE type, IDirect3DVertexBuffer7 *iface, DWORD start,
                                                   DWORD count, DWORD flags)
{
    (void)flags;
    VertexBuffer7 *vb = static_cast<VertexBuffer7 *>(iface);
    if (!vb || start + count > vb->Count()) return DDERR_INVALIDPARAMS;
    return Draw(type, vb->Fvf(), vb->Data() + (size_t)start * vb->Stride(), count, nullptr, 0);
}

HRESULT STDMETHODCALLTYPE Device7::DrawIndexedPrimitiveVB(D3DPRIMITIVETYPE type, IDirect3DVertexBuffer7 *iface, DWORD start,
                                                          DWORD vertexCount, WORD *indices, DWORD indexCount, DWORD flags)
{
    (void)flags;
    VertexBuffer7 *vb = static_cast<VertexBuffer7 *>(iface);
    if (!vb || !indices || start + vertexCount > vb->Count()) return DDERR_INVALIDPARAMS;
    return Draw(type, vb->Fvf(), vb->Data() + (size_t)start * vb->Stride(), vertexCount, indices, indexCount);
}

HRESULT STDMETHODCALLTYPE Device7::ComputeSphereVisibility(D3DVECTOR *centers, D3DVALUE *radii, DWORD count, DWORD flags, DWORD *ret)
{
    (void)centers; (void)radii; (void)flags;
    DDRAW_STUB();
    // Everything visible: the safe answer for a client deciding what to draw.
    if (ret) memset(ret, 0, sizeof(DWORD) * count);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::Load(IDirectDrawSurface7 *dstIface, POINT *dstPoint, IDirectDrawSurface7 *srcIface,
                                        RECT *srcRect, DWORD flags)
{
    (void)flags;
    Surface *dst = FromInterface(dstIface), *src = FromInterface(srcIface);
    if (!dst || !src) return DDERR_INVALIDPARAMS;
    RECT sr = srcRect ? *srcRect : RECT{ 0, 0, (LONG)src->Width(), (LONG)src->Height() };
    LONG x = dstPoint ? dstPoint->x : 0, y = dstPoint ? dstPoint->y : 0;
    RECT dr = { x, y, x + (sr.right - sr.left), y + (sr.bottom - sr.top) };
    // Every level of a mip chain, halving as it goes.
    while (dst && src) {
        HRESULT hr = dst->Blt(&dr, src, &sr, DDBLT_WAIT, nullptr);
        if (FAILED(hr)) return hr;
        Surface *nd = dst->m_nextLevel, *ns = src->m_nextLevel;
        if (!nd || !ns) break;
        dst = nd; src = ns;
        sr = RECT{ sr.left / 2, sr.top / 2, sr.right / 2 ? sr.right / 2 : 1, sr.bottom / 2 ? sr.bottom / 2 : 1 };
        dr = RECT{ dr.left / 2, dr.top / 2, dr.right / 2 ? dr.right / 2 : 1, dr.bottom / 2 ? dr.bottom / 2 : 1 };
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Device7::GetInfo(DWORD id, LPVOID info, DWORD size)
{
    (void)id; (void)info; (void)size;
    return S_FALSE;
}

// ---- vertex buffers -----------------------------------------------------------------------------

// A system-memory array the draws read as UP vertices: the client's
// renderer does not use them, and nothing gained by putting them on the GPU.
VertexBuffer7::VertexBuffer7(DirectDraw *dd, const D3DVERTEXBUFFERDESC &desc) : m_dd(dd), m_desc(desc)
{
    m_dd->AddRef();
}

VertexBuffer7::~VertexBuffer7()
{
    free(m_data);
    m_dd->Release();
}

bool VertexBuffer7::Create()
{
    m_stride = r9::FVFStride(m_desc.dwFVF);
    if (!m_stride || !m_desc.dwNumVertices) return false;
    m_data = (uint8_t *)calloc(m_desc.dwNumVertices, m_stride);
    return m_data != nullptr;
}

HRESULT STDMETHODCALLTYPE VertexBuffer7::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DVertexBuffer7)) {
        *out = this;
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE VertexBuffer7::AddRef() { return (ULONG)InterlockedIncrement(&m_refs); }

ULONG STDMETHODCALLTYPE VertexBuffer7::Release()
{
    LONG r = InterlockedDecrement(&m_refs);
    if (r == 0) delete this;
    return (ULONG)r;
}

HRESULT STDMETHODCALLTYPE VertexBuffer7::Lock(DWORD flags, void **data, DWORD *size)
{
    (void)flags;
    if (!data) return DDERR_INVALIDPARAMS;
    *data = m_data;
    if (size) *size = m_stride * m_desc.dwNumVertices;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE VertexBuffer7::Unlock() { return D3D_OK; }

HRESULT STDMETHODCALLTYPE VertexBuffer7::ProcessVertices(DWORD op, DWORD dstIndex, DWORD count, IDirect3DVertexBuffer7 *src,
                                                         DWORD srcIndex, IDirect3DDevice7 *device, DWORD flags)
{
    (void)op; (void)dstIndex; (void)count; (void)src; (void)srcIndex; (void)device; (void)flags;
    DDRAW_STUB();
    return DDERR_UNSUPPORTED;
}

HRESULT STDMETHODCALLTYPE VertexBuffer7::GetVertexBufferDesc(D3DVERTEXBUFFERDESC *desc)
{
    if (!desc) return DDERR_INVALIDPARAMS;
    *desc = m_desc;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE VertexBuffer7::Optimize(IDirect3DDevice7 *device, DWORD flags) { (void)device; (void)flags; return D3D_OK; }

HRESULT STDMETHODCALLTYPE VertexBuffer7::ProcessVerticesStrided(DWORD op, DWORD dstIndex, DWORD count, D3DDRAWPRIMITIVESTRIDEDDATA *data,
                                                                DWORD fvf, IDirect3DDevice7 *device, DWORD flags)
{
    (void)op; (void)dstIndex; (void)count; (void)data; (void)fvf; (void)device; (void)flags;
    DDRAW_STUB();
    return DDERR_UNSUPPORTED;
}

} // namespace ddraw
