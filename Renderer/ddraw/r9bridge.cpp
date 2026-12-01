// The D3D9 side of ddraw.dll: r9bridge.h's functions, on ROMetal's own
// Direct3D 9 device, compiled into this DLL from Renderer/d3d9.
#include "../d3d9/common.h"
#include "../d3d9/device.h"
#include "../d3d9/interface.h"
#include "../d3d9/resources.h"
#include "../d3d9/stateblock.h"

#include "r9bridge.h"

using namespace rometal;

namespace r9 {

namespace {

Interface *g_interface;
romtl_init_params g_init;

D3DFORMAT ToD3D(Format f)
{
    switch (f) {
    case FMT_X8R8G8B8: return D3DFMT_X8R8G8B8;
    case FMT_A8R8G8B8: return D3DFMT_A8R8G8B8;
    case FMT_R5G6B5:   return D3DFMT_R5G6B5;
    case FMT_X1R5G5B5: return D3DFMT_X1R5G5B5;
    case FMT_A1R5G5B5: return D3DFMT_A1R5G5B5;
    case FMT_A4R4G4B4: return D3DFMT_A4R4G4B4;
    case FMT_X4R4G4B4: return D3DFMT_X4R4G4B4;
    case FMT_D16:      return D3DFMT_D16;
    case FMT_D24X8:    return D3DFMT_D24X8;
    case FMT_D24S8:    return D3DFMT_D24S8;
    case FMT_D32:      return D3DFMT_D32;
    default:           return D3DFMT_UNKNOWN;
    }
}

Format FromD3D(D3DFORMAT f)
{
    switch ((DWORD)f) {
    case D3DFMT_X8R8G8B8: return FMT_X8R8G8B8;
    case D3DFMT_A8R8G8B8: return FMT_A8R8G8B8;
    case D3DFMT_R5G6B5:   return FMT_R5G6B5;
    case D3DFMT_X1R5G5B5: return FMT_X1R5G5B5;
    case D3DFMT_A1R5G5B5: return FMT_A1R5G5B5;
    case D3DFMT_A4R4G4B4: return FMT_A4R4G4B4;
    case D3DFMT_X4R4G4B4: return FMT_X4R4G4B4;
    case D3DFMT_D16:      return FMT_D16;
    case D3DFMT_D24X8:    return FMT_D24X8;
    case D3DFMT_D24S8:    return FMT_D24S8;
    case D3DFMT_D32:      return FMT_D32;
    default:              return FMT_UNKNOWN;
    }
}

rometal::Device *Dev(Device *d) { return reinterpret_cast<rometal::Device *>(d); }
rometal::Texture *Tex(Texture *t) { return reinterpret_cast<rometal::Texture *>(t); }
rometal::Surface *Surf(Surface *s) { return reinterpret_cast<rometal::Surface *>(s); }
rometal::StateBlock *Block(StateBlock *b) { return reinterpret_cast<rometal::StateBlock *>(b); }

} // namespace

uint32_t FormatBytes(Format f)
{
    switch (f) {
    case FMT_X8R8G8B8: case FMT_A8R8G8B8: case FMT_D24X8: case FMT_D24S8: case FMT_D32: return 4;
    case FMT_UNKNOWN: return 0;
    default: return 2;
    }
}

void Log(int level, const char *text)
{
    rometal::Log(level, "%s", text);
}

bool Init(AdapterInfo *out)
{
    if (!g_interface) {
        if (!BridgeInit(&g_init)) return false;
        g_interface = new Interface(g_init, false);
    }
    if (out) {
        memset(out, 0, sizeof(*out));
        memcpy(out->deviceName, g_init.device_name, sizeof(out->deviceName));
        out->deviceName[sizeof(out->deviceName) - 1] = 0;
        out->maxTextureSize = g_init.max_texture_size ? g_init.max_texture_size : 8192;
        out->videoMemory = g_init.recommended_working_set;
    }
    return true;
}

uint32_t ModeCount()
{
    return g_interface ? g_interface->GetAdapterModeCount(0, D3DFMT_X8R8G8B8) : 0;
}

bool GetMode(uint32_t index, Mode *out)
{
    D3DDISPLAYMODE m;
    if (!g_interface || FAILED(g_interface->EnumAdapterModes(0, D3DFMT_X8R8G8B8, index, &m))) return false;
    out->width = m.Width;
    out->height = m.Height;
    out->refresh = m.RefreshRate;
    return true;
}

// ---- the device -------------------------------------------------------------------

Device *CreateDevice(HWND window, uint32_t width, uint32_t height, bool fullscreen, bool multithreaded)
{
    if (!Init(nullptr)) return nullptr;
    // What the client's own Direct3D 9 renderer asks for, so both of its
    // renderers present the same way.
    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferCount = 1;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    pp.Windowed = !fullscreen;
    pp.EnableAutoDepthStencil = FALSE; // DirectDraw makes its own and attaches it
    pp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    DWORD flags = D3DCREATE_HARDWARE_VERTEXPROCESSING | (multithreaded ? D3DCREATE_MULTITHREADED : 0);
    IDirect3DDevice9 *device = nullptr;
    HRESULT hr = g_interface->CreateDevice(0, D3DDEVTYPE_HAL, window, flags, &pp, &device);
    if (FAILED(hr)) {
        RLOG_WARN("ddraw: creating the Direct3D 9 device failed (%#lx)", (unsigned long)hr);
        return nullptr;
    }
    return reinterpret_cast<Device *>(static_cast<rometal::Device *>(device));
}

void DestroyDevice(Device *device)
{
    if (device) Dev(device)->Release();
}

Surface *BackBuffer(Device *device)
{
    IDirect3DSurface9 *bb = nullptr;
    if (FAILED(Dev(device)->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return nullptr;
    // The swapchain holds it for as long as the device lives.
    bb->Release();
    return reinterpret_cast<Surface *>(static_cast<rometal::Surface *>(bb));
}

HRESULT Present(Device *device)
{
    return Dev(device)->Present(nullptr, nullptr, nullptr, nullptr);
}

// ---- resources ----------------------------------------------------------------------

Texture *CreateTexture(Device *device, uint32_t width, uint32_t height, uint32_t levels, Format format, bool renderTarget)
{
    IDirect3DTexture9 *tex = nullptr;
    HRESULT hr = Dev(device)->CreateTexture(width, height, levels, renderTarget ? D3DUSAGE_RENDERTARGET : 0, ToD3D(format),
                                            renderTarget ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED, &tex, nullptr);
    if (FAILED(hr)) {
        RLOG_WARN("ddraw: CreateTexture %ux%u x%u fmt %u failed (%#lx)", width, height, levels, format, (unsigned long)hr);
        return nullptr;
    }
    return reinterpret_cast<Texture *>(static_cast<rometal::Texture *>(tex));
}

Surface *CreateRenderTarget(Device *device, uint32_t width, uint32_t height, Format format)
{
    IDirect3DSurface9 *s = nullptr;
    if (FAILED(Dev(device)->CreateRenderTarget(width, height, ToD3D(format), D3DMULTISAMPLE_NONE, 0, TRUE, &s, nullptr)))
        return nullptr;
    return reinterpret_cast<Surface *>(static_cast<rometal::Surface *>(s));
}

Surface *CreateDepthStencil(Device *device, uint32_t width, uint32_t height, Format format)
{
    IDirect3DSurface9 *s = nullptr;
    if (FAILED(Dev(device)->CreateDepthStencilSurface(width, height, ToD3D(format), D3DMULTISAMPLE_NONE, 0, FALSE, &s, nullptr)))
        return nullptr;
    return reinterpret_cast<Surface *>(static_cast<rometal::Surface *>(s));
}

void Release(Texture *texture) { if (texture) Tex(texture)->Release(); }
void Release(Surface *surface) { if (surface) Surf(surface)->Release(); }

uint32_t TextureLevels(Texture *texture) { return Tex(texture)->Levels(); }

Surface *TextureLevel(Texture *texture, uint32_t level)
{
    return reinterpret_cast<Surface *>(Tex(texture)->GetSurface(0, level));
}

void Describe(Surface *surface, SurfaceInfo *out)
{
    const D3DSURFACE_DESC &d = Surf(surface)->Desc();
    out->width = d.Width;
    out->height = d.Height;
    out->format = FromD3D(d.Format);
    out->renderTarget = (d.Usage & D3DUSAGE_RENDERTARGET) != 0;
    out->depth = (d.Usage & D3DUSAGE_DEPTHSTENCIL) != 0;
}

uint8_t *SurfaceData(Surface *surface, uint32_t *pitch)
{
    rometal::Surface *s = Surf(surface);
    if (s->IsDepth()) return nullptr;
    *pitch = s->Pitch();
    return s->Data();
}

bool SurfaceSync(Surface *surface)
{
    rometal::Surface *s = Surf(surface);
    if (!s->SystemStale()) return true;
    return s->Readback();
}

void SurfaceUpload(Surface *surface, const RECT *rect)
{
    Surf(surface)->Upload(rect);
}

HRESULT SurfaceGetDC(Surface *surface, HDC *dc) { return Surf(surface)->GetDC(dc); }
HRESULT SurfaceReleaseDC(Surface *surface, HDC dc) { return Surf(surface)->ReleaseDC(dc); }

// ---- copies -------------------------------------------------------------------------

HRESULT StretchRect(Device *device, Surface *src, const RECT *srcRect, Surface *dst, const RECT *dstRect, bool linear)
{
    return Dev(device)->StretchRect(Surf(src), srcRect, Surf(dst), dstRect, linear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
}

HRESULT ColorFill(Device *device, Surface *surface, const RECT *rect, DWORD argb)
{
    return Dev(device)->ColorFill(Surf(surface), rect, argb);
}

HRESULT DrawTextureRect(Device *device, Texture *texture, const RECT *srcRect, const RECT *dstRect, bool keyed,
                        Surface *target)
{
    rometal::Device *d = Dev(device);
    IDirect3DStateBlock9 *saved = nullptr;
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &saved))) return E_FAIL;

    // Targets are not state block state: kept by hand. The depth buffer is
    // taken off for the draw, which has no use for it and may not match
    // the target's size.
    IDirect3DSurface9 *oldRt = nullptr, *oldDs = nullptr;
    d->GetRenderTarget(0, &oldRt);
    d->GetDepthStencilSurface(&oldDs);
    if (oldRt != Surf(target)) d->SetRenderTarget(0, Surf(target));
    if (oldDs) d->SetDepthStencilSurface(nullptr);

    const D3DSURFACE_DESC &td = Surf(target)->Desc();
    D3DVIEWPORT9 vp = { 0, 0, td.Width, td.Height, 0.0f, 1.0f };
    d->SetViewport(&vp);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, keyed);
    d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    d->SetRenderState(D3DRS_ALPHAREF, 0);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
    d->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetTexture(0, Tex(texture));
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);

    rometal::Surface *top = Tex(texture)->GetSurface(0, 0);
    float tw = (float)top->Desc().Width, th = (float)top->Desc().Height;
    // Pixel and texel centres line up at a half-pixel offset, as everywhere in D3D9.
    float x0 = dstRect->left - 0.5f, y0 = dstRect->top - 0.5f;
    float x1 = dstRect->right - 0.5f, y1 = dstRect->bottom - 0.5f;
    float u0 = srcRect->left / tw, v0 = srcRect->top / th, u1 = srcRect->right / tw, v1 = srcRect->bottom / th;
    struct V { float x, y, z, rhw, u, v; } quad[4] = {
        { x0, y0, 0.0f, 1.0f, u0, v0 }, { x1, y0, 0.0f, 1.0f, u1, v0 },
        { x0, y1, 0.0f, 1.0f, u0, v1 }, { x1, y1, 0.0f, 1.0f, u1, v1 },
    };
    HRESULT hr = d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));

    if (oldRt) {
        if (oldRt != Surf(target)) d->SetRenderTarget(0, oldRt);
        oldRt->Release();
    }
    if (oldDs) {
        d->SetDepthStencilSurface(oldDs);
        oldDs->Release();
    }
    // Last, so the viewport SetRenderTarget reset comes back too.
    saved->Apply();
    saved->Release();
    return hr;
}

