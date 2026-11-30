// The Direct3D 9 device: D3D9's state machine, translated at draw time into
// the handful of constant blocks and pipeline settings ROMetal's
// fixed-function shaders take.
#pragma once

#include "common.h"
#include "resources.h"

namespace rometal {

class Interface;
class SwapChain;
class StateBlock;

constexpr UINT kStages = 8;           // texture stages ROMetal draws with
constexpr UINT kSamplers = 21;        // 16 pixel + DMAP + 4 vertex, D3D9's numbering folded
constexpr UINT kStreams = 16;
constexpr UINT kRenderStates = 256;
constexpr UINT kStageStates = 33;
constexpr UINT kSamplerStates = 14;
constexpr UINT kMaxRenderTargets = 4;
constexpr UINT kVsConstants = 256;
constexpr UINT kPsConstants = 224;

// D3DSAMP index for D3D9's sampler numbering: 0..15, D3DDMAPSAMPLER (256),
// D3DVERTEXTEXTURESAMPLER0..3 (257..260).
inline int SamplerIndex(DWORD sampler) {
    if (sampler < 16) return (int)sampler;
    if (sampler >= 256 && sampler <= 260) return 16 + (int)(sampler - 256);
    return -1;
}

struct LightSlot {
    D3DLIGHT9 light;
    bool enabled;
};

// D3D9's device state. State blocks hold one of these too, together with a
// mask of which parts they captured.
struct DeviceState {
    DWORD rs[kRenderStates];
    DWORD tss[kStages][kStageStates];
    DWORD samp[kSamplers][kSamplerStates];
    IDirect3DBaseTexture9 *textures[kSamplers]; // privately referenced
    D3DMATRIX world, view, proj, tex[kStages];
    D3DVIEWPORT9 viewport;
    RECT scissor;
    D3DMATERIAL9 material;
    LightSlot *lights; // growable, indexed by D3D light index
    UINT lightCount;   // slots allocated
    bool *lightSet;    // whether SetLight/LightEnable ever touched the slot
    float clip[6][4];
    DWORD fvf;
    VertexDeclaration *decl;          // privately referenced
    VertexBuffer *streams[kStreams];  // privately referenced
    UINT streamOffset[kStreams], streamStride[kStreams], streamFreq[kStreams];
    IndexBuffer *indices;             // privately referenced
    VertexShader *vs;                 // privately referenced
    PixelShader *ps;                  // privately referenced
    float vsF[kVsConstants][4];
    int vsI[16][4];
    BOOL vsB[16];
    float psF[kPsConstants][4];
    int psI[16][4];
    BOOL psB[16];

    void Init();
    void ReleaseRefs();
    LightSlot *Light(DWORD index, bool create);
};

class Device final : public IDirect3DDevice9Ex {
public:
    // `ex` for CreateDeviceEx: only then does QueryInterface hand out
    // IDirect3DDevice9Ex. The object is the same either way.
    Device(Interface *d3d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, bool ex);
    ~Device();
    HRESULT Init(D3DPRESENT_PARAMETERS *pp);

