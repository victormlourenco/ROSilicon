#pragma once

#include "device.h"

namespace rometal {

// A window, the backbuffer drawn for it, and the CAMetalLayer rometal.so
// presents into. The backbuffer is an ordinary render target texture; Present
// draws it into the layer's drawable, so a backbuffer that is not the
// window's size is scaled rather than cropped.
class SwapChain final : public IDirect3DSwapChain9Ex, public RefCounted {
public:
    SwapChain(Device *device, bool implicit);
    ~SwapChain() override;
    HRESULT Init(D3DPRESENT_PARAMETERS *pp, HWND focus);
    // Drops backbuffers and window, ahead of Reset or destruction.
    void Teardown();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE Present(const RECT *src, const RECT *dst, HWND wnd, const RGNDATA *dirty, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetFrontBufferData(IDirect3DSurface9 *dst) override;
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **bb) override;
    HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS *status) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE *mode) override;
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **device) override;
    HRESULT STDMETHODCALLTYPE GetPresentParameters(D3DPRESENT_PARAMETERS *pp) override;
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT *count) override;
    HRESULT STDMETHODCALLTYPE GetPresentStats(D3DPRESENTSTATS *stats) override;
    HRESULT STDMETHODCALLTYPE GetDisplayModeEx(D3DDISPLAYMODEEX *mode, D3DDISPLAYROTATION *rotation) override;

    Surface *BackBuffer() const { return m_backbuffer; }
    const D3DPRESENT_PARAMETERS &Params() const { return m_pp; }
    void SetGammaRamp(const D3DGAMMARAMP *ramp) { m_gamma = *ramp; }
    const D3DGAMMARAMP &GammaRamp() const { return m_gamma; }

    // Called by the window hook a fullscreen swapchain installs.
    void OnActivate(bool active);
    // Fits the window to the backbuffer again, without touching the mode.
    void RefitWindow();

private:
    void EnterFullscreen();
    void LeaveFullscreen();
    void SetDisplayMode();
    void FitWindow(HWND insertAfter, UINT flags);
    void CheckFullscreenWindow();

    Device *m_device;
    bool m_implicit;
    D3DPRESENT_PARAMETERS m_pp;
    HWND m_window = nullptr;
    uint32_t m_id = 0;
    bool m_attached = false;
    bool m_fullscreen = false;
    LONG m_savedStyle = 0, m_savedExStyle = 0;
    RECT m_savedRect = {};
    Surface *m_backbuffer = nullptr; // privately referenced
    D3DGAMMARAMP m_gamma;
    UINT m_presentCount = 0;
    // Present's watch over a fullscreen window: whether it was in front at
    // the last look, when to look next, and when to refit it unconditionally.
    bool m_wasForeground = false;
    DWORD m_nextWindowCheck = 0;
    DWORD m_refitAt = 0;
    bool m_hookReportedLost = false;
};

} // namespace rometal
