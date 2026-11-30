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
    c->flags = ROMTL_TEX_RENDER_TARGET | ROMTL_TEX_DISPLAY_SCALED;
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

// The window hook a fullscreen swapchain installs, as DXVK's d3d9 and Wine's
// own do. Without it, activating the window lets Wine's Mac driver lay the
// window out over the whole screen again (the notch included, when the mode
// is the one below it) and the backbuffer is stretched over it. With it:
//   - activation switches the display back to the swapchain's mode and fits
//     the window to the backbuffer at the monitor's corner;
//   - deactivation is left to Wine, which restores the desktop's mode itself
//     (minimizing, as DXVK does, makes Ragexe exit);
//   - the window has no frame, whatever its style says.
// The table is small and looked up under a lock: the hook runs on the
// window's thread, which need not be the one that resets the device.
namespace {

struct WindowHook {
    HWND window;
    WNDPROC proc;
    bool unicode;
    bool filter;              // set while the hook itself moves the window
    bool activated, deactivated;
    SwapChain *swapchain;
};

WindowHook g_hooks[8];
UINT g_refitMessage; // registered on the first hook
const UINT_PTR kRefitTimer = 0x524f4d54; // 'ROMT'; WM_TIMER ids are the window's own
SRWLOCK g_hooksLock = SRWLOCK_INIT;

WindowHook *FindHook(HWND window)
{
    for (WindowHook &h : g_hooks)
        if (h.window == window) return &h;
    return nullptr;
}

LRESULT CallOriginal(const WindowHook &h, HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (!h.proc || h.filter)
        return h.unicode ? DefWindowProcW(w, m, wp, lp) : DefWindowProcA(w, m, wp, lp);
    return h.unicode ? CallWindowProcW(h.proc, w, m, wp, lp) : CallWindowProcA(h.proc, w, m, wp, lp);
}

void Unhook(HWND window);

LRESULT CALLBACK HookProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCALCSIZE && wparam == TRUE) return 0;

    AcquireSRWLockShared(&g_hooksLock);
    WindowHook *found = FindHook(window);
    WindowHook h = found ? *found : WindowHook{};
    ReleaseSRWLockShared(&g_hooksLock);
    if (!h.window) {
        bool unicode = IsWindowUnicode(window);
        return unicode ? DefWindowProcW(window, message, wparam, lparam)
                       : DefWindowProcA(window, message, wparam, lparam);
    }
    if (h.filter) return CallOriginal(h, window, message, wparam, lparam);

    if (message == WM_DESTROY) {
        Unhook(window);
    } else if (message == WM_ACTIVATEAPP) {
        bool active = wparam != 0;
        // Only on a change: Wine sends a few of each.
        if (active ? !h.activated : !h.deactivated) {
            AcquireSRWLockExclusive(&g_hooksLock);
            if (WindowHook *e = FindHook(window)) { e->filter = true; e->activated = active; e->deactivated = !active; }
            ReleaseSRWLockExclusive(&g_hooksLock);
            h.swapchain->OnActivate(active);
            AcquireSRWLockExclusive(&g_hooksLock);
            if (WindowHook *e = FindHook(window)) e->filter = false;
            ReleaseSRWLockExclusive(&g_hooksLock);
            // The mode switch may land after this, with or without a
            // WM_DISPLAYCHANGE reaching this window: fit once more shortly.
            if (active) SetTimer(window, kRefitTimer, 300, nullptr);
            // Ragexe minimizes its fullscreen window when it loses focus, as
            // Windows games do. macOS brings a minimized window back on a Dock
            // click but not on Cmd-Tab, so coming back to the app restores it
            // here. Posted, so the client sees this activation first, and not
            // filtered, so it sees the restore too and resumes drawing.
            if (active) PostMessageW(window, g_refitMessage, 1, 0);
        }
    } else if (message == WM_DISPLAYCHANGE) {
        // The mode switch that activation asked for has landed. Fit again,
        // once Wine is done with the change: the fit made at activation was
        // made against the old screen, which the window did not cover, so
        // macOS pushed it below the menu bar.
        RLOG_INFO("display changed to %ux%u", (unsigned)LOWORD(lparam), (unsigned)HIWORD(lparam));
        PostMessageW(window, g_refitMessage, 0, 0);
    } else if (message == WM_TIMER && wparam == kRefitTimer) {
        KillTimer(window, kRefitTimer);
        PostMessageW(window, g_refitMessage, 0, 0);
        return 0;
    } else if (g_refitMessage && message == g_refitMessage) {
        if (wparam == 1) {
            // Posted at activation; if the app has lost focus again since,
            // restoring would pull the game back in front of where the user
            // went.
            if (!h.activated || !IsIconic(window)) return 0;
            RLOG_INFO("restoring the minimized fullscreen window");
            ShowWindow(window, SW_RESTORE);
        }
        AcquireSRWLockExclusive(&g_hooksLock);
        if (WindowHook *e = FindHook(window)) e->filter = true;
        ReleaseSRWLockExclusive(&g_hooksLock);
        if (h.activated && !IsIconic(window)) h.swapchain->RefitWindow();
        AcquireSRWLockExclusive(&g_hooksLock);
        if (WindowHook *e = FindHook(window)) e->filter = false;
        ReleaseSRWLockExclusive(&g_hooksLock);
        return 0;
    } else if (message == WM_SIZE && wparam != SIZE_MINIMIZED && !IsIconic(window)) {
        // A size the hook did not ask for, on the way back from minimized:
        // let the activation that follows fit the window again.
        PostMessageW(window, WM_ACTIVATEAPP, 1, GetCurrentThreadId());
    }
    return CallOriginal(h, window, message, wparam, lparam);
}