    // ---- IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // ---- IDirect3DDevice9
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override;
    UINT STDMETHODCALLTYPE GetAvailableTextureMem() override;
    HRESULT STDMETHODCALLTYPE EvictManagedResources() override;
    HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D9 **d3d9) override;
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9 *caps) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(UINT swapchain, D3DDISPLAYMODE *mode) override;
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS *params) override;
    HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT x, UINT y, IDirect3DSurface9 *bitmap) override;
    void STDMETHODCALLTYPE SetCursorPosition(int x, int y, DWORD flags) override;
    BOOL STDMETHODCALLTYPE ShowCursor(BOOL show) override;
    HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS *pp, IDirect3DSwapChain9 **swapchain) override;
    HRESULT STDMETHODCALLTYPE GetSwapChain(UINT index, IDirect3DSwapChain9 **swapchain) override;
    UINT STDMETHODCALLTYPE GetNumberOfSwapChains() override;
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS *pp) override;
    HRESULT STDMETHODCALLTYPE Present(const RECT *src, const RECT *dst, HWND wnd, const RGNDATA *dirty) override;
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT swapchain, UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **bb) override;
    HRESULT STDMETHODCALLTYPE GetRasterStatus(UINT swapchain, D3DRASTER_STATUS *status) override;
    HRESULT STDMETHODCALLTYPE SetDialogBoxMode(BOOL enable) override;
    void STDMETHODCALLTYPE SetGammaRamp(UINT swapchain, DWORD flags, const D3DGAMMARAMP *ramp) override;
    void STDMETHODCALLTYPE GetGammaRamp(UINT swapchain, D3DGAMMARAMP *ramp) override;
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9 **tex, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT w, UINT h, UINT d, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DVolumeTexture9 **tex, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DCubeTexture9 **tex, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9 **vb, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DIndexBuffer9 **ib, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL lockable, IDirect3DSurface9 **surface, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality, BOOL discard, IDirect3DSurface9 **surface, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE UpdateSurface(IDirect3DSurface9 *src, const RECT *srcRect, IDirect3DSurface9 *dst, const POINT *dstPoint) override;
    HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture9 *src, IDirect3DBaseTexture9 *dst) override;
    HRESULT STDMETHODCALLTYPE GetRenderTargetData(IDirect3DSurface9 *rt, IDirect3DSurface9 *dst) override;
    HRESULT STDMETHODCALLTYPE GetFrontBufferData(UINT swapchain, IDirect3DSurface9 *dst) override;
    HRESULT STDMETHODCALLTYPE StretchRect(IDirect3DSurface9 *src, const RECT *srcRect, IDirect3DSurface9 *dst, const RECT *dstRect, D3DTEXTUREFILTERTYPE filter) override;
    HRESULT STDMETHODCALLTYPE ColorFill(IDirect3DSurface9 *surface, const RECT *rect, D3DCOLOR color) override;
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurface(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool, IDirect3DSurface9 **surface, HANDLE *shared) override;
    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD index, IDirect3DSurface9 *rt) override;
    HRESULT STDMETHODCALLTYPE GetRenderTarget(DWORD index, IDirect3DSurface9 **rt) override;
    HRESULT STDMETHODCALLTYPE SetDepthStencilSurface(IDirect3DSurface9 *ds) override;
    HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface9 **ds) override;
    HRESULT STDMETHODCALLTYPE BeginScene() override;
    HRESULT STDMETHODCALLTYPE EndScene() override;
    HRESULT STDMETHODCALLTYPE Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) override;
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m) override;
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX *m) override;
    HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX *m) override;
    HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT9 *vp) override;
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT9 *vp) override;
    HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL9 *m) override;
    HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL9 *m) override;
    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT9 *light) override;
    HRESULT STDMETHODCALLTYPE GetLight(DWORD index, D3DLIGHT9 *light) override;
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD index, BOOL enable) override;
    HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD index, BOOL *enable) override;
    HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD index, const float *plane) override;
    HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD index, float *plane) override;
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override;
    HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE state, DWORD *value) override;
    HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE type, IDirect3DStateBlock9 **sb) override;
    HRESULT STDMETHODCALLTYPE BeginStateBlock() override;
    HRESULT STDMETHODCALLTYPE EndStateBlock(IDirect3DStateBlock9 **sb) override;
    HRESULT STDMETHODCALLTYPE SetClipStatus(const D3DCLIPSTATUS9 *status) override;
    HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS9 *status) override;
    HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage, IDirect3DBaseTexture9 **tex) override;
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, IDirect3DBaseTexture9 *tex) override;
    HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD *value) override;
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) override;
    HRESULT STDMETHODCALLTYPE GetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD *value) override;
    HRESULT STDMETHODCALLTYPE SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) override;
    HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD *passes) override;
    HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT palette, const PALETTEENTRY *entries) override;
    HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT palette, PALETTEENTRY *entries) override;
    HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT palette) override;
    HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT *palette) override;
    HRESULT STDMETHODCALLTYPE SetScissorRect(const RECT *rect) override;
    HRESULT STDMETHODCALLTYPE GetScissorRect(RECT *rect) override;
    HRESULT STDMETHODCALLTYPE SetSoftwareVertexProcessing(BOOL software) override;
    BOOL STDMETHODCALLTYPE GetSoftwareVertexProcessing() override;
    HRESULT STDMETHODCALLTYPE SetNPatchMode(float segments) override;
    float STDMETHODCALLTYPE GetNPatchMode() override;
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT numVertices, UINT startIndex, UINT count) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void *data, UINT stride) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT minIndex, UINT numVertices, UINT count, const void *indices, D3DFORMAT indexFormat, const void *data, UINT stride) override;
    HRESULT STDMETHODCALLTYPE ProcessVertices(UINT srcStart, UINT dstIndex, UINT count, IDirect3DVertexBuffer9 *dst, IDirect3DVertexDeclaration9 *decl, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE CreateVertexDeclaration(const D3DVERTEXELEMENT9 *elements, IDirect3DVertexDeclaration9 **decl) override;
    HRESULT STDMETHODCALLTYPE SetVertexDeclaration(IDirect3DVertexDeclaration9 *decl) override;
    HRESULT STDMETHODCALLTYPE GetVertexDeclaration(IDirect3DVertexDeclaration9 **decl) override;
    HRESULT STDMETHODCALLTYPE SetFVF(DWORD fvf) override;
    HRESULT STDMETHODCALLTYPE GetFVF(DWORD *fvf) override;
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD *code, IDirect3DVertexShader9 **shader) override;
    HRESULT STDMETHODCALLTYPE SetVertexShader(IDirect3DVertexShader9 *shader) override;
    HRESULT STDMETHODCALLTYPE GetVertexShader(IDirect3DVertexShader9 **shader) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantF(UINT reg, const float *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantF(UINT reg, float *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantI(UINT reg, const int *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantI(UINT reg, int *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantB(UINT reg, const BOOL *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantB(UINT reg, BOOL *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetStreamSource(UINT stream, IDirect3DVertexBuffer9 *vb, UINT offset, UINT stride) override;
    HRESULT STDMETHODCALLTYPE GetStreamSource(UINT stream, IDirect3DVertexBuffer9 **vb, UINT *offset, UINT *stride) override;
    HRESULT STDMETHODCALLTYPE SetStreamSourceFreq(UINT stream, UINT divider) override;
    HRESULT STDMETHODCALLTYPE GetStreamSourceFreq(UINT stream, UINT *divider) override;
    HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer9 *ib) override;
    HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer9 **ib) override;
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD *code, IDirect3DPixelShader9 **shader) override;
    HRESULT STDMETHODCALLTYPE SetPixelShader(IDirect3DPixelShader9 *shader) override;
    HRESULT STDMETHODCALLTYPE GetPixelShader(IDirect3DPixelShader9 **shader) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantF(UINT reg, const float *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantF(UINT reg, float *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantI(UINT reg, const int *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantI(UINT reg, int *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantB(UINT reg, const BOOL *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantB(UINT reg, BOOL *data, UINT count) override;
    HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT handle, const float *segments, const D3DRECTPATCH_INFO *info) override;
    HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT handle, const float *segments, const D3DTRIPATCH_INFO *info) override;
    HRESULT STDMETHODCALLTYPE DeletePatch(UINT handle) override;
    HRESULT STDMETHODCALLTYPE CreateQuery(D3DQUERYTYPE type, IDirect3DQuery9 **query) override;

    // ---- IDirect3DDevice9Ex
    HRESULT STDMETHODCALLTYPE SetConvolutionMonoKernel(UINT w, UINT h, float *rows, float *columns) override;
    HRESULT STDMETHODCALLTYPE ComposeRects(IDirect3DSurface9 *src, IDirect3DSurface9 *dst, IDirect3DVertexBuffer9 *srcDescs,
                                           UINT count, IDirect3DVertexBuffer9 *dstDescs, D3DCOMPOSERECTSOP op, INT x, INT y) override;
    HRESULT STDMETHODCALLTYPE PresentEx(const RECT *src, const RECT *dst, HWND wnd, const RGNDATA *dirty, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetGPUThreadPriority(INT *priority) override;
    HRESULT STDMETHODCALLTYPE SetGPUThreadPriority(INT priority) override;
    HRESULT STDMETHODCALLTYPE WaitForVBlank(UINT swapchain) override;
    HRESULT STDMETHODCALLTYPE CheckResourceResidency(IDirect3DResource9 **resources, UINT32 count) override;
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT latency) override;
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT *latency) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceState(HWND wnd) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTargetEx(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality,
                                                   BOOL lockable, IDirect3DSurface9 **surface, HANDLE *shared, DWORD usage) override;
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurfaceEx(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool,
                                                            IDirect3DSurface9 **surface, HANDLE *shared, DWORD usage) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurfaceEx(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD quality,
                                                          BOOL discard, IDirect3DSurface9 **surface, HANDLE *shared, DWORD usage) override;
    HRESULT STDMETHODCALLTYPE ResetEx(D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *mode) override;
    HRESULT STDMETHODCALLTYPE GetDisplayModeEx(UINT swapchain, D3DDISPLAYMODEEX *mode, D3DDISPLAYROTATION *rotation) override;

    // ---- for resources, swapchains and state blocks
    CmdStream &Stream() { return m_stream; }
    IdAllocator &TextureIds() { return m_textureIds; }
    IdAllocator &BufferIds() { return m_bufferIds; }
    IdAllocator &SwapchainIds() { return m_swapchainIds; }
    // ROMTL_TEX_DISPLAY_SCALED for a render target or depth buffer the
    // implicit backbuffer's size, 0 for anything else.
    uint32_t DisplayScaledFlag(UINT w, UINT h, DWORD usage) const;
    void Lock() { if (m_multithreaded) EnterCriticalSection(&m_cs); }
    void Unlock() { if (m_multithreaded) LeaveCriticalSection(&m_cs); }
    // Executes everything recorded and waits for the GPU: what a readback needs.
    void FlushAndWait();
    // The client released a resource; drop the device's own bindings of it.
    void OnTextureDestroyed(uint32_t gpuId);
    void OnBufferDestroyed(uint32_t gpuId);
    const DeviceState &State() const { return m_state; }
    bool Recording() const { return m_recording != nullptr; }
    const D3DCAPS9 &Caps() const { return m_caps; }
    Interface *D3D() const { return m_d3d; }

    // Serialises the device for clients that created it MULTITHREADED.
    struct ScopedLock {
        explicit ScopedLock(Device *d) : m_d(d) { d->Lock(); }
        ~ScopedLock() { m_d->Unlock(); }
        Device *m_d;
    };

private:
    friend class StateBlock;
    friend class SwapChain;

    HRESULT CreateSurfaceInternal(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool, DWORD usage, BOOL lockable,
                                  IDirect3DSurface9 **out);
    void ResetState();
    void SetDefaultTargets();
    void SetTextureBinding(DWORD index, IDirect3DBaseTexture9 *tex);

    // Translate dirty D3D9 state into commands. `stride` is the vertex
    // stride the draw uses; `rhw` follows from the layout.
    bool PrepareDraw(UINT stride);
    void EmitTargets();
    void EmitBlend();
    void EmitDepthStencil();
    void EmitRaster();
    void EmitViewport();
    void EmitScissor();
    void EmitTextures();
    void EmitSamplers();
    void EmitTransform();
    void EmitFixed(UINT stride);
    void EmitLights();
    void EmitPixel();
    const VertexLayout *CurrentLayout();

    // Dirty bits: what has changed since the last draw.
    enum : uint32_t {
        D_TARGETS = 1u << 0, D_BLEND = 1u << 1, D_DEPTH = 1u << 2, D_RASTER = 1u << 3,
        D_VIEWPORT = 1u << 4, D_SCISSOR = 1u << 5, D_TEXTURES = 1u << 6, D_SAMPLERS = 1u << 7,
        D_TRANSFORM = 1u << 8, D_FIXED = 1u << 9, D_LIGHTS = 1u << 10, D_PIXEL = 1u << 11,
        D_LAYOUT = 1u << 12, D_ALL = 0x1fffu,
    };
    void Dirty(uint32_t bits) { m_dirty |= bits; }
    void DirtyRenderState(D3DRENDERSTATETYPE state);
    void DirtyStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type);

    volatile LONG m_refs = 1;
    Interface *m_d3d;
    bool m_ex;
    UINT m_maxFrameLatency = 3;
    INT m_gpuThreadPriority = 0;
    D3DDEVICE_CREATION_PARAMETERS m_create;
    D3DCAPS9 m_caps;
    bool m_multithreaded;
    CRITICAL_SECTION m_cs;

    CmdStream m_stream;
    IdAllocator m_textureIds, m_bufferIds, m_swapchainIds;

    SwapChain *m_swapchain = nullptr; // the implicit one
    Surface *m_autoDepth = nullptr;   // the implicit depth buffer, privately referenced

    DeviceState m_state;
    Surface *m_rt[kMaxRenderTargets] = {};
    Surface *m_ds = nullptr;
    StateBlock *m_recording = nullptr;
    BOOL m_softwareVP = FALSE;
    float m_npatch = 0.0f;
    UINT m_texturePalette = 0;

    uint32_t m_dirty = D_ALL;
    uint32_t m_dirtyTextureMask = 0xff, m_dirtySamplerMask = 0xff;

    // What the stream last said, so unchanged state is not re-sent.
    uint32_t m_sentColorId = UINT32_MAX, m_sentDepthId = UINT32_MAX;
    uint32_t m_sentTexture[kStages];
    uint32_t m_sentVb = UINT32_MAX, m_sentVbOffset = UINT32_MAX;
    uint32_t m_sentIb = UINT32_MAX, m_sentIbSize = 0;
    UINT m_layoutStride = 0;
    bool m_layoutRhw = false;
    romtl_vs_transform m_xf;
    romtl_vs_fixed m_fixed;
    romtl_ps_constants m_ps;
    bool m_xfSent = false, m_fixedSent = false, m_psSent = false;
    struct LayoutCacheEntry { bool valid; DWORD fvf; VertexLayout layout; };
    static constexpr UINT kLayoutCache = 8;
    LayoutCacheEntry m_layoutCache[kLayoutCache] = {};
    UINT m_layoutCacheNext = 0;
    bool m_inScene = false;
};

} // namespace rometal
