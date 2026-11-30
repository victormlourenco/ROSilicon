#include "stateblock.h"

#include <stdlib.h>

namespace rometal {

static const D3DRENDERSTATETYPE kPixelStates[] = {
    D3DRS_ZENABLE, D3DRS_FILLMODE, D3DRS_SHADEMODE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE,
    D3DRS_LASTPIXEL, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ZFUNC, D3DRS_ALPHAREF, D3DRS_ALPHAFUNC,
    D3DRS_DITHERENABLE, D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_FOGDENSITY, D3DRS_ALPHABLENDENABLE,
    D3DRS_DEPTHBIAS, D3DRS_STENCILENABLE, D3DRS_STENCILFAIL, D3DRS_STENCILZFAIL, D3DRS_STENCILPASS,
    D3DRS_STENCILFUNC, D3DRS_STENCILREF, D3DRS_STENCILMASK, D3DRS_STENCILWRITEMASK, D3DRS_TEXTUREFACTOR,
    D3DRS_WRAP0, D3DRS_WRAP1, D3DRS_WRAP2, D3DRS_WRAP3, D3DRS_WRAP4, D3DRS_WRAP5, D3DRS_WRAP6, D3DRS_WRAP7,
    D3DRS_WRAP8, D3DRS_WRAP9, D3DRS_WRAP10, D3DRS_WRAP11, D3DRS_WRAP12, D3DRS_WRAP13, D3DRS_WRAP14, D3DRS_WRAP15,
    D3DRS_COLORWRITEENABLE, D3DRS_BLENDOP, D3DRS_SCISSORTESTENABLE, D3DRS_SLOPESCALEDEPTHBIAS,
    D3DRS_ANTIALIASEDLINEENABLE, D3DRS_TWOSIDEDSTENCILMODE, D3DRS_CCW_STENCILFAIL, D3DRS_CCW_STENCILZFAIL,
    D3DRS_CCW_STENCILPASS, D3DRS_CCW_STENCILFUNC, D3DRS_COLORWRITEENABLE1, D3DRS_COLORWRITEENABLE2,
    D3DRS_COLORWRITEENABLE3, D3DRS_BLENDFACTOR, D3DRS_SRGBWRITEENABLE, D3DRS_SEPARATEALPHABLENDENABLE,
    D3DRS_SRCBLENDALPHA, D3DRS_DESTBLENDALPHA, D3DRS_BLENDOPALPHA,
};

static const D3DRENDERSTATETYPE kVertexStates[] = {
    D3DRS_CULLMODE, D3DRS_FOGENABLE, D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE, D3DRS_FOGSTART, D3DRS_FOGEND,
    D3DRS_FOGDENSITY, D3DRS_RANGEFOGENABLE, D3DRS_AMBIENT, D3DRS_COLORVERTEX, D3DRS_FOGVERTEXMODE,
    D3DRS_CLIPPING, D3DRS_LIGHTING, D3DRS_NORMALIZENORMALS, D3DRS_LOCALVIEWER, D3DRS_EMISSIVEMATERIALSOURCE,
    D3DRS_AMBIENTMATERIALSOURCE, D3DRS_DIFFUSEMATERIALSOURCE, D3DRS_SPECULARMATERIALSOURCE, D3DRS_VERTEXBLEND,
    D3DRS_CLIPPLANEENABLE, D3DRS_POINTSIZE, D3DRS_POINTSIZE_MIN, D3DRS_POINTSPRITEENABLE, D3DRS_POINTSCALEENABLE,
    D3DRS_POINTSCALE_A, D3DRS_POINTSCALE_B, D3DRS_POINTSCALE_C, D3DRS_MULTISAMPLEANTIALIAS, D3DRS_MULTISAMPLEMASK,
    D3DRS_PATCHEDGESTYLE, D3DRS_POINTSIZE_MAX, D3DRS_INDEXEDVERTEXBLENDENABLE, D3DRS_TWEENFACTOR,
    D3DRS_POSITIONDEGREE, D3DRS_NORMALDEGREE, D3DRS_MINTESSELLATIONLEVEL, D3DRS_MAXTESSELLATIONLEVEL,
    D3DRS_ADAPTIVETESS_X, D3DRS_ADAPTIVETESS_Y, D3DRS_ADAPTIVETESS_Z, D3DRS_ADAPTIVETESS_W,
    D3DRS_ENABLEADAPTIVETESSELLATION, D3DRS_SPECULARENABLE,
};

StateBlock::StateBlock(Device *device, D3DSTATEBLOCKTYPE type, bool recording) : m_device(device)
{
    memset(&m_mask, 0, sizeof(m_mask));
    m_state.Init();
    if (!recording) {
        FillMask(type);
        Capture();
    }
}

StateBlock::~StateBlock()
{
    m_state.ReleaseRefs();
    free(m_state.lights);
    free(m_state.lightSet);
    free(m_lightRecords);
}

void StateBlock::FillMask(D3DSTATEBLOCKTYPE type)
{
    bool all = type == D3DSBT_ALL;
    bool pixel = all || type == D3DSBT_PIXELSTATE;
    bool vertex = all || type == D3DSBT_VERTEXSTATE;
    if (all) {
        memset(m_mask.rs, 1, sizeof(m_mask.rs));
        memset(m_mask.tss, 1, sizeof(m_mask.tss));
        memset(m_mask.samp, 1, sizeof(m_mask.samp));
        memset(m_mask.textures, 1, sizeof(m_mask.textures));
        m_mask.world = m_mask.view = m_mask.proj = 1;
        memset(m_mask.tex, 1, sizeof(m_mask.tex));
        m_mask.viewport = m_mask.scissor = m_mask.material = 1;
        memset(m_mask.clip, 1, sizeof(m_mask.clip));
        m_mask.indices = 1;
        memset(m_mask.streams, 1, sizeof(m_mask.streams));
    }
    if (pixel) {
        for (D3DRENDERSTATETYPE s : kPixelStates) m_mask.rs[s] = 1;
        for (UINT st = 0; st < kStages; ++st)
            for (UINT t = 1; t < kStageStates; ++t)
                if (t != D3DTSS_TEXCOORDINDEX && t != D3DTSS_TEXTURETRANSFORMFLAGS) m_mask.tss[st][t] = 1;
        for (UINT s = 0; s < kSamplers; ++s)
            for (UINT t = 1; t < kSamplerStates; ++t)
                if (t != D3DSAMP_DMAPOFFSET) m_mask.samp[s][t] = 1;
        m_mask.ps = 1;
        memset(m_mask.psF, 1, sizeof(m_mask.psF));
        memset(m_mask.psI, 1, sizeof(m_mask.psI));
        memset(m_mask.psB, 1, sizeof(m_mask.psB));
    }
    if (vertex) {
        for (D3DRENDERSTATETYPE s : kVertexStates) m_mask.rs[s] = 1;
        for (UINT st = 0; st < kStages; ++st) {
            m_mask.tss[st][D3DTSS_TEXCOORDINDEX] = 1;
            m_mask.tss[st][D3DTSS_TEXTURETRANSFORMFLAGS] = 1;
        }
        for (UINT s = 0; s < kSamplers; ++s) m_mask.samp[s][D3DSAMP_DMAPOFFSET] = 1;
        m_mask.vs = 1;
        m_mask.fvf = m_mask.decl = 1;
        memset(m_mask.streamFreq, 1, sizeof(m_mask.streamFreq));
        memset(m_mask.vsF, 1, sizeof(m_mask.vsF));
        memset(m_mask.vsI, 1, sizeof(m_mask.vsI));
        memset(m_mask.vsB, 1, sizeof(m_mask.vsB));
        m_mask.allLights = 1;
    }
}

StateBlock::LightRecord *StateBlock::FindLightRecord(DWORD index, bool create)
{
    for (UINT i = 0; i < m_lightRecordCount; ++i)
        if (m_lightRecords[i].index == index) return &m_lightRecords[i];
    if (!create) return nullptr;
    if (m_lightRecordCount == m_lightRecordCap) {
        m_lightRecordCap = m_lightRecordCap ? m_lightRecordCap * 2 : 8;
        m_lightRecords = (LightRecord *)realloc(m_lightRecords, m_lightRecordCap * sizeof(LightRecord));
    }
    LightRecord *r = &m_lightRecords[m_lightRecordCount++];
    r->index = index;
    r->hasLight = r->hasEnable = false;
    return r;
}

template <class T>
static void SwapRef(T *&slot, T *value)
{
    if (slot == value) return;
    if (value) value->AddRefPrivate();
    if (slot) slot->ReleasePrivate();
    slot = value;
}

static void SwapTexture(IDirect3DBaseTexture9 *&slot, IDirect3DBaseTexture9 *value)
{
    if (slot == value) return;
    if (value) GetTextureBase(value)->AddRefPrivate();
    if (slot) GetTextureBase(slot)->ReleasePrivate();
    slot = value;
}

void StateBlock::RecordTexture(int idx, IDirect3DBaseTexture9 *tex)
{
    m_mask.textures[idx] = 1;
    SwapTexture(m_state.textures[idx], tex);
}

void StateBlock::RecordTransform(D3DTRANSFORMSTATETYPE s, const D3DMATRIX &m)
{
    if (s == D3DTS_WORLD) { m_mask.world = 1; m_state.world = m; }
    else if (s == D3DTS_VIEW) { m_mask.view = 1; m_state.view = m; }
    else if (s == D3DTS_PROJECTION) { m_mask.proj = 1; m_state.proj = m; }
    else if (s >= D3DTS_TEXTURE0 && s <= D3DTS_TEXTURE7) { m_mask.tex[s - D3DTS_TEXTURE0] = 1; m_state.tex[s - D3DTS_TEXTURE0] = m; }
}

void StateBlock::RecordLight(DWORD index, const D3DLIGHT9 &light)
{
    LightSlot *slot = m_state.Light(index, true);
    slot->light = light;
    FindLightRecord(index, true)->hasLight = true;
}

void StateBlock::RecordLightEnable(DWORD index, BOOL enable)
{
    LightSlot *slot = m_state.Light(index, true);
    slot->enabled = enable != FALSE;
    FindLightRecord(index, true)->hasEnable = true;
}

void StateBlock::RecordClipPlane(DWORD index, const float *plane)
{
    if (index >= 6) return;
    m_mask.clip[index] = 1;
    memcpy(m_state.clip[index], plane, sizeof(float) * 4);
}

void StateBlock::RecordFVF(DWORD fvf) { m_mask.fvf = 1; m_state.fvf = fvf; }
void StateBlock::RecordDecl(VertexDeclaration *decl) { m_mask.decl = 1; SwapRef(m_state.decl, decl); }

void StateBlock::RecordStream(UINT stream, VertexBuffer *vb, UINT offset, UINT stride)
{
    m_mask.streams[stream] = 1;
    SwapRef(m_state.streams[stream], vb);
    m_state.streamOffset[stream] = offset;
    m_state.streamStride[stream] = stride;
}

void StateBlock::RecordIndices(IndexBuffer *ib) { m_mask.indices = 1; SwapRef(m_state.indices, ib); }
void StateBlock::RecordVS(VertexShader *vs) { m_mask.vs = 1; SwapRef(m_state.vs, vs); }
void StateBlock::RecordPS(PixelShader *ps) { m_mask.ps = 1; SwapRef(m_state.ps, ps); }

void StateBlock::RecordVsF(UINT reg, const float *d, UINT n)
{
    for (UINT i = 0; i < n && reg + i < kVsConstants; ++i) { m_mask.vsF[reg + i] = 1; memcpy(m_state.vsF[reg + i], d + i * 4, 16); }
}
void StateBlock::RecordVsI(UINT reg, const int *d, UINT n)
{
    for (UINT i = 0; i < n && reg + i < 16; ++i) { m_mask.vsI[reg + i] = 1; memcpy(m_state.vsI[reg + i], d + i * 4, 16); }
}
void StateBlock::RecordVsB(UINT reg, const BOOL *d, UINT n)
{
    for (UINT i = 0; i < n && reg + i < 16; ++i) { m_mask.vsB[reg + i] = 1; m_state.vsB[reg + i] = d[i]; }
}
void StateBlock::RecordPsF(UINT reg, const float *d, UINT n)
{
    for (UINT i = 0; i < n && reg + i < kPsConstants; ++i) { m_mask.psF[reg + i] = 1; memcpy(m_state.psF[reg + i], d + i * 4, 16); }
}
void StateBlock::RecordPsI(UINT reg, const int *d, UINT n)
{
    for (UINT i = 0; i < n && reg + i < 16; ++i) { m_mask.psI[reg + i] = 1; memcpy(m_state.psI[reg + i], d + i * 4, 16); }
}
void StateBlock::RecordPsB(UINT reg, const BOOL *d, UINT n)
{
    for (UINT i = 0; i < n && reg + i < 16; ++i) { m_mask.psB[reg + i] = 1; m_state.psB[reg + i] = d[i]; }
}

HRESULT STDMETHODCALLTYPE StateBlock::Capture()
{
    const DeviceState &d = m_device->State();
    for (UINT i = 0; i < kRenderStates; ++i) if (m_mask.rs[i]) m_state.rs[i] = d.rs[i];
    for (UINT s = 0; s < kStages; ++s)
        for (UINT t = 0; t < kStageStates; ++t) if (m_mask.tss[s][t]) m_state.tss[s][t] = d.tss[s][t];
    for (UINT s = 0; s < kSamplers; ++s)
        for (UINT t = 0; t < kSamplerStates; ++t) if (m_mask.samp[s][t]) m_state.samp[s][t] = d.samp[s][t];
    for (UINT s = 0; s < kSamplers; ++s) if (m_mask.textures[s]) SwapTexture(m_state.textures[s], d.textures[s]);
    if (m_mask.world) m_state.world = d.world;
    if (m_mask.view) m_state.view = d.view;
    if (m_mask.proj) m_state.proj = d.proj;
    for (UINT s = 0; s < kStages; ++s) if (m_mask.tex[s]) m_state.tex[s] = d.tex[s];
    if (m_mask.viewport) m_state.viewport = d.viewport;
    if (m_mask.scissor) m_state.scissor = d.scissor;
    if (m_mask.material) m_state.material = d.material;
    for (UINT i = 0; i < 6; ++i) if (m_mask.clip[i]) memcpy(m_state.clip[i], d.clip[i], 16);
    if (m_mask.fvf) m_state.fvf = d.fvf;
    if (m_mask.decl) SwapRef(m_state.decl, d.decl);
    for (UINT s = 0; s < kStreams; ++s) {
        if (m_mask.streams[s]) {
            SwapRef(m_state.streams[s], d.streams[s]);
            m_state.streamOffset[s] = d.streamOffset[s];
            m_state.streamStride[s] = d.streamStride[s];
        }
        if (m_mask.streamFreq[s]) m_state.streamFreq[s] = d.streamFreq[s];
    }
    if (m_mask.indices) SwapRef(m_state.indices, d.indices);
    if (m_mask.vs) SwapRef(m_state.vs, d.vs);
    if (m_mask.ps) SwapRef(m_state.ps, d.ps);
    for (UINT i = 0; i < kVsConstants; ++i) if (m_mask.vsF[i]) memcpy(m_state.vsF[i], d.vsF[i], 16);
    for (UINT i = 0; i < 16; ++i) {
        if (m_mask.vsI[i]) memcpy(m_state.vsI[i], d.vsI[i], 16);
        if (m_mask.vsB[i]) m_state.vsB[i] = d.vsB[i];
        if (m_mask.psI[i]) memcpy(m_state.psI[i], d.psI[i], 16);
        if (m_mask.psB[i]) m_state.psB[i] = d.psB[i];
    }
    for (UINT i = 0; i < kPsConstants; ++i) if (m_mask.psF[i]) memcpy(m_state.psF[i], d.psF[i], 16);

    if (m_mask.allLights) {
        for (UINT i = 0; i < d.lightCount; ++i) {
            if (!d.lightSet[i]) continue;
            LightSlot *slot = m_state.Light(i, true);
            *slot = d.lights[i];
            LightRecord *r = FindLightRecord(i, true);
            r->hasLight = r->hasEnable = true;
        }
    } else {
        for (UINT i = 0; i < m_lightRecordCount; ++i) {
            DWORD idx = m_lightRecords[i].index;
            if (idx >= d.lightCount || !d.lightSet[idx]) continue;
            LightSlot *slot = m_state.Light(idx, true);
            if (m_lightRecords[i].hasLight) slot->light = d.lights[idx].light;
            if (m_lightRecords[i].hasEnable) slot->enabled = d.lights[idx].enabled;
        }
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE StateBlock::Apply()
{
    Device *d = m_device;
    for (UINT i = 0; i < kRenderStates; ++i) if (m_mask.rs[i]) d->SetRenderState((D3DRENDERSTATETYPE)i, m_state.rs[i]);
    for (UINT s = 0; s < kStages; ++s)
        for (UINT t = 0; t < kStageStates; ++t)
            if (m_mask.tss[s][t]) d->SetTextureStageState(s, (D3DTEXTURESTAGESTATETYPE)t, m_state.tss[s][t]);
    for (UINT s = 0; s < kSamplers; ++s) {
        DWORD sampler = s < 16 ? s : 256 + (s - 16);
        for (UINT t = 0; t < kSamplerStates; ++t)
            if (m_mask.samp[s][t]) d->SetSamplerState(sampler, (D3DSAMPLERSTATETYPE)t, m_state.samp[s][t]);
        if (m_mask.textures[s]) d->SetTexture(sampler, m_state.textures[s]);
    }
    if (m_mask.world) d->SetTransform(D3DTS_WORLD, &m_state.world);
    if (m_mask.view) d->SetTransform(D3DTS_VIEW, &m_state.view);
    if (m_mask.proj) d->SetTransform(D3DTS_PROJECTION, &m_state.proj);
    for (UINT s = 0; s < kStages; ++s)
        if (m_mask.tex[s]) d->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + s), &m_state.tex[s]);
    if (m_mask.viewport) d->SetViewport(&m_state.viewport);
    if (m_mask.scissor) d->SetScissorRect(&m_state.scissor);
    if (m_mask.material) d->SetMaterial(&m_state.material);
    for (UINT i = 0; i < 6; ++i) if (m_mask.clip[i]) d->SetClipPlane(i, m_state.clip[i]);
    if (m_mask.decl) d->SetVertexDeclaration(m_state.decl);
    if (m_mask.fvf && (m_state.fvf || !m_mask.decl)) d->SetFVF(m_state.fvf);
    for (UINT s = 0; s < kStreams; ++s) {
        if (m_mask.streams[s]) d->SetStreamSource(s, m_state.streams[s], m_state.streamOffset[s], m_state.streamStride[s]);
        if (m_mask.streamFreq[s]) d->SetStreamSourceFreq(s, m_state.streamFreq[s]);
    }
    if (m_mask.indices) d->SetIndices(m_state.indices);
    if (m_mask.vs) d->SetVertexShader(m_state.vs);
    if (m_mask.ps) d->SetPixelShader(m_state.ps);
    for (UINT i = 0; i < kVsConstants; ++i) if (m_mask.vsF[i]) d->SetVertexShaderConstantF(i, m_state.vsF[i], 1);
    for (UINT i = 0; i < 16; ++i) {
        if (m_mask.vsI[i]) d->SetVertexShaderConstantI(i, m_state.vsI[i], 1);
        if (m_mask.vsB[i]) d->SetVertexShaderConstantB(i, &m_state.vsB[i], 1);
        if (m_mask.psI[i]) d->SetPixelShaderConstantI(i, m_state.psI[i], 1);
        if (m_mask.psB[i]) d->SetPixelShaderConstantB(i, &m_state.psB[i], 1);
    }
    for (UINT i = 0; i < kPsConstants; ++i) if (m_mask.psF[i]) d->SetPixelShaderConstantF(i, m_state.psF[i], 1);
    for (UINT i = 0; i < m_lightRecordCount; ++i) {
        DWORD idx = m_lightRecords[i].index;
        LightSlot *slot = m_state.Light(idx, false);
        if (!slot) continue;
        if (m_lightRecords[i].hasLight) d->SetLight(idx, &slot->light);
        if (m_lightRecords[i].hasEnable) d->LightEnable(idx, slot->enabled);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE StateBlock::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DStateBlock9)) {
        *out = static_cast<IDirect3DStateBlock9 *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE StateBlock::AddRef()
{
    ULONG r = AddRefPublic();
    if (r == 1) m_device->AddRef();
    return r;
}

ULONG STDMETHODCALLTYPE StateBlock::Release()
{
    Device *d = m_device;
    ULONG r = ReleasePublic();
    if (r == 0) d->Release();
    return r;
}

HRESULT STDMETHODCALLTYPE StateBlock::GetDevice(IDirect3DDevice9 **device)
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = m_device;
    m_device->AddRef();
    return D3D_OK;
}

} // namespace rometal