// ---- state and drawing ----------------------------------------------------------------

HRESULT SetRenderTarget(Device *device, Surface *color, Surface *depth)
{
    // D3D9 resets the viewport to the new target here; Device7 puts the
    // client's back, as D3D7 keeps it.
    rometal::Device *d = Dev(device);
    HRESULT hr = d->SetRenderTarget(0, Surf(color));
    if (FAILED(hr)) return hr;
    return d->SetDepthStencilSurface(depth ? Surf(depth) : nullptr);
}

HRESULT BeginScene(Device *device) { return Dev(device)->BeginScene(); }
HRESULT EndScene(Device *device) { return Dev(device)->EndScene(); }

HRESULT Clear(Device *device, DWORD count, const void *rects, DWORD flags, DWORD color, float z, DWORD stencil)
{
    return Dev(device)->Clear(count, static_cast<const D3DRECT *>(rects), flags, color, z, stencil);
}

HRESULT SetRenderState(Device *device, DWORD state, DWORD value)
{
    return Dev(device)->SetRenderState((D3DRENDERSTATETYPE)state, value);
}

HRESULT GetRenderState(Device *device, DWORD state, DWORD *value)
{
    return Dev(device)->GetRenderState((D3DRENDERSTATETYPE)state, value);
}

HRESULT SetTextureStageState(Device *device, DWORD stage, DWORD type, DWORD value)
{
    return Dev(device)->SetTextureStageState(stage, (D3DTEXTURESTAGESTATETYPE)type, value);
}

