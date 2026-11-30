#pragma once

#include "device.h"

namespace rometal {

// A snapshot of some part of the device state: what Capture copies and Apply
// sets back. The mask says which parts; the values sit in a DeviceState of
// the block's own. Apply goes through the device's ordinary setters, so the
// device's dirty tracking sees everything it changes.
class StateBlock final : public IDirect3DStateBlock9, public RefCounted {
public:
    // Recording (BeginStateBlock) starts with an empty mask; CreateStateBlock
    // fills it for the type and captures.
    StateBlock(Device *device, D3DSTATEBLOCKTYPE type, bool recording);
    ~StateBlock() override;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    HRESULT STDMETHODCALLTYPE Capture() override;
    HRESULT STDMETHODCALLTYPE Apply() override;

    // While recording, the device's setters land here instead.
    void RecordRenderState(D3DRENDERSTATETYPE s, DWORD v) { m_mask.rs[s] = 1; m_state.rs[s] = v; }
    void RecordStageState(DWORD stage, DWORD type, DWORD v) { m_mask.tss[stage][type] = 1; m_state.tss[stage][type] = v; }
    void RecordSamplerState(int idx, DWORD type, DWORD v) { m_mask.samp[idx][type] = 1; m_state.samp[idx][type] = v; }
    void RecordTexture(int idx, IDirect3DBaseTexture9 *tex);
    void RecordTransform(D3DTRANSFORMSTATETYPE s, const D3DMATRIX &m);
    void RecordViewport(const D3DVIEWPORT9 &vp) { m_mask.viewport = 1; m_state.viewport = vp; }
    void RecordScissor(const RECT &r) { m_mask.scissor = 1; m_state.scissor = r; }
    void RecordMaterial(const D3DMATERIAL9 &m) { m_mask.material = 1; m_state.material = m; }
    void RecordLight(DWORD index, const D3DLIGHT9 &light);
    void RecordLightEnable(DWORD index, BOOL enable);
    void RecordClipPlane(DWORD index, const float *plane);
    void RecordFVF(DWORD fvf);
    void RecordDecl(VertexDeclaration *decl);
    void RecordStream(UINT stream, VertexBuffer *vb, UINT offset, UINT stride);
    void RecordStreamFreq(UINT stream, UINT freq) { m_mask.streamFreq[stream] = 1; m_state.streamFreq[stream] = freq; }
    void RecordIndices(IndexBuffer *ib);
    void RecordVS(VertexShader *vs);
    void RecordPS(PixelShader *ps);
    void RecordVsF(UINT reg, const float *data, UINT count);
    void RecordVsI(UINT reg, const int *data, UINT count);
    void RecordVsB(UINT reg, const BOOL *data, UINT count);
    void RecordPsF(UINT reg, const float *data, UINT count);
    void RecordPsI(UINT reg, const int *data, UINT count);
    void RecordPsB(UINT reg, const BOOL *data, UINT count);

private:
    struct Mask {
        uint8_t rs[kRenderStates];
        uint8_t tss[kStages][kStageStates];
        uint8_t samp[kSamplers][kSamplerStates];
        uint8_t textures[kSamplers];
        uint8_t world, view, proj, tex[kStages];
        uint8_t viewport, scissor, material;
        uint8_t clip[6];
        uint8_t fvf, decl, indices, vs, ps;
        uint8_t streams[kStreams], streamFreq[kStreams];
        uint8_t vsF[kVsConstants], vsI[16], vsB[16];
        uint8_t psF[kPsConstants], psI[16], psB[16];
        uint8_t allLights; // capture every light the device has
    };

    void FillMask(D3DSTATEBLOCKTYPE type);

    Device *m_device;
    Mask m_mask;
    DeviceState m_state;
    // Lights recorded explicitly: index, and which parts.
    struct LightRecord { DWORD index; bool hasLight; bool hasEnable; };
    LightRecord *m_lightRecords = nullptr;
    UINT m_lightRecordCount = 0, m_lightRecordCap = 0;
    LightRecord *FindLightRecord(DWORD index, bool create);
};

} // namespace rometal