void Hook(HWND window, SwapChain *swapchain)
{
    if (!g_refitMessage) g_refitMessage = RegisterWindowMessageW(L"ROMetalRefitFullscreenWindow");
    AcquireSRWLockExclusive(&g_hooksLock);
    WindowHook *h = FindHook(window);
    if (!h) h = FindHook(nullptr);
    if (h && h->window != window) {
        h->window = window;
        h->unicode = IsWindowUnicode(window);
        h->filter = false;
        h->activated = false;
        h->deactivated = false;
        h->proc = (WNDPROC)(h->unicode ? SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)HookProc)
                                       : SetWindowLongPtrA(window, GWLP_WNDPROC, (LONG_PTR)HookProc));
    }
    if (h) h->swapchain = swapchain;
    ReleaseSRWLockExclusive(&g_hooksLock);
    if (!h) RLOG_WARN("too many fullscreen windows to hook %p", window);
}

void Unhook(HWND window)
{
    AcquireSRWLockExclusive(&g_hooksLock);
    if (WindowHook *h = FindHook(window)) {
        // Put the client's procedure back only if nobody hooked over ours.
        LONG_PTR cur = h->unicode ? GetWindowLongPtrW(window, GWLP_WNDPROC) : GetWindowLongPtrA(window, GWLP_WNDPROC);
        if (cur == (LONG_PTR)HookProc) {
            if (h->unicode) SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)h->proc);
            else SetWindowLongPtrA(window, GWLP_WNDPROC, (LONG_PTR)h->proc);
        }
        *h = WindowHook{};
    }
    ReleaseSRWLockExclusive(&g_hooksLock);
}

} // namespace

void SwapChain::SetDisplayMode()
{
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
}