HRESULT GetTextureStageState(Device *device, DWORD stage, DWORD type, DWORD *value)
{
    return Dev(device)->GetTextureStageState(stage, (D3DTEXTURESTAGESTATETYPE)type, value);
}

HRESULT SetSamplerState(Device *device, DWORD sampler, DWORD type, DWORD value)
{
    return Dev(device)->SetSamplerState(sampler, (D3DSAMPLERSTATETYPE)type, value);
}

HRESULT SetTexture(Device *device, DWORD stage, Texture *texture)
{
    return Dev(device)->SetTexture(stage, texture ? static_cast<IDirect3DBaseTexture9 *>(Tex(texture)) : nullptr);
}

HRESULT SetTransform(Device *device, DWORD state, const void *m)
{
    return Dev(device)->SetTransform((D3DTRANSFORMSTATETYPE)state, static_cast<const D3DMATRIX *>(m));
}

HRESULT GetTransform(Device *device, DWORD state, void *m)
{
    return Dev(device)->GetTransform((D3DTRANSFORMSTATETYPE)state, static_cast<D3DMATRIX *>(m));
}

HRESULT MultiplyTransform(Device *device, DWORD state, const void *m)
{
    return Dev(device)->MultiplyTransform((D3DTRANSFORMSTATETYPE)state, static_cast<const D3DMATRIX *>(m));
}

