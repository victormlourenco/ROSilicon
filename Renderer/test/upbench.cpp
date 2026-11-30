// A Ragnarok-shaped Direct3D 9 benchmark: per frame, 3,000 one-quad
// DrawPrimitiveUP sprites, 30% of them world-transformed 3D sprites and the
// rest pre-transformed 2D ones, with a texture change every four. The same
// shape docs/dxvk.md measures DXVK with.
//
// Presentation is paced to the display even at D3DPRESENT_INTERVAL_IMMEDIATE,
// so only every 10th frame presents; the time is CPU time per frame over all
// of them, presents included, which is what bounds the client's frame rate.
//
//   upbench.exe [frames] [sprites]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

struct V2D { float x, y, z, rhw; DWORD color; float u, v; };
struct V3D { float x, y, z; DWORD color; float u, v; };

int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 600;
    int sprites = argc > 2 ? atoi(argv[2]) : 3000;
    // "uploads": rewrite part of a texture every 16 sprites, mid-frame, the
    // way the client updates its UI and text textures between draws.
    bool uploads = argc > 3 && !strcmp(argv[3], "uploads");
    // "depth": unbind the depth buffer for the 2D sprites and bind it back for
    // the 3D ones, as the client does around its UI.
    bool depthToggle = argc > 3 && !strcmp(argv[3], "depth");
    // "rtt": every 30 sprites, draw four into a 1024x1024 render target with
    // its own depth (cleared first) and that onto the backbuffer — the way
    // the client draws each character, about 100 times a frame.
    bool rtt = argc > 3 && !strcmp(argv[3], "rtt");
    // "every" as the fourth argument presents every frame, as the client
    // does: the time is then the display's, so read ROMETAL_STATS' GPU time.
    bool presentEvery = argc > 4 && !strcmp(argv[4], "every");
    setvbuf(stdout, nullptr, _IONBF, 0);

    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "upbench";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA("upbench", "upbench", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 1040, 800,
                              nullptr, nullptr, wc.hInstance, nullptr);

    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) { printf("Direct3DCreate9 failed\n"); return 1; }
    D3DADAPTER_IDENTIFIER9 id;
    d3d->GetAdapterIdentifier(0, 0, &id);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = 1024;
    pp.BackBufferHeight = 768;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9 *d = nullptr;
    if (FAILED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d))) {
        printf("CreateDevice failed\n");
        return 1;
    }

    const int kTextures = 16;
    IDirect3DTexture9 *tex[kTextures];
    for (int i = 0; i < kTextures; ++i) {
        d->CreateTexture(64, 64, 1, 0, D3DFMT_A4R4G4B4, D3DPOOL_MANAGED, &tex[i], nullptr);
        D3DLOCKED_RECT lr;
        tex[i]->LockRect(0, &lr, nullptr, 0);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                ((WORD *)((BYTE *)lr.pBits + y * lr.Pitch))[x] = (WORD)(((x ^ y) & 8) ? 0xf000 | (i * 0x111) : 0x0000);
        tex[i]->UnlockRect(0);
    }

    D3DMATRIX view = {}, proj = {};
    view._11 = view._22 = view._33 = view._44 = 1.0f;
    view._43 = 10.0f;
    float fn = 1.0f / tanf(0.5f);
    proj._11 = fn * 768.0f / 1024.0f; proj._22 = fn; proj._33 = 100.0f / 99.0f; proj._34 = 1.0f; proj._43 = -100.0f / 99.0f;
    d->SetTransform(D3DTS_VIEW, &view);
    d->SetTransform(D3DTS_PROJECTION, &proj);

    IDirect3DSurface9 *depthSurface = nullptr, *backbuffer = nullptr, *rtSurf = nullptr, *rtDepth = nullptr;
    IDirect3DTexture9 *rtTex = nullptr;
    d->GetDepthStencilSurface(&depthSurface);
    d->GetRenderTarget(0, &backbuffer);
    if (rtt) {
        d->CreateTexture(1024, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, nullptr);
        rtTex->GetSurfaceLevel(0, &rtSurf);
        d->CreateDepthStencilSurface(1024, 1024, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &rtDepth, nullptr);
    }

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    unsigned seed = 1;
    auto rnd = [&]() { seed = seed * 1103515245u + 12345u; return (seed >> 8) & 0xffff; };

    for (int pass = 0; pass < 2; ++pass) {
        int n = pass == 0 ? 60 : frames; // the first pass warms pipelines and caches
        QueryPerformanceCounter(&t0);
        for (int f = 0; f < n; ++f) {
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
            d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff203040, 1.0f, 0);
            d->BeginScene();
            d->SetRenderState(D3DRS_LIGHTING, FALSE);
            d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            d->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
            d->SetRenderState(D3DRS_ALPHAREF, 0);
            d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
            d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            for (int s = 0; s < sprites; ++s) {
                if (rtt && s % 30 == 0) {
                    d->SetRenderTarget(0, rtSurf);
                    d->SetDepthStencilSurface(rtDepth);
                    d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
                    d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
                    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
                    for (int k = 0; k < 4; ++k) {
                        d->SetTexture(0, tex[(s + k) % kTextures]);
                        float o = (float)(k * 40);
                        V2D v[4] = {
                            { o, o, 0, 1, 0xffffffff, 0, 0 }, { o + 64, o, 0, 1, 0xffffffff, 1, 0 },
                            { o, o + 64, 0, 1, 0xffffffff, 0, 1 }, { o + 64, o + 64, 0, 1, 0xffffffff, 1, 1 },
                        };
                        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V2D));
                    }
                    d->SetRenderTarget(0, backbuffer);
                    d->SetDepthStencilSurface(depthSurface);
                    d->SetTexture(0, rtTex);
                    float px = (float)(rnd() % 900), py = (float)(rnd() % 600);
                    V2D q[4] = {
                        { px, py, 0, 1, 0xffffffff, 0, 0 }, { px + 128, py, 0, 1, 0xffffffff, 0.25f, 0 },
                        { px, py + 128, 0, 1, 0xffffffff, 0, 0.25f }, { px + 128, py + 128, 0, 1, 0xffffffff, 0.25f, 0.25f },
                    };
                    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V2D));
                }
                if ((s & 3) == 0) d->SetTexture(0, tex[(s >> 2) % kTextures]);
                if (uploads && (s & 15) == 0) {
                    IDirect3DTexture9 *t = tex[(s >> 4) % kTextures];
                    RECT r = { 8, 8, 24, 24 };
                    D3DLOCKED_RECT lr;
                    t->LockRect(0, &lr, &r, 0);
                    for (int y = 0; y < 16; ++y)
                        for (int x = 0; x < 16; ++x) ((WORD *)((BYTE *)lr.pBits + y * lr.Pitch))[x] = (WORD)(0xf000 | (f + s));
                    t->UnlockRect(0);
                }
                bool is3d = (s % 10) < 3;
                float px = (float)(rnd() % 1000), py = (float)(rnd() % 740);
                DWORD color = 0xff000000 | (rnd() << 8) | (rnd() & 0xff);
                if (is3d) {
                    D3DMATRIX world = {};
                    world._11 = world._22 = world._33 = world._44 = 1.0f;
                    world._41 = (px - 512.0f) / 60.0f;
                    world._42 = (384.0f - py) / 60.0f;
                    world._43 = (float)(rnd() % 20) / 4.0f;
                    d->SetTransform(D3DTS_WORLD, &world);
                    if (depthToggle) d->SetDepthStencilSurface(depthSurface);
                    d->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
                    d->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
                    V3D v[4] = {
                        { -0.4f, 0.4f, 0, color, 0, 0 }, { 0.4f, 0.4f, 0, color, 1, 0 },
                        { -0.4f, -0.4f, 0, color, 0, 1 }, { 0.4f, -0.4f, 0, color, 1, 1 },
                    };
                    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V3D));
                } else {
                    d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
                    if (depthToggle) d->SetDepthStencilSurface(nullptr);
                    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
                    V2D v[4] = {
                        { px, py, 0, 1, color, 0, 0 }, { px + 24, py, 0, 1, color, 1, 0 },
                        { px, py + 24, 0, 1, color, 0, 1 }, { px + 24, py + 24, 0, 1, color, 1, 1 },
                    };
                    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V2D));
                }
            }
            d->EndScene();
            if (presentEvery || f % 10 == 9 || f == n - 1) d->Present(nullptr, nullptr, nullptr, nullptr);
        }
        // Wait for the GPU, so the time covers all the work.
        IDirect3DQuery9 *q = nullptr;
        if (SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_EVENT, &q))) {
            q->Issue(D3DISSUE_END);
            while (q->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE) {}
            q->Release();
        }
        QueryPerformanceCounter(&t1);
        if (pass == 1) {
            double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart / n;
            printf("%s: %d sprites x %d frames: %.2f ms/frame (%.0f fps)\n", id.Description, sprites, n, ms, 1000.0 / ms);
        }
    }

    d->SetDepthStencilSurface(depthSurface);
    if (depthSurface) depthSurface->Release();
    if (backbuffer) backbuffer->Release();
    if (rtSurf) rtSurf->Release();
    if (rtDepth) rtDepth->Release();
    if (rtTex) rtTex->Release();
    for (int i = 0; i < kTextures; ++i) tex[i]->Release();
    d->Release();
    d3d->Release();
    DestroyWindow(hwnd);
    return 0;
}
