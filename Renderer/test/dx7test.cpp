// A 32-bit DirectDraw 7 / Direct3D 7 client that sets itself up the way
// Ragnarok's DirectX 7 renderer does (DeviceOwnerDX7 in the decompilation),
// draws what that renderer draws, and checks the pixels it reads back.
// Exit code: number of failures.
//
//   tools/rometal/run-test.sh --dx7
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int failures = 0, checks = 0;

static void Check(const char *what, bool ok)
{
    ++checks;
    if (!ok) ++failures;
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

static bool Near(DWORD got, DWORD want, int tolerance = 4)
{
    for (int s = 0; s < 24; s += 8) {
        int a = (got >> s) & 0xff, b = (want >> s) & 0xff;
        if (abs(a - b) > tolerance) return false;
    }
    return true;
}

static void ExpectPixel(const char *what, DWORD got, DWORD want)
{
    got &= 0xffffff;
    ++checks;
    bool ok = Near(got, want);
    if (!ok) ++failures;
    printf("%s %-52s got %06lx want %06lx\n", ok ? "PASS" : "FAIL", what, (unsigned long)got, (unsigned long)want);
}

// The client's vertex: XYZRHW | DIFFUSE | SPECULAR | TEX1.
struct RenderVertex { float x, y, z, rhw; DWORD diffuse, specular; float u, v; };
#define FVF_RENDER (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1)

static void Quad(IDirect3DDevice7 *d, float l, float t, float r, float b, DWORD color, float z = 0.5f)
{
    RenderVertex v[4] = {
        { l, t, z, 1, color, 0xff000000, 0, 0 }, { l, b, z, 1, color, 0xff000000, 0, 1 },
        { r, t, z, 1, color, 0xff000000, 1, 0 }, { r, b, z, 1, color, 0xff000000, 1, 1 },
    };
    d->DrawPrimitive(D3DPT_TRIANGLESTRIP, FVF_RENDER, v, 4, 0);
}

static DWORD ReadBack(IDirectDrawSurface7 *s, int x, int y)
{
    DDSURFACEDESC2 d = { sizeof(d) };
    if (FAILED(s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) return 0xdeadbeef;
    DWORD v = *(DWORD *)((BYTE *)d.lpSurface + y * d.lPitch + x * 4);
    s->Unlock(nullptr);
    return v;
}

static HRESULT CALLBACK PickDepth(DDPIXELFORMAT *candidate, void *context)
{
    auto *selected = static_cast<DDPIXELFORMAT *>(context);
    if (candidate->dwFlags != selected->dwFlags || candidate->dwZBufferBitDepth <= selected->dwZBufferBitDepth) return D3DENUMRET_OK;
    *selected = *candidate;
    return candidate->dwZBufferBitDepth >= 32 ? D3DENUMRET_CANCEL : D3DENUMRET_OK;
}

static DDPIXELFORMAT g_formats[3];
static HRESULT CALLBACK PickTextureFormat(DDPIXELFORMAT *pf, void *)
{
    if ((pf->dwFlags & DDPF_ALPHAPIXELS) && pf->dwRGBBitCount == 16 && pf->dwRGBAlphaBitMask == 0x8000) g_formats[0] = *pf;
    if ((pf->dwFlags & DDPF_ALPHAPIXELS) && pf->dwRGBBitCount == 16 && pf->dwRGBAlphaBitMask == 0xf000) g_formats[1] = *pf;
    if ((pf->dwFlags & DDPF_ALPHAPIXELS) && pf->dwRGBBitCount == 32 && pf->dwRGBAlphaBitMask == 0xff000000) g_formats[2] = *pf;
    return D3DENUMRET_OK;
}

static int g_hal;
static HRESULT CALLBACK CountDevices(char *, char *, D3DDEVICEDESC7 *desc, void *)
{
    if (desc->dwDevCaps & D3DDEVCAPS_HWRASTERIZATION) ++g_hal;
    return D3DENUMRET_OK;
}

static int g_adapters;
static BOOL WINAPI CountAdapters(GUID *, char *, char *, void *, HMONITOR) { ++g_adapters; return TRUE; }

static int g_modes;
static HRESULT CALLBACK CountModes(DDSURFACEDESC2 *, void *) { ++g_modes; return DDENUMRET_OK; }

static IDirectDrawSurface7 *MakeTexture(IDirectDraw7 *dd, int w, int h, const DDPIXELFORMAT &pf, bool mips)
{
    DDSURFACEDESC2 d = { sizeof(d) };
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_TEXTURESTAGE | (mips ? DDSD_MIPMAPCOUNT : 0);
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | (mips ? DDSCAPS_COMPLEX | DDSCAPS_MIPMAP : 0);
    d.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    d.dwWidth = w;
    d.dwHeight = h;
    d.dwMipMapCount = mips ? 3 : 0;
    d.ddpfPixelFormat = pf;
    IDirectDrawSurface7 *s = nullptr;
    return SUCCEEDED(dd->CreateSurface(&d, &s, nullptr)) ? s : nullptr;
}

// CTextureDX7::Update: every lower level from the top one, by Blt.
static void UpdateMips(IDirectDrawSurface7 *top, RECT r)
{
    IDirectDrawSurface7 *level = top;
    DDSCAPS2 caps = { DDSCAPS_TEXTURE | DDSCAPS_MIPMAP };
    RECT dst = r;
    while (SUCCEEDED(level->GetAttachedSurface(&caps, &level))) {
        dst.top >>= 1; dst.bottom >>= 1; dst.left >>= 1; dst.right >>= 1;
        if (dst.left != dst.right && dst.top != dst.bottom) level->Blt(&dst, top, &r, DDBLT_WAIT, nullptr);
        level->Release();
    }
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "dx7test";
    RegisterClassA(&wc);
    RECT wr = { 0, 0, 256, 256 };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowA("dx7test", "ROMetal dx7test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100,
                              wr.right - wr.left, wr.bottom - wr.top, nullptr, nullptr, wc.hInstance, nullptr);

    DirectDrawEnumerateExA(CountAdapters, nullptr, 7);
    Check("DirectDrawEnumerateExA lists the display", g_adapters == 1);

    // ---- DeviceOwnerDX7::CreateDevice, windowed, with a backbuffer (flags 6)
    IDirectDraw7 *dd = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, (void **)&dd, IID_IDirectDraw7, nullptr);
    if (FAILED(hr) || !dd) { printf("FAIL DirectDrawCreateEx %#lx\n", hr); return 100; }
    DDSURFACEDESC2 mode = { sizeof(mode) };
    dd->GetDisplayMode(&mode);
    Check("GetDisplayMode is 32-bit", mode.ddpfPixelFormat.dwRGBBitCount == 32);
    dd->EnumDisplayModes(0, nullptr, nullptr, CountModes);
    Check("EnumDisplayModes lists modes", g_modes > 0);
    hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL | DDSCL_FPUSETUP | DDSCL_MULTITHREADED);
    Check("SetCooperativeLevel", SUCCEEDED(hr));

    DDSURFACEDESC2 d = { sizeof(d) };
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7 *primary = nullptr;
    Check("primary surface", SUCCEEDED(dd->CreateSurface(&d, &primary, nullptr)));
    IDirectDrawClipper *clipper = nullptr;
    dd->CreateClipper(0, &clipper, nullptr);
    clipper->SetHWnd(0, hwnd);
    primary->SetClipper(clipper);
    clipper->Release();

    d = DDSURFACEDESC2{ sizeof(d) };
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.dwWidth = 256;
    d.dwHeight = 256;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE;
    IDirectDrawSurface7 *back = nullptr;
    Check("backbuffer surface", SUCCEEDED(dd->CreateSurface(&d, &back, nullptr)) && back);
    if (!back) return 100;

    DDSURFACEDESC2 pd = { sizeof(pd) };
    primary->GetSurfaceDesc(&pd);
    Check("primary is X8R8G8B8", pd.ddpfPixelFormat.dwRGBBitCount == 32 && pd.ddpfPixelFormat.dwRBitMask == 0xff0000);

    d = DDSURFACEDESC2{ sizeof(d) };
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.dwWidth = 256;
    d.dwHeight = 256;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    IDirectDrawSurface7 *capture = nullptr;
    Check("system-memory capture surface", SUCCEEDED(dd->CreateSurface(&d, &capture, nullptr)));

    IDirect3D7 *d3d = nullptr;
    Check("QueryInterface IDirect3D7", SUCCEEDED(dd->QueryInterface(IID_IDirect3D7, (void **)&d3d)));
    d3d->EnumDevices(CountDevices, nullptr);
    Check("EnumDevices lists hardware devices", g_hal >= 1);
    IDirect3DDevice7 *dev = nullptr;
    Check("CreateDevice HAL", SUCCEEDED(d3d->CreateDevice(IID_IDirect3DHALDevice, back, &dev)) && dev);
    if (!dev) return 100;
    D3DVIEWPORT7 vp = { 0, 0, 256, 256, 0.0f, 1.0f };
    Check("SetViewport", SUCCEEDED(dev->SetViewport(&vp)));

    DDPIXELFORMAT depthFormat = {};
    depthFormat.dwFlags = DDPF_ZBUFFER;
    d3d->EnumZBufferFormats(IID_IDirect3DHALDevice, PickDepth, &depthFormat);
    Check("EnumZBufferFormats offers a depth format", depthFormat.dwSize == sizeof(DDPIXELFORMAT));
    D3DDEVICEDESC7 caps;
    dev->GetCaps(&caps);
    Check("no ZBUFFERLESSHSR, so the client attaches a depth buffer",
          !(caps.dpcTriCaps.dwRasterCaps & D3DPRASTERCAPS_ZBUFFERLESSHSR));
    Check("two blend stages with MODULATEALPHA_ADDCOLOR (the client's multitexture test)",
          caps.wMaxTextureBlendStages >= 2 && (caps.dwTextureOpCaps & D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR));
    d = DDSURFACEDESC2{ sizeof(d) };
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_VIDEOMEMORY | DDSCAPS_ZBUFFER;
    d.dwWidth = 256;
    d.dwHeight = 256;
    d.ddpfPixelFormat = depthFormat;
    IDirectDrawSurface7 *depth = nullptr;
    Check("depth surface", SUCCEEDED(dd->CreateSurface(&d, &depth, nullptr)));
    Check("AddAttachedSurface depth", SUCCEEDED(back->AddAttachedSurface(depth)));
    Check("SetRenderTarget with depth", SUCCEEDED(dev->SetRenderTarget(back, 0)));

    // DeviceOwnerDX7::Initialize's state.
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
    dev->SetRenderState(D3DRENDERSTATE_TEXTUREPERSPECTIVE, TRUE);
    dev->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATEREQUAL);
    dev->SetRenderState(D3DRENDERSTATE_ALPHAREF, 240);
    dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
    dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
    dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
    dev->SetTextureStageState(0, D3DTSS_ADDRESS, D3DTADDRESS_CLAMP);
    DWORD v = 0;
    dev->GetRenderState(D3DRENDERSTATE_ALPHAREF, &v);
    Check("GetRenderState returns what was set", v == 240);
    dev->GetRenderState(D3DRENDERSTATE_COLORKEYENABLE, &v);
    Check("a D3D7-only render state reads back", v == TRUE);
    dev->GetTextureStageState(0, D3DTSS_ADDRESS, &v);
    Check("a sampler stage state reads back", v == D3DTADDRESS_CLAMP);

    dev->EnumTextureFormats(PickTextureFormat, nullptr);
    Check("texture formats A1R5G5B5, A4R4G4B4, A8R8G8B8", g_formats[0].dwSize && g_formats[1].dwSize && g_formats[2].dwSize);

    // ---- a clear, read back through a lock of the backbuffer
    D3DRECT full = { 0, 0, 256, 256 };
    dev->Clear(1, &full, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xffff0000, 1.0f, 0);
    ExpectPixel("Clear, read through Lock", ReadBack(back, 10, 10), 0xff0000);

    // ---- untextured quad (stage 0 selects the diffuse colour)
    dev->BeginScene();
    dev->SetTexture(0, nullptr);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    Quad(dev, 0, 0, 64, 64, 0xff00ff00);
    dev->EndScene();
    ExpectPixel("DrawPrimitive XYZRHW quad", ReadBack(back, 32, 32), 0x00ff00);
    ExpectPixel("outside the quad", ReadBack(back, 100, 100), 0xff0000);

    // ---- depth: a farther quad behind the green one is hidden
    dev->BeginScene();
    Quad(dev, 0, 0, 64, 64, 0xff0000ff, 0.9f);
    dev->EndScene();
    ExpectPixel("depth test hides a farther quad", ReadBack(back, 32, 32), 0x00ff00);

    // ---- an A1R5G5B5 texture with mips, written by Lock and Update by Blt
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    IDirectDrawSurface7 *tex = MakeTexture(dd, 4, 4, g_formats[0], true);
    Check("A1R5G5B5 texture with mips", tex != nullptr);
    if (tex) {
        RECT r = { 0, 0, 4, 4 };
        DDSURFACEDESC2 ld = { sizeof(ld) };
        Check("texture Lock", SUCCEEDED(tex->Lock(&r, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)));
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) ((WORD *)((BYTE *)ld.lpSurface + y * ld.lPitch))[x] = 0x801f; // opaque blue
        tex->Unlock(nullptr);
        UpdateMips(tex, r);
        IDirectDrawSurface7 *level1 = nullptr;
        DDSCAPS2 mc = { DDSCAPS_TEXTURE | DDSCAPS_MIPMAP };
        Check("GetAttachedSurface finds mip level 1", SUCCEEDED(tex->GetAttachedSurface(&mc, &level1)) && level1);
        if (level1) {
            DDSURFACEDESC2 l1 = { sizeof(l1) };
            level1->Lock(nullptr, &l1, DDLOCK_WAIT, nullptr);
            Check("mip level 1 is 2x2 and was filled by Blt",
                  l1.dwWidth == 2 && l1.dwHeight == 2 && *(WORD *)l1.lpSurface == 0x801f);
            level1->Unlock(nullptr);
            level1->Release();
        }
        dev->BeginScene();
        dev->SetTexture(0, tex);
        Quad(dev, 64, 0, 128, 64, 0xffffffff, 0.1f);
        dev->EndScene();
        ExpectPixel("A1R5G5B5 texture modulated with white", ReadBack(back, 96, 32), 0x0000ff);
    }

    // ---- alpha test: A8R8G8B8 texels of alpha 0 are discarded at ALPHAREF 240
    IDirectDrawSurface7 *atex = MakeTexture(dd, 2, 2, g_formats[2], false);
    if (atex) {
        DDSURFACEDESC2 ld = { sizeof(ld) };
        atex->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x) ((DWORD *)((BYTE *)ld.lpSurface + y * ld.lPitch))[x] = 0x00ffffff;
        atex->Unlock(nullptr);
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
        dev->BeginScene();
        dev->SetTexture(0, atex);
        Quad(dev, 128, 0, 192, 64, 0xffffffff, 0.1f);
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
        ExpectPixel("alpha test discards transparent texels", ReadBack(back, 160, 32), 0xff0000);
    }
    dev->SetTexture(0, nullptr);

    // ---- CSurfaceDX7::Draw: a colour-keyed BltFast from system memory
    d = DDSURFACEDESC2{ sizeof(d) };
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_CKSRCBLT;
    d.dwWidth = 32;
    d.dwHeight = 32;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    d.ddpfPixelFormat = pd.ddpfPixelFormat;
    d.ddckCKSrcBlt.dwColorSpaceLowValue = d.ddckCKSrcBlt.dwColorSpaceHighValue = 0xff00ff;
    IDirectDrawSurface7 *sprite = nullptr;
    Check("colour-keyed system-memory surface", SUCCEEDED(dd->CreateSurface(&d, &sprite, nullptr)));
    if (sprite) {
        DDSURFACEDESC2 ld = { sizeof(ld) };
        sprite->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x)
                ((DWORD *)((BYTE *)ld.lpSurface + y * ld.lPitch))[x] = (x < 16) ? 0xffff00 : 0xff00ff;
        sprite->Unlock(nullptr);
        RECT sr = { 0, 0, 32, 32 };
        Check("BltFast with SRCCOLORKEY", SUCCEEDED(back->BltFast(0, 192, sprite, &sr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT)));
        ExpectPixel("keyed BltFast draws the unkeyed half", ReadBack(back, 8, 208), 0xffff00);
        ExpectPixel("keyed BltFast leaves the keyed half", ReadBack(back, 24, 208), 0xff0000);
        // CSurfaceDX7::Fill: a colour fill of a system-memory surface
        DDBLTFX fx = { sizeof(fx) };
        fx.dwFillColor = 0x00ffff;
        sprite->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        RECT dst = { 64, 192, 128, 256 };
        Check("stretched Blt from system memory", SUCCEEDED(back->Blt(&dst, sprite, nullptr, DDBLT_WAIT, nullptr)));
        ExpectPixel("stretched Blt draws the fill", ReadBack(back, 96, 224), 0x00ffff);
    }

    // ---- CaptureBackBuffer / RestoreBackBuffer
    Check("Blt backbuffer into system memory", SUCCEEDED(capture->Blt(nullptr, back, nullptr, DDBLT_WAIT, nullptr)));
    ExpectPixel("captured pixels", ReadBack(capture, 32, 32), 0x00ff00);
    dev->Clear(1, &full, D3DCLEAR_TARGET, 0xff000000, 1.0f, 0);
    Check("Blt system memory back into the backbuffer", SUCCEEDED(back->Blt(nullptr, capture, nullptr, DDBLT_WAIT, nullptr)));
    ExpectPixel("restored pixels", ReadBack(back, 32, 32), 0x00ff00);

    // ---- a write through the backbuffer lock, as the screen shake does
    {
        DDSURFACEDESC2 ld = { sizeof(ld) };
        back->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr);
        DWORD *row = (DWORD *)((BYTE *)ld.lpSurface + 250 * ld.lPitch);
        DWORD before = row[250];
        row[250] = 0x00ffffff;
        back->Unlock(nullptr);
        ExpectPixel("lock read the right pixels before writing", before, 0xff0000);
        ExpectPixel("a write through Lock reaches the GPU", ReadBack(back, 250, 250), 0xffffff);
        // An untouched lock costs nothing and changes nothing.
        back->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr);
        back->Unlock(nullptr);
        ExpectPixel("an untouched lock leaves the pixels", ReadBack(back, 250, 250), 0xffffff);
    }

    // ---- GDI on the backbuffer, as the frame-rate text does
    {
        HDC dc = nullptr;
        Check("GetDC on the backbuffer", SUCCEEDED(back->GetDC(&dc)) && dc);
        if (dc) {
            RECT r = { 200, 0, 256, 32 };
            HBRUSH b = CreateSolidBrush(RGB(255, 0, 255));
            FillRect(dc, &r, b);
            DeleteObject(b);
            back->ReleaseDC(dc);
            ExpectPixel("GDI drew into the backbuffer", ReadBack(back, 228, 16), 0xff00ff);
        }
    }

    // ---- CRendererDX7::RenderToTexture
    {
        d = DDSURFACEDESC2{ sizeof(d) };
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
        d.ddpfPixelFormat = g_formats[2];
        d.dwWidth = 64;
        d.dwHeight = 64;
        IDirectDrawSurface7 *target = nullptr;
        Check("render target texture", SUCCEEDED(dd->CreateSurface(&d, &target, nullptr)));
        IDirectDrawSurface7 *dest = MakeTexture(dd, 64, 64, g_formats[2], false);
        IDirectDrawSurface7 *previous = nullptr;
        dev->GetRenderTarget(&previous);
        Check("GetRenderTarget is the backbuffer", previous == back);
        if (target && dest && SUCCEEDED(dev->SetRenderTarget(target, 0))) {
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 0, 0);
            dev->BeginScene();
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
            Quad(dev, 0, 0, 64, 64, 0xff8040c0);
            dev->EndScene();
            RECT r = { 0, 0, 64, 64 };
            Check("copy the render target into a texture", SUCCEEDED(dest->Blt(&r, target, &r, DDBLT_WAIT, nullptr)));
            dev->SetRenderTarget(previous, 0);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
            dev->BeginScene();
            dev->SetTexture(0, dest);
            Quad(dev, 192, 64, 256, 128, 0xffffffff);
            dev->EndScene();
            dev->SetTexture(0, nullptr);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
            ExpectPixel("render-to-texture result drawn back", ReadBack(back, 224, 96), 0x8040c0);
        }
        if (previous) previous->Release();
        if (dest) dest->Release();
        if (target) target->Release();
    }

    // ---- DeviceOwnerDX7::Present: the backbuffer blitted into the primary
    {
        RECT src = { 0, 0, 256, 256 }, dst;
        GetClientRect(hwnd, &dst);
        ClientToScreen(hwnd, (POINT *)&dst.left);
        ClientToScreen(hwnd, (POINT *)&dst.right);
        dd->WaitForVerticalBlank(DDWAITVB_BLOCKBEGIN, nullptr);
        Check("Present: Blt into the primary", SUCCEEDED(primary->Blt(&dst, back, &src, DDBLT_WAIT, nullptr)));
        Sleep(300);
    }

    // ---- DeviceOwnerDX7::Close
    if (sprite) sprite->Release();
    if (atex) atex->Release();
    if (tex) tex->Release();
    ULONG refs = dev->Release();
    while ((LONG)refs > 0) refs = dev->Release();
    back->Release();
    depth->Release();
    primary->Release();
    d3d->Release();
    capture->Release();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    refs = dd->Release();
    Check("DirectDraw released to zero", refs == 0);

    printf("%d checks, %d failures\n", checks, failures);
    DestroyWindow(hwnd);
    return failures;
}