// The window covers the backbuffer exactly, from the monitor's corner. Not the
// monitor's size: Wine's Mac driver may switch modes only once the app is
// active, so the monitor can still report the desktop's size here.
void SwapChain::FitWindow(HWND insertAfter, UINT flags)
{
    HMONITOR mon = MonitorFromWindow(m_window, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    SetWindowPos(m_window, insertAfter, mi.rcMonitor.left, mi.rcMonitor.top,
                 m_pp.BackBufferWidth, m_pp.BackBufferHeight, flags | SWP_NOACTIVATE);
}

void SwapChain::EnterFullscreen()
{
    // As DXVK does: switch the display to the requested mode, then make the
    // window a borderless one covering it, and hook it to keep it that way.
    SetDisplayMode();
    if (!m_fullscreen) {
        m_savedStyle = GetWindowLongW(m_window, GWL_STYLE);
        m_savedExStyle = GetWindowLongW(m_window, GWL_EXSTYLE);
        GetWindowRect(m_window, &m_savedRect);
    }
    m_fullscreen = true;
    SetWindowLongW(m_window, GWL_STYLE, (m_savedStyle & ~(WS_CAPTION | WS_THICKFRAME)) | WS_POPUP | WS_VISIBLE);
    SetWindowLongW(m_window, GWL_EXSTYLE, m_savedExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE));
    FitWindow(HWND_TOP, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    D3DDEVICE_CREATION_PARAMETERS cp;
    m_device->GetCreationParameters(&cp);
    if (!(cp.BehaviorFlags & D3DCREATE_NOWINDOWCHANGES)) Hook(m_window, this);
}

void SwapChain::OnActivate(bool active)
{
    if (!m_fullscreen) return;
    RLOG_INFO("fullscreen window %s", active ? "activated" : "deactivated");
    if (active) {
        SetDisplayMode();
        // Framechanged even when the rect is the same: Wine then hands the
        // frame to Cocoa again, which is what undoes macOS's adjustment.
        FitWindow(nullptr, SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    // Nothing on deactivation. DXVK minimizes the window and restores the
    // desktop's mode there, but Ragexe exits when its window is minimized
    // under it, and Wine's Mac driver already hands the desktop its mode back
    // when the app loses focus, and the game's again when it regains it.
}

// Wine hands a window's frame to Cocoa only when its Windows rect changes,
// and macOS may have pushed the Cocoa window below the menu bar while the
// Windows rect stayed put. So the refit moves the window a pixel and back:
// the second move is a real one, and by now the screen is the game's mode,
// which the window covers, so macOS leaves it where it is.
void SwapChain::RefitWindow()
{
    if (!m_fullscreen) return;
    HMONITOR mon = MonitorFromWindow(m_window, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    RECT before;
    GetWindowRect(m_window, &before);
    SetWindowPos(m_window, nullptr, mi.rcMonitor.left, mi.rcMonitor.top + 1, m_pp.BackBufferWidth,
                 m_pp.BackBufferHeight, SWP_NOZORDER | SWP_NOACTIVATE);
    FitWindow(nullptr, SWP_NOZORDER | SWP_FRAMECHANGED);
    RECT after;
    GetWindowRect(m_window, &after);
    RLOG_INFO("refit fullscreen window: monitor %ld,%ld %ldx%ld; window was %ld,%ld %ldx%ld, now %ld,%ld %ldx%ld",
              mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
              mi.rcMonitor.bottom - mi.rcMonitor.top, before.left, before.top, before.right - before.left,
              before.bottom - before.top, after.left, after.top, after.right - after.left, after.bottom - after.top);
}

void SwapChain::LeaveFullscreen()
{
    if (!m_fullscreen) return;
    m_fullscreen = false;
    if (m_window) { KillTimer(m_window, kRefitTimer); Unhook(m_window); }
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
    {
    Device::ScopedLock lock(m_device);
    if (wnd && wnd != m_window) RLOG_WARN_ONCE("Present to a window other than the swapchain's is not supported");
    romtl_cmd_present *c = m_device->Stream().Cmd<romtl_cmd_present>(ROMTL_OP_PRESENT);
    c->swapchain_id = m_attached ? m_id : 0;
    c->backbuffer_id = m_backbuffer ? m_backbuffer->GpuId() : 0;
    c->sync_interval = m_pp.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE ? 0 : 1;
    // PRESENT commits the command buffer itself; FRAME lets the frame cap
    // hold the client here until its next frame is due.
    m_device->Stream().Submit(ROMTL_SUBMIT_FRAME);
    if (m_backbuffer) m_backbuffer->InvalidateSystemCopy();
    ++m_presentCount;
    }
    // Outside the device lock: moving the window runs the client's window
    // procedure, which may call back into the device.
    CheckFullscreenWindow();
    return D3D_OK;
}

// The window hook alone does not hold with this client: Ragexe sets its own
// window procedure after creating the device, so WM_ACTIVATEAPP never reaches
// ours. Present runs every frame whatever the client does with its window, so
// it keeps watch too, a few times a second:
//   - when the window has just come to the front (a click, Cmd-Tab back), it
//     is refitted shortly after, once Wine's mode switch has landed;
//   - whenever its Windows rect is not the backbuffer's at the monitor's
//     corner, it is refitted at once.
void SwapChain::CheckFullscreenWindow()
{
    if (!m_fullscreen || !IsWindow(m_window)) return;
    DWORD now = GetTickCount();
    if (m_refitAt && (LONG)(now - m_refitAt) >= 0) {
        m_refitAt = 0;
        RLOG_INFO("fullscreen window came to the front; refitting it");
        RefitWindow();
        return;
    }
    if ((LONG)(now - m_nextWindowCheck) < 0) return;
    m_nextWindowCheck = now + 200;

    if (!m_hookReportedLost) {
        LONG_PTR proc = IsWindowUnicode(m_window) ? GetWindowLongPtrW(m_window, GWLP_WNDPROC)
                                                  : GetWindowLongPtrA(m_window, GWLP_WNDPROC);
        if (proc != (LONG_PTR)HookProc) {
            RLOG_INFO("the client replaced ROMetal's window procedure; watching the window from Present");
            m_hookReportedLost = true;
        }
    }

    bool foreground = GetForegroundWindow() == m_window && !IsIconic(m_window);
    if (foreground && !m_wasForeground) m_refitAt = now + 300;
    m_wasForeground = foreground;
    if (!foreground) return;

    HMONITOR mon = MonitorFromWindow(m_window, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    RECT r;
    GetWindowRect(m_window, &r);
    if (r.left != mi.rcMonitor.left || r.top != mi.rcMonitor.top ||
        r.right - r.left != (LONG)m_pp.BackBufferWidth || r.bottom - r.top != (LONG)m_pp.BackBufferHeight) {
        RLOG_INFO("fullscreen window moved to %ld,%ld %ldx%ld; refitting it", r.left, r.top, r.right - r.left,
                  r.bottom - r.top);
        RefitWindow();
    }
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