HRESULT SetViewport(Device *device, const void *vp) { return Dev(device)->SetViewport(static_cast<const D3DVIEWPORT9 *>(vp)); }
HRESULT GetViewport(Device *device, void *vp) { return Dev(device)->GetViewport(static_cast<D3DVIEWPORT9 *>(vp)); }
HRESULT SetMaterial(Device *device, const void *m) { return Dev(device)->SetMaterial(static_cast<const D3DMATERIAL9 *>(m)); }
HRESULT GetMaterial(Device *device, void *m) { return Dev(device)->GetMaterial(static_cast<D3DMATERIAL9 *>(m)); }
HRESULT SetLight(Device *device, DWORD i, const void *l) { return Dev(device)->SetLight(i, static_cast<const D3DLIGHT9 *>(l)); }
HRESULT GetLight(Device *device, DWORD i, void *l) { return Dev(device)->GetLight(i, static_cast<D3DLIGHT9 *>(l)); }
HRESULT LightEnable(Device *device, DWORD i, BOOL e) { return Dev(device)->LightEnable(i, e); }
HRESULT GetLightEnable(Device *device, DWORD i, BOOL *e) { return Dev(device)->GetLightEnable(i, e); }
HRESULT SetClipPlane(Device *device, DWORD i, const float *p) { return Dev(device)->SetClipPlane(i, p); }
HRESULT GetClipPlane(Device *device, DWORD i, float *p) { return Dev(device)->GetClipPlane(i, p); }

HRESULT SetFVF(Device *device, DWORD fvf) { return Dev(device)->SetFVF(fvf); }
UINT FVFStride(DWORD fvf) { return rometal::FVFStride(fvf); }

HRESULT DrawPrimitiveUP(Device *device, DWORD type, UINT primitives, const void *vertices, UINT stride)
{
    return Dev(device)->DrawPrimitiveUP((D3DPRIMITIVETYPE)type, primitives, vertices, stride);
}

HRESULT DrawIndexedPrimitiveUP(Device *device, DWORD type, UINT vertexCount, UINT primitives, const WORD *indices,
                               const void *vertices, UINT stride)
{
    return Dev(device)->DrawIndexedPrimitiveUP((D3DPRIMITIVETYPE)type, 0, vertexCount, primitives, indices,
                                               D3DFMT_INDEX16, vertices, stride);
}

// ---- state blocks -------------------------------------------------------------------

HRESULT BeginStateBlock(Device *device) { return Dev(device)->BeginStateBlock(); }

HRESULT EndStateBlock(Device *device, StateBlock **out)
{
    IDirect3DStateBlock9 *sb = nullptr;
    HRESULT hr = Dev(device)->EndStateBlock(&sb);
    *out = reinterpret_cast<StateBlock *>(static_cast<rometal::StateBlock *>(sb));
    return hr;
}

HRESULT CreateStateBlock(Device *device, DWORD type, StateBlock **out)
{
    IDirect3DStateBlock9 *sb = nullptr;
    HRESULT hr = Dev(device)->CreateStateBlock((D3DSTATEBLOCKTYPE)type, &sb);
    *out = reinterpret_cast<StateBlock *>(static_cast<rometal::StateBlock *>(sb));
    return hr;
}

HRESULT ApplyStateBlock(StateBlock *block) { return Block(block)->Apply(); }
HRESULT CaptureStateBlock(StateBlock *block) { return Block(block)->Capture(); }
void Release(StateBlock *block) { if (block) Block(block)->Release(); }

} // namespace r9
