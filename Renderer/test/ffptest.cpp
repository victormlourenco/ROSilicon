// A 32-bit Direct3D 9 client that draws the kinds of things Ragnarok draws,
// reads the backbuffer back and checks pixels. Exit code: number of failures.
//
// Run it under the app's Wine with ROMetal's d3d9.dll beside it:
//   tools/rometal/run-test.sh
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static int failures = 0, checks = 0;
static D3DLOCKED_RECT readback;

struct RHWVertex { float x, y, z, rhw; DWORD color; };
struct RHWSpecVertex { float x, y, z, rhw; DWORD color, specular; };
struct RHWTexVertex { float x, y, z, rhw; DWORD color; float u, v; };
struct XYZVertex { float x, y, z; DWORD color; };
struct XYZNVertex { float x, y, z, nx, ny, nz; };

#define FVF_RHW (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)
#define FVF_RHWSPEC (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR)
#define FVF_RHWTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define FVF_XYZ (D3DFVF_XYZ | D3DFVF_DIFFUSE)
#define FVF_XYZN (D3DFVF_XYZ | D3DFVF_NORMAL)

static DWORD Pixel(int x, int y)
{
    return ((DWORD *)((BYTE *)readback.pBits + y * readback.Pitch))[x] & 0x00ffffff;
}

static void Expect(const char *what, int x, int y, DWORD want, int tolerance = 3)
{
    DWORD got = Pixel(x, y);
    bool ok = true;
    for (int s = 0; s < 24; s += 8) {
        int a = (got >> s) & 0xff, b = (want >> s) & 0xff;
        if (abs(a - b) > tolerance) ok = false;
    }
    ++checks;
    if (!ok) ++failures;
    printf("%s %-46s (%3d,%3d) got %06lx want %06lx\n", ok ? "PASS" : "FAIL", what, x, y,
           (unsigned long)got, (unsigned long)want);
}

static void Quad(IDirect3DDevice9 *d, float l, float t, float r, float b, float z, DWORD color, bool fan = false)
{
    if (fan) {
        RHWVertex v[4] = { { l, t, z, 1, color }, { r, t, z, 1, color }, { r, b, z, 1, color }, { l, b, z, 1, color } };
        d->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, v, sizeof(RHWVertex));
    } else {
        RHWVertex v[4] = { { l, t, z, 1, color }, { r, t, z, 1, color }, { l, b, z, 1, color }, { r, b, z, 1, color } };
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(RHWVertex));
    }
}

static void TexQuad(IDirect3DDevice9 *d, float l, float t, float r, float b, DWORD color = 0xffffffff)
{
    RHWTexVertex v[4] = {
        { l, t, 0, 1, color, 0, 0 }, { r, t, 0, 1, color, 1, 0 },
        { l, b, 0, 1, color, 0, 1 }, { r, b, 0, 1, color, 1, 1 },
    };
    d->SetFVF(FVF_RHWTEX);
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(RHWTexVertex));
}

static IDirect3DTexture9 *MakeTexture(IDirect3DDevice9 *d, D3DFORMAT fmt, const void *texels, int bpp)
{
    IDirect3DTexture9 *t = nullptr;
    if (FAILED(d->CreateTexture(2, 2, 1, 0, fmt, D3DPOOL_MANAGED, &t, nullptr))) return nullptr;
    D3DLOCKED_RECT lr;
    t->LockRect(0, &lr, nullptr, 0);
    for (int y = 0; y < 2; ++y) memcpy((BYTE *)lr.pBits + y * lr.Pitch, (const BYTE *)texels + y * 2 * bpp, 2 * bpp);
    t->UnlockRect(0);
    return t;
}

// NDC from backbuffer pixels, for transformed geometry with identity matrices.
static float NX(float px) { return px / 128.0f - 1.0f; }
static float NY(float py) { return 1.0f - py / 128.0f; }

