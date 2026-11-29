#include "swapchain.h"
#include "interface.h"

namespace rometal {

SwapChain::SwapChain(Device *device, bool implicit) : m_device(device), m_implicit(implicit)
{
    memset(&m_pp, 0, sizeof(m_pp));
    for (int i = 0; i < 256; ++i) {
        WORD v = (WORD)(i * 257);
        m_gamma.red[i] = m_gamma.green[i] = m_gamma.blue[i] = v;
    }
}

SwapChain::~SwapChain()
{
    Teardown();
}

void SwapChain::Teardown()
{
    if (m_backbuffer) {
        m_backbuffer->ReleaseBound();
        m_backbuffer = nullptr;
    }
    if (m_attached) {
        // Wine's Mac driver is only ever called from the client's thread, so
        // this is a call of its own rather than a command for rometal.so's.
        m_device->Stream().Submit(ROMTL_SUBMIT_COMMIT | ROMTL_SUBMIT_DRAIN);
        romtl_detach_window_params dp = { m_id, 0 };
        BridgeCall(ROMTL_CALL_DETACH_WINDOW, &dp);
        m_attached = false;
    }
    if (m_id) {
        m_device->SwapchainIds().Free(m_id);
        m_id = 0;
    }
    LeaveFullscreen();
}

static D3DFORMAT ResolveBackBufferFormat(D3DFORMAT f)
{
    switch ((DWORD)f) {
    case D3DFMT_UNKNOWN: return D3DFMT_X8R8G8B8;
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_R5G6B5:
    case D3DFMT_A1R5G5B5: case D3DFMT_X1R5G5B5: return f;
    default: return D3DFMT_X8R8G8B8;
    }
}

HRESULT SwapChain::Init(D3DPRESENT_PARAMETERS *pp, HWND focus)
{
    HWND window = pp->hDeviceWindow ? pp->hDeviceWindow : focus;
    if (!window) return D3DERR_INVALIDCALL;

    if (pp->Windowed && (!pp->BackBufferWidth || !pp->BackBufferHeight)) {
        RECT rc;
        GetClientRect(window, &rc);
        if (!pp->BackBufferWidth) pp->BackBufferWidth = rc.right > 0 ? rc.right : 1;
        if (!pp->BackBufferHeight) pp->BackBufferHeight = rc.bottom > 0 ? rc.bottom : 1;
    }
    if (!pp->BackBufferWidth) pp->BackBufferWidth = 640;
    if (!pp->BackBufferHeight) pp->BackBufferHeight = 480;
    pp->BackBufferFormat = ResolveBackBufferFormat(pp->BackBufferFormat);
    if (!pp->BackBufferCount) pp->BackBufferCount = 1;
    if (pp->MultiSampleType != D3DMULTISAMPLE_NONE) {
        RLOG_WARN_ONCE("multisampling (%u) is not supported; rendering without it", pp->MultiSampleType);
        pp->MultiSampleType = D3DMULTISAMPLE_NONE;
        pp->MultiSampleQuality = 0;
    }
    m_pp = *pp;
    m_window = window;

    if (!pp->Windowed) EnterFullscreen();

    // The backbuffer: a render target like any other, which is what lets the
    // client lock it, StretchRect from it and set it back as a target.
    D3DSURFACE_DESC d;
    d.Format = pp->BackBufferFormat;
    d.Type = D3DRTYPE_SURFACE;
    d.Usage = D3DUSAGE_RENDERTARGET;
    d.Pool = D3DPOOL_DEFAULT;
    d.MultiSampleType = D3DMULTISAMPLE_NONE;
    d.MultiSampleQuality = 0;
    d.Width = pp->BackBufferWidth;
    d.Height = pp->BackBufferHeight;
    uint32_t id = m_device->TextureIds().Alloc();
    romtl_cmd_create_texture *c = m_device->Stream().Cmd<romtl_cmd_create_texture>(ROMTL_OP_CREATE_TEXTURE);
    c->id = id;
    c->format = GetFormatInfo(d.Format).romtl;
    c->width = d.Width;
    c->height = d.Height;
    c->levels = 1;
    c->flags = ROMTL_TEX_RENDER_TARGET;
    m_backbuffer = new Surface(m_device, nullptr, static_cast<IDirect3DSwapChain9Ex *>(this), d, id, 0, 0, true);
    // Owned by the swapchain alone: drop the creation reference for a bound one.
    m_backbuffer->AddRefBound();
    m_backbuffer->ReleasePublic();

    if (!m_id) m_id = m_device->SwapchainIds().Alloc();
    // The window has to exist on the unix side before anything is presented
    // into it, and attaching needs an answer, so this one waits.
    m_device->Stream().Submit(0);
    romtl_attach_window_params ap;
    memset(&ap, 0, sizeof(ap));
    ap.swapchain_id = m_id;
    ap.hwnd = (uint32_t)(uintptr_t)window;
    BridgeCall(ROMTL_CALL_ATTACH_WINDOW, &ap);
    m_attached = ap.status == ROMTL_OK;
    if (!m_attached) RLOG_WARN("could not attach to window %p; nothing will be shown", window);
    RLOG_INFO("swapchain %u: %ux%u fmt %u %s, interval %u", m_id, d.Width, d.Height, d.Format,
              pp->Windowed ? "windowed" : "fullscreen", pp->PresentationInterval);
    return D3D_OK;
}

void SwapChain::EnterFullscreen()
{
    // As DXVK does: switch the display to the requested mode, then make the
    // window a borderless one covering the monitor.
    DEVMODEW dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmPelsWidth = m_pp.BackBufferWidth;
    dm.dmPelsHeight = m_pp.BackBufferHeight;
    dm.dmBitsPerPel = 32;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    if (m_pp.FullScreen_RefreshRateInHz) {
        dm.dmDisplayFrequency = m_pp.FullScreen_RefreshRateInHz;
        dm.dmFields |= DM_DISPLAYFREQUENCY;
    }
    if (ChangeDisplaySettingsExW(nullptr, &dm, nullptr, CDS_FULLSCREEN, nullptr) != DISP_CHANGE_SUCCESSFUL)
        RLOG_WARN("could not switch the display to %ux%u", m_pp.BackBufferWidth, m_pp.BackBufferHeight);
    if (!m_fullscreen) {
        m_savedStyle = GetWindowLongW(m_window, GWL_STYLE);
        m_savedExStyle = GetWindowLongW(m_window, GWL_EXSTYLE);
        GetWindowRect(m_window, &m_savedRect);
    }
    m_fullscreen = true;
    HMONITOR mon = MonitorFromWindow(m_window, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    SetWindowLongW(m_window, GWL_STYLE, (m_savedStyle & ~(WS_CAPTION | WS_THICKFRAME)) | WS_POPUP | WS_VISIBLE);
    SetWindowLongW(m_window, GWL_EXSTYLE, m_savedExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE));
    SetWindowPos(m_window, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
}

void SwapChain::LeaveFullscreen()
{
    if (!m_fullscreen) return;
    m_fullscreen = false;
    ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    if (IsWindow(m_window)) {
        SetWindowLongW(m_window, GWL_STYLE, m_savedStyle);
        SetWindowLongW(m_window, GWL_EXSTYLE, m_savedExStyle);
        SetWindowPos(m_window, nullptr, m_savedRect.left, m_savedRect.top, m_savedRect.right - m_savedRect.left,
                     m_savedRect.bottom - m_savedRect.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

HRESULT STDMETHODCALLTYPE SwapChain::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3DSwapChain9) ||
        IsEqualGUID(riid, IID_IDirect3DSwapChain9Ex)) {
        *out = static_cast<IDirect3DSwapChain9Ex *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE SwapChain::AddRef()
{
    // The implicit swapchain lives as long as the device; its references are
    // the device's.
    if (m_implicit) return m_device->AddRef();
    ULONG r = AddRefPublic();
    if (r == 1) m_device->AddRef();
    return r;
}

ULONG STDMETHODCALLTYPE SwapChain::Release()
{
    if (m_implicit) return m_device->Release();
    Device *d = m_device;
    ULONG r = ReleasePublic();
    if (r == 0) d->Release();
    return r;
}

HRESULT STDMETHODCALLTYPE SwapChain::Present(const RECT *src, const RECT *dst, HWND wnd, const RGNDATA *dirty, DWORD flags)
{
    (void)src; (void)dst; (void)dirty; (void)flags;
    Device::ScopedLock lock(m_device);
    if (wnd && wnd != m_window) RLOG_WARN_ONCE("Present to a window other than the swapchain's is not supported");
    romtl_cmd_present *c = m_device->Stream().Cmd<romtl_cmd_present>(ROMTL_OP_PRESENT);
    c->swapchain_id = m_attached ? m_id : 0;
    c->backbuffer_id = m_backbuffer ? m_backbuffer->GpuId() : 0;
    c->sync_interval = m_pp.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE ? 0 : 1;
    m_device->Stream().Submit(0); // PRESENT commits the command buffer itself
    if (m_backbuffer) m_backbuffer->InvalidateSystemCopy();
    ++m_presentCount;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE SwapChain::GetLastPresentCount(UINT *count)
{
    if (!count) return D3DERR_INVALIDCALL;
    *count = m_presentCount;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE SwapChain::GetPresentStats(D3DPRESENTSTATS *stats)
{
    if (!stats) return D3DERR_INVALIDCALL;
    memset(stats, 0, sizeof(*stats));
    stats->PresentCount = m_presentCount;
    stats->PresentRefreshCount = m_presentCount;
    stats->SyncRefreshCount = m_presentCount;
    QueryPerformanceCounter(&stats->SyncQPCTime);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE SwapChain::GetDisplayModeEx(D3DDISPLAYMODEEX *mode, D3DDISPLAYROTATION *rotation)
{
    return m_device->D3D()->GetAdapterDisplayModeEx(0, mode, rotation);
}

HRESULT STDMETHODCALLTYPE SwapChain::GetFrontBufferData(IDirect3DSurface9 *dst)
{
    // The last presented frame is what the backbuffer still holds: ROMetal
    // presents by copying, never by swapping.
    if (!dst || !m_backbuffer) return D3DERR_INVALIDCALL;
    Surface *d = static_cast<Surface *>(dst);
    if (!m_backbuffer->Readback()) return D3DERR_INVALIDCALL;
    const D3DSURFACE_DESC &sd = m_backbuffer->Desc(), &dd = d->Desc();
    uint8_t *out = d->Data();
    if (!out || dd.Format != D3DFMT_A8R8G8B8) return D3DERR_INVALIDCALL;
    UINT w = sd.Width < dd.Width ? sd.Width : dd.Width;
    UINT h = sd.Height < dd.Height ? sd.Height : dd.Height;
    for (UINT y = 0; y < h; ++y) {
        uint8_t *row = out + (size_t)y * d->Pitch();
        memcpy(row, m_backbuffer->Data() + (size_t)y * m_backbuffer->Pitch(), w * 4);
        for (UINT x = 0; x < w; ++x) row[x * 4 + 3] = 0xff;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE SwapChain::GetBackBuffer(UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **bb)
{
    (void)type;
    if (!bb || index >= m_pp.BackBufferCount || !m_backbuffer) return D3DERR_INVALIDCALL;
    // Every backbuffer index names the one surface: there is only ever one,
    // since presenting copies it out.
    *bb = m_backbuffer;
    m_backbuffer->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE SwapChain::GetRasterStatus(D3DRASTER_STATUS *status)
{
    if (!status) return D3DERR_INVALIDCALL;
    status->InVBlank = FALSE;
    status->ScanLine = 0;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE SwapChain::GetDisplayMode(D3DDISPLAYMODE *mode)
{
    return m_device->D3D()->GetAdapterDisplayMode(0, mode);
}

HRESULT STDMETHODCALLTYPE SwapChain::GetDevice(IDirect3DDevice9 **device)
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = m_device;
    m_device->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE SwapChain::GetPresentParameters(D3DPRESENT_PARAMETERS *pp)
{
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = m_pp;
    return D3D_OK;
}

} // namespace rometal