int main(int argc, char **argv)
{
    // "ex": the D3D9Ex path, Direct3DCreate9Ex and CreateDeviceEx, which is the
    // one Ragexe takes.
    bool ex = argc > 1 && !strcmp(argv[1], "ex");
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "ffptest";
    RegisterClassA(&wc);
    RECT wr = { 0, 0, 256, 256 };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowA("ffptest", "ROMetal ffptest", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100,
                              wr.right - wr.left, wr.bottom - wr.top, nullptr, nullptr, wc.hInstance, nullptr);

    IDirect3D9 *d3d = nullptr;
    IDirect3D9Ex *d3dex = nullptr;
    if (ex) {
        HRESULT hr = Direct3DCreate9Ex(D3D_SDK_VERSION, &d3dex);
        if (FAILED(hr) || !d3dex) { printf("FAIL Direct3DCreate9Ex %#lx\n", hr); return 100; }
        d3d = d3dex;
        printf("using Direct3DCreate9Ex\n");
    } else {
        d3d = Direct3DCreate9(D3D_SDK_VERSION);
    }
    if (!d3d) { printf("FAIL Direct3DCreate9 returned NULL\n"); return 100; }
    D3DADAPTER_IDENTIFIER9 id;
    d3d->GetAdapterIdentifier(0, 0, &id);
    printf("adapter: %s (%s)\n", id.Description, id.Driver);

    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = 256;
    pp.BackBufferHeight = 256;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    IDirect3DDevice9 *d = nullptr;
    HRESULT hr;
    if (ex) {
        IDirect3DDevice9Ex *dex = nullptr;
        hr = d3dex->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, nullptr, &dex);
        d = dex;
    } else {
        hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d);
    }
    if (FAILED(hr)) { printf("FAIL CreateDevice %#lx\n", hr); return 101; }

    const DWORD BLUE = 0x0000ff, RED = 0xff0000, GREEN = 0x00ff00, WHITE = 0xffffff, YELLOW = 0xffff00;

    for (int frame = 0; frame < 3; ++frame) {
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xff0000ff, 1.0f, 0);
        d->BeginScene();
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);

        // 1. Untextured pre-transformed quad: missing-texture rule, RHW, pixel edges.
        d->SetFVF(FVF_RHW);
        Quad(d, 8, 8, 40, 40, 0, 0xffff0000);

        // 2. Textures with alpha blending: 8888 and 4444.
        DWORD t8888[4] = { 0xffff0000, 0xff00ff00, 0xffffff00, 0x00ffffff };
        WORD t4444[4] = { 0xff00, 0xf0f0, 0xfff0, 0x0fff };
        IDirect3DTexture9 *tex8888 = MakeTexture(d, D3DFMT_A8R8G8B8, t8888, 4);
        IDirect3DTexture9 *tex4444 = MakeTexture(d, D3DFMT_A4R4G4B4, t4444, 2);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        d->SetTexture(0, tex8888);
        TexQuad(d, 48, 8, 80, 40);
        d->SetTexture(0, tex4444);
        TexQuad(d, 88, 8, 120, 40);
        d->SetTexture(0, nullptr);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

        // 3. Transformed, indexed, from vertex and index buffers.
        IDirect3DVertexBuffer9 *vb = nullptr;
        IDirect3DIndexBuffer9 *ib = nullptr;
        d->CreateVertexBuffer(4 * sizeof(XYZVertex), D3DUSAGE_WRITEONLY, FVF_XYZ, D3DPOOL_MANAGED, &vb, nullptr);
        d->CreateIndexBuffer(6 * 2, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr);
        XYZVertex *xv;
        vb->Lock(0, 0, (void **)&xv, 0);
        xv[0] = { NX(128), NY(48), 0.5f, 0xff00ff00 };
        xv[1] = { NX(160), NY(48), 0.5f, 0xff00ff00 };
        xv[2] = { NX(128), NY(80), 0.5f, 0xff00ff00 };
        xv[3] = { NX(160), NY(80), 0.5f, 0xff00ff00 };
        vb->Unlock();
        WORD *iv;
        ib->Lock(0, 0, (void **)&iv, 0);
        WORD idx[6] = { 0, 1, 2, 2, 1, 3 };
        memcpy(iv, idx, sizeof(idx));
        ib->Unlock();
        d->SetFVF(FVF_XYZ);
        d->SetStreamSource(0, vb, 0, sizeof(XYZVertex));
        d->SetIndices(ib);
        d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);

        // 4. Depth: the nearer red quad must win over a farther green one drawn after.
        d->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        d->SetFVF(FVF_RHW);
        Quad(d, 136, 8, 168, 40, 0.5f, 0xffff0000);
        Quad(d, 136, 8, 168, 40, 0.7f, 0xff00ff00);
        d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);

        // 5. Alpha test discards alpha 0x40 against GREATER 0x80.
        d->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
        d->SetRenderState(D3DRS_ALPHAREF, 0x80);
        d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        Quad(d, 176, 8, 208, 40, 0, 0x40ff0000);
        Quad(d, 176, 24, 208, 40, 0, 0xc0ffffff);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);

        // 6. A triangle fan.
        Quad(d, 216, 8, 248, 40, 0, 0xffffffff, true);

        // 7. Fog from the specular alpha: factor 0 is all fog colour.
        d->SetRenderState(D3DRS_FOGENABLE, TRUE);
        d->SetRenderState(D3DRS_FOGCOLOR, 0xff00ff00);
        d->SetFVF(FVF_RHWSPEC);
        {
            RHWSpecVertex v[4] = {
                { 8, 48, 0, 1, 0xffff0000, 0x00000000 }, { 40, 48, 0, 1, 0xffff0000, 0x00000000 },
                { 8, 80, 0, 1, 0xffff0000, 0x00000000 }, { 40, 80, 0, 1, 0xffff0000, 0x00000000 },
            };
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(RHWSpecVertex));
        }
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);

        // 8. Lighting: one directional light straight down the view axis, red material.
        d->SetRenderState(D3DRS_LIGHTING, TRUE);
        D3DLIGHT9 light = {};
        light.Type = D3DLIGHT_DIRECTIONAL;
        light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f;
        light.Direction.z = 1.0f;
        d->SetLight(0, &light);
        d->LightEnable(0, TRUE);
        D3DMATERIAL9 mat = {};
        mat.Diffuse.r = 1.0f;
        mat.Diffuse.a = 1.0f;
        d->SetMaterial(&mat);
        d->SetFVF(FVF_XYZN);
        {
            XYZNVertex v[4] = {
                { NX(48), NY(48), 0.5f, 0, 0, -1 }, { NX(80), NY(48), 0.5f, 0, 0, -1 },
                { NX(48), NY(80), 0.5f, 0, 0, -1 }, { NX(80), NY(80), 0.5f, 0, 0, -1 },
            };
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(XYZNVertex));
        }
        d->SetRenderState(D3DRS_LIGHTING, FALSE);

        // 9. TFACTOR through a stage.
        d->SetRenderState(D3DRS_TEXTUREFACTOR, 0xffff00ff);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
        d->SetFVF(FVF_RHW);
        Quad(d, 88, 48, 120, 80, 0, 0xff000000);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);

        // 10. ColorFill into an offscreen target, StretchRect into the backbuffer.
        IDirect3DSurface9 *rt = nullptr, *bb = nullptr;
        d->CreateRenderTarget(16, 16, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr);
        d->ColorFill(rt, nullptr, 0xff00ffff);
        d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
        RECT dst = { 168, 48, 200, 80 };
        d->StretchRect(rt, nullptr, bb, &dst, D3DTEXF_LINEAR);

        // 11. A dynamic buffer: NOOVERWRITE appends, DISCARD renames.
        IDirect3DVertexBuffer9 *dyn = nullptr;
        d->CreateVertexBuffer(64 * sizeof(RHWVertex), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, FVF_RHW, D3DPOOL_DEFAULT, &dyn, nullptr);
        auto writeQuad = [&](UINT first, float l, float t, float r, float b, DWORD c, DWORD flags) {
            RHWVertex *p;
            dyn->Lock(first * sizeof(RHWVertex), 4 * sizeof(RHWVertex), (void **)&p, flags);
            p[0] = { l, t, 0, 1, c }; p[1] = { r, t, 0, 1, c }; p[2] = { l, b, 0, 1, c }; p[3] = { r, b, 0, 1, c };
            dyn->Unlock();
        };
        d->SetFVF(FVF_RHW);
        d->SetStreamSource(0, dyn, 0, sizeof(RHWVertex));
        writeQuad(0, 8, 88, 40, 120, 0xffffff00, D3DLOCK_DISCARD);
        d->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
        writeQuad(4, 48, 88, 80, 120, 0xffff8000, D3DLOCK_NOOVERWRITE);
        d->DrawPrimitive(D3DPT_TRIANGLESTRIP, 4, 2);
        writeQuad(0, 88, 88, 120, 120, 0xff8000ff, D3DLOCK_DISCARD);
        d->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
        // A plain lock over a vertex the GPU already used must not change the
        // first draw.
        writeQuad(0, 128, 88, 160, 120, 0xff00ff00, 0);
        d->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);

        // 12. A texture rewritten between two draws in one frame.
        DWORD red4[4] = { 0xffff0000, 0xffff0000, 0xffff0000, 0xffff0000 };
        IDirect3DTexture9 *live = MakeTexture(d, D3DFMT_A8R8G8B8, red4, 4);
        d->SetTexture(0, live);
        TexQuad(d, 8, 128, 40, 160);
        DWORD green4[4] = { 0xff00ff00, 0xff00ff00, 0xff00ff00, 0xff00ff00 };
        D3DLOCKED_RECT lr;
        live->LockRect(0, &lr, nullptr, 0);
        for (int y = 0; y < 2; ++y) memcpy((BYTE *)lr.pBits + y * lr.Pitch, green4 + y * 2, 8);
        live->UnlockRect(0);
        TexQuad(d, 48, 128, 80, 160);
        d->SetTexture(0, nullptr);

        // 13. State blocks: capture red-quad state, break it, apply it back.
        d->SetRenderState(D3DRS_TEXTUREFACTOR, 0xff00ffff);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
        IDirect3DStateBlock9 *sb = nullptr;
        d->CreateStateBlock(D3DSBT_ALL, &sb);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetRenderState(D3DRS_TEXTUREFACTOR, 0xffffffff);
        sb->Apply();
        d->SetFVF(FVF_RHW);
        Quad(d, 88, 128, 120, 160, 0, 0xff000000);
        sb->Release();
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);

        // 14. Scissor: a big quad that only lands inside the rect.
        RECT sc = { 136, 136, 152, 152 };
        d->SetScissorRect(&sc);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        Quad(d, 128, 128, 160, 160, 0, 0xffffffff);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

        // 16. Destination alpha on an X8R8G8B8 target reads as one, even after
        // a draw wrote alpha 0 there: the client's auras blend against it.
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        d->SetFVF(FVF_RHW);
        Quad(d, 8, 168, 40, 200, 0, 0x00000080);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVDESTALPHA);
        Quad(d, 8, 168, 40, 200, 0, 0x00ffffff);
        // 17. An invalid blend factor (0) is ZERO: ZERO/ONE keeps what is there.
        Quad(d, 48, 168, 80, 200, 0, 0xffff0000);
        d->SetRenderState(D3DRS_SRCBLEND, 0);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        Quad(d, 48, 168, 80, 200, 0, 0xff00ff00);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

        // 18. Partial updates between draws, twice in one frame: each draw
        // must see the texture as it was when it was issued.
        {
            IDirect3DTexture9 *part = nullptr;
            d->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &part, nullptr);
            auto fill = [&](const RECT *r, DWORD color) {
                D3DLOCKED_RECT plr;
                part->LockRect(0, &plr, r, 0);
                LONG w = r ? r->right - r->left : 4, h = r ? r->bottom - r->top : 4;
                for (LONG y = 0; y < h; ++y)
                    for (LONG x = 0; x < w; ++x) ((DWORD *)((BYTE *)plr.pBits + y * plr.Pitch))[x] = color;
                part->UnlockRect(0);
            };
            fill(nullptr, 0xffff0000);
            d->SetTexture(0, part);
            TexQuad(d, 88, 168, 120, 200);           // all red
            RECT right = { 2, 0, 4, 4 };
            fill(&right, 0xff00ff00);
            TexQuad(d, 128, 168, 160, 200);          // red | green
            RECT bottomLeft = { 0, 2, 2, 4 };
            fill(&bottomLeft, 0xff0000ff);
            TexQuad(d, 168, 168, 200, 200);          // red | green, blue below left
            d->SetTexture(0, nullptr);
            part->Release();
        }

        // 19. Unbinding the depth buffer for 2D and binding it back, the way
        // the client draws UI between 3D: drawn without depth meanwhile, and
        // the depth buffer comes back as it was.
        {
            IDirect3DSurface9 *depth = nullptr;
            d->GetDepthStencilSurface(&depth);
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
            d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
            d->SetFVF(FVF_RHW);
            Quad(d, 208, 168, 240, 200, 0.5f, 0xffff0000);  // red, depth 0.5
            d->SetDepthStencilSurface(nullptr);
            d->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0); // no depth buffer: nothing to clear
            Quad(d, 208, 168, 240, 200, 0.9f, 0xff00ff00);  // green, no depth test or write
            d->SetDepthStencilSurface(depth);
            Quad(d, 208, 168, 240, 200, 0.7f, 0xff0000ff);  // blue, behind red's 0.5: rejected
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
            depth->Release();
        }

        // 20. A render target used between backbuffer draws, the way the client
        // draws each character: clear it, draw into it, draw it onto the
        // backbuffer — three times, each copy showing its own contents.
        // Then a fourth use that does not clear, building on the third.
        {
            IDirect3DTexture9 *rtt = nullptr;
            IDirect3DSurface9 *rtSurf = nullptr, *rtDepth = nullptr, *mainDepth = nullptr, *mainRT = nullptr;
            d->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtt, nullptr);
            rtt->GetSurfaceLevel(0, &rtSurf);
            d->CreateDepthStencilSurface(64, 64, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &rtDepth, nullptr);
            d->GetDepthStencilSurface(&mainDepth);
            d->GetRenderTarget(0, &mainRT);
            const DWORD clearColors[3] = { 0xffff0000, 0xff00ff00, 0xff0000ff };
            const DWORD quadColors[3] = { 0xffffff00, 0xff00ffff, 0xffff00ff };
            for (int i = 0; i < 4; ++i) {
                d->SetRenderTarget(0, rtSurf);
                d->SetDepthStencilSurface(rtDepth);
                d->SetFVF(FVF_RHW);
                if (i < 3) {
                    d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, clearColors[i], 1.0f, 0);
                    Quad(d, 0, 0, 32, 64, 0, quadColors[i]);         // left half
                } else {
                    Quad(d, 32, 0, 64, 64, 0, 0xffffffff);           // right half only, no clear
                }
                d->SetRenderTarget(0, mainRT);
                d->SetDepthStencilSurface(mainDepth);
                d->SetTexture(0, rtt);
                TexQuad(d, 8.0f + 40 * i, 208, 40.0f + 40 * i, 240);
                d->SetTexture(0, nullptr);
            }
            rtSurf->Release(); rtt->Release(); rtDepth->Release(); mainDepth->Release(); mainRT->Release();
        }

        // 21. A render target's depth kept across a trip to the backbuffer
        // when the next use does not clear it: the farther quad drawn in the
        // second use must lose to the nearer one from the first.
        {
            IDirect3DTexture9 *rtt = nullptr;
            IDirect3DSurface9 *rtSurf = nullptr, *rtDepth = nullptr, *mainDepth = nullptr, *mainRT = nullptr;
            d->CreateTexture(32, 32, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtt, nullptr);
            rtt->GetSurfaceLevel(0, &rtSurf);
            d->CreateDepthStencilSurface(32, 32, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &rtDepth, nullptr);
            d->GetDepthStencilSurface(&mainDepth);
            d->GetRenderTarget(0, &mainRT);
            d->SetFVF(FVF_RHW);
            d->SetRenderTarget(0, rtSurf);
            d->SetDepthStencilSurface(rtDepth);
            d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1.0f, 0);
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
            d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
            Quad(d, 0, 0, 32, 32, 0.3f, 0xffff0000);                  // red, near
            d->SetRenderTarget(0, mainRT);
            d->SetDepthStencilSurface(mainDepth);
            Quad(d, 208, 208, 216, 216, 0.0f, 0xffffffff);            // something on the backbuffer
            d->SetRenderTarget(0, rtSurf);
            d->SetDepthStencilSurface(rtDepth);
            Quad(d, 0, 0, 32, 32, 0.6f, 0xff00ff00);                  // green, farther: rejected
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
            d->SetRenderTarget(0, mainRT);
            d->SetDepthStencilSurface(mainDepth);
            d->SetTexture(0, rtt);
            TexQuad(d, 216, 208, 248, 240);
            d->SetTexture(0, nullptr);
            rtSurf->Release(); rtt->Release(); rtDepth->Release(); mainDepth->Release(); mainRT->Release();
        }

        // 22. A texture drawn into a render target, magnified and blended, and
        // that drawn onto the backbuffer: how the client draws sprites. With
        // ROMETAL_SPRITES the texture is drawn from an upscaled copy, which
        // must keep each texel's middle its own colour and its transparency.
        {
            IDirect3DTexture9 *rtt = nullptr;
            IDirect3DSurface9 *rtSurf = nullptr, *mainRT = nullptr, *mainDepth = nullptr;
            d->CreateTexture(32, 32, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtt, nullptr);
            rtt->GetSurfaceLevel(0, &rtSurf);
            d->GetRenderTarget(0, &mainRT);
            d->GetDepthStencilSurface(&mainDepth);
            d->SetRenderTarget(0, rtSurf);
            d->SetDepthStencilSurface(nullptr);
            d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff0000ff, 1.0f, 0);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetTexture(0, tex8888);
            TexQuad(d, 0, 0, 32, 32);                                   // 16x16 per texel
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetRenderTarget(0, mainRT);
            d->SetDepthStencilSurface(mainDepth);
            d->SetTexture(0, rtt);
            TexQuad(d, 168, 208, 200, 240);
            d->SetTexture(0, nullptr);
            rtSurf->Release(); rtt->Release(); mainRT->Release(); mainDepth->Release();
        }

        // 23. A render target smaller than the backbuffer, drawn with the
        // backbuffer's own depth buffer (D3D9 allows a larger one), as the
        // client does: the farther quad must lose to the nearer one, at any
        // render scale.
        {
            IDirect3DTexture9 *rtt = nullptr;
            IDirect3DSurface9 *rtSurf = nullptr, *mainRT = nullptr;
            d->CreateTexture(32, 32, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtt, nullptr);
            rtt->GetSurfaceLevel(0, &rtSurf);
            d->GetRenderTarget(0, &mainRT);
            d->SetRenderTarget(0, rtSurf);                              // the main depth buffer stays bound
            d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff0000ff, 1.0f, 0);
            d->SetFVF(FVF_RHW);
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
            d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
            Quad(d, 0, 0, 32, 32, 0.3f, 0xffff0000);                  // red, near
            Quad(d, 0, 0, 32, 32, 0.6f, 0xff00ff00);                  // green, farther: rejected
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
            d->SetRenderTarget(0, mainRT);
            d->SetTexture(0, rtt);
            TexQuad(d, 8, 244, 40, 252);
            d->SetTexture(0, nullptr);
            rtSurf->Release(); rtt->Release(); mainRT->Release();
        }

        // 15. Clear of a rect, after drawing.
        D3DRECT cr = { 168, 128, 200, 160 };
        d->Clear(1, &cr, D3DCLEAR_TARGET, 0xffffff00, 1.0f, 0);

        d->EndScene();

        if (frame == 2) {
            IDirect3DSurface9 *sys = nullptr;
            d->CreateOffscreenPlainSurface(256, 256, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr);
            hr = d->GetRenderTargetData(bb, sys);
            if (FAILED(hr)) { printf("FAIL GetRenderTargetData %#lx\n", hr); return 102; }
            sys->LockRect(&readback, nullptr, D3DLOCK_READONLY);

            Expect("clear colour", 250, 250, BLUE);
            Expect("untextured quad: inside", 24, 24, RED);
            Expect("untextured quad: first column", 8, 24, RED);
            Expect("untextured quad: last column", 39, 24, RED);
            Expect("untextured quad: left of it", 7, 24, BLUE);
            Expect("untextured quad: right of it", 40, 24, BLUE);
            Expect("untextured quad: last row", 24, 39, RED);
            Expect("untextured quad: below it", 24, 40, BLUE);
            Expect("A8R8G8B8 texel 0,0", 56, 16, RED);
            Expect("A8R8G8B8 texel 1,0", 72, 16, GREEN);
            Expect("A8R8G8B8 texel 0,1", 56, 32, YELLOW);
            Expect("A8R8G8B8 transparent texel blends away", 72, 32, BLUE);
            Expect("A4R4G4B4 texel 0,0", 96, 16, RED);
            Expect("A4R4G4B4 texel 1,0", 112, 16, GREEN);
            Expect("A4R4G4B4 texel 0,1", 96, 32, YELLOW);
            Expect("A4R4G4B4 transparent texel blends away", 112, 32, BLUE);
            Expect("indexed VB/IB draw", 144, 64, GREEN);
            Expect("depth test keeps the nearer quad", 152, 24, RED);
            Expect("alpha test discards", 192, 16, BLUE);
            Expect("alpha test passes", 192, 32, WHITE);
            Expect("triangle fan", 232, 24, WHITE);
            Expect("specular-alpha fog", 24, 64, GREEN);
            Expect("directional light", 64, 64, RED);
            Expect("TFACTOR stage", 104, 64, 0xff00ff);
            Expect("ColorFill + StretchRect", 184, 64, 0x00ffff);
            Expect("dynamic VB, DISCARD", 24, 104, YELLOW);
            Expect("dynamic VB, NOOVERWRITE", 64, 104, 0xff8000);
            Expect("dynamic VB, DISCARD again", 104, 104, 0x8000ff);
            Expect("dynamic VB, plain lock after use", 144, 104, GREEN);
            Expect("texture before mid-frame update", 24, 144, RED);
            Expect("texture after mid-frame update", 64, 144, GREEN);
            Expect("state block applied", 104, 144, 0x00ffff);
            Expect("scissor: inside", 144, 144, WHITE);
            Expect("scissor: outside", 130, 130, BLUE);
            Expect("rect clear after drawing", 184, 144, YELLOW);
            Expect("DESTALPHA on X8R8G8B8 reads one", 24, 184, WHITE);
            Expect("invalid blend factor is ZERO", 64, 184, RED);
            Expect("partial update: first draw, left", 96, 176, RED);
            Expect("partial update: first draw, right", 112, 176, RED);
            Expect("partial update: second draw, left", 136, 176, RED);
            Expect("partial update: second draw, right", 152, 176, GREEN);
            Expect("partial update: second draw, bottom left", 136, 192, RED);
            Expect("partial update: third draw, top left", 176, 176, RED);
            Expect("partial update: third draw, right", 192, 192, GREEN);
            Expect("partial update: third draw, bottom left", 176, 192, BLUE);
            Expect("depth unbound and rebound for 2D", 224, 184, GREEN);
            Expect("render target use 1: drawn", 16, 224, YELLOW);
            Expect("render target use 1: cleared", 32, 224, RED);
            Expect("render target use 2: drawn", 56, 224, 0x00ffff);
            Expect("render target use 2: cleared", 72, 224, GREEN);
            Expect("render target use 3: drawn", 96, 224, 0xff00ff);
            Expect("render target use 3: cleared", 112, 224, BLUE);
            Expect("render target use 4 keeps use 3's left", 136, 224, 0xff00ff);
            Expect("render target use 4 draws its right", 152, 224, WHITE);
            Expect("render target depth kept when not cleared", 232, 224, RED);
            Expect("texture into a render target: texel 0,0", 176, 216, RED);
            Expect("texture into a render target: texel 1,0", 192, 216, GREEN);
            Expect("texture into a render target: texel 0,1", 176, 232, YELLOW);
            Expect("texture into a render target: transparent texel", 192, 232, BLUE);
            Expect("smaller render target with the main depth buffer", 24, 248, RED);
            sys->UnlockRect();
            sys->Release();
        }

        d->Present(nullptr, nullptr, nullptr, nullptr);

        tex8888->Release(); tex4444->Release(); live->Release();
        vb->Release(); ib->Release(); dyn->Release();
        rt->Release(); bb->Release();
        d->SetStreamSource(0, nullptr, 0, 0);
        d->SetIndices(nullptr);
    }

    // A few frames on screen, to see it presents at all.
    for (int i = 0; i < 30; ++i) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000 | (i * 8), 1.0f, 0);
        d->Present(nullptr, nullptr, nullptr, nullptr);
    }

    ULONG left = d->Release();
    d3d->Release();
    printf("%d/%d checks passed; device refs left after release: %lu\n", checks - failures, checks, left);
    DestroyWindow(hwnd);
    return failures;
}
