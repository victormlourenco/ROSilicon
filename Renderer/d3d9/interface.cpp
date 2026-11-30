#include "interface.h"
#include "device.h"

#include <stdio.h>
#include <stdlib.h>

namespace rometal {

Interface::Interface(const romtl_init_params &init, bool ex) : m_init(init), m_ex(ex)
{
    LoadModes();
}

void Interface::LoadModes()
{
    // Every distinct size and refresh rate the primary monitor offers at
    // 32 bits, offered for both 32- and 16-bit formats: the client's setup
    // lists those, and the display itself is always 32-bit here.
    DEVMODEW dm;
    UINT cap = 64;
    m_modes = (Mode *)malloc(cap * sizeof(Mode));
    for (DWORD i = 0;; ++i) {
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(nullptr, i, &dm)) break;
        if (dm.dmBitsPerPel && dm.dmBitsPerPel != 32) continue;
        bool dup = false;
        for (UINT j = 0; j < m_modeCount; ++j)
            if (m_modes[j].w == dm.dmPelsWidth && m_modes[j].h == dm.dmPelsHeight &&
                m_modes[j].refresh == dm.dmDisplayFrequency) { dup = true; break; }
        if (dup) continue;
        if (m_modeCount == cap) { cap *= 2; m_modes = (Mode *)realloc(m_modes, cap * sizeof(Mode)); }
        m_modes[m_modeCount++] = { dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency };
    }
    if (!m_modeCount) {
        D3DDISPLAYMODE cur;
        GetAdapterDisplayMode(0, &cur);
        m_modes[m_modeCount++] = { cur.Width, cur.Height, cur.RefreshRate };
    }
    // Sorted by size then refresh rate, as Windows drivers report them.
    for (UINT i = 1; i < m_modeCount; ++i) {
        Mode m = m_modes[i];
        UINT j = i;
        while (j > 0 && (m_modes[j - 1].w > m.w || (m_modes[j - 1].w == m.w &&
               (m_modes[j - 1].h > m.h || (m_modes[j - 1].h == m.h && m_modes[j - 1].refresh > m.refresh))))) {
            m_modes[j] = m_modes[j - 1];
            --j;
        }
        m_modes[j] = m;
    }
}

HRESULT STDMETHODCALLTYPE Interface::QueryInterface(REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirect3D9) ||
        (m_ex && IsEqualGUID(riid, IID_IDirect3D9Ex))) {
        *out = static_cast<IDirect3D9Ex *>(this);
        AddRef();
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE Interface::AddRef() { return (ULONG)InterlockedIncrement(&m_refs); }

ULONG STDMETHODCALLTYPE Interface::Release()
{
    LONG r = InterlockedDecrement(&m_refs);
    if (r == 0) {
        free(m_modes);
        delete this;
    }
    return (ULONG)r;
}

HRESULT STDMETHODCALLTYPE Interface::RegisterSoftwareDevice(void *init) { (void)init; return D3D_OK; }

UINT STDMETHODCALLTYPE Interface::GetAdapterCount() { return 1; }

HRESULT STDMETHODCALLTYPE Interface::GetAdapterIdentifier(UINT adapter, DWORD flags, D3DADAPTER_IDENTIFIER9 *id)
{
    (void)flags;
    if (adapter != 0 || !id) return D3DERR_INVALIDCALL;
    memset(id, 0, sizeof(*id));
    snprintf(id->Driver, sizeof(id->Driver), "rometal.dll");
    snprintf(id->Description, sizeof(id->Description), "%s (ROMetal)", m_init.device_name);
    snprintf(id->DeviceName, sizeof(id->DeviceName), "\\\\.\\DISPLAY1");
    id->DriverVersion.QuadPart = 0x0006000E00010000ULL; // 6.14.1.0
    id->VendorId = 0x106b; // Apple
    id->DeviceId = 0x0001;
    id->SubSysId = 0;
    id->Revision = 0;
    static const GUID guid = { 0x524f4d54, 0x6c61, 0x4d65, { 0x74, 0x61, 0x6c, 0x44, 0x33, 0x44, 0x39, 0x00 } };
    id->DeviceIdentifier = guid;
    id->WHQLLevel = 1;
    return D3D_OK;
}

static bool IsDisplayFormat(D3DFORMAT f)
{
    return f == D3DFMT_X8R8G8B8 || f == D3DFMT_R5G6B5 || f == D3DFMT_X1R5G5B5 || f == D3DFMT_A8R8G8B8;
}

UINT STDMETHODCALLTYPE Interface::GetAdapterModeCount(UINT adapter, D3DFORMAT fmt)
{
    if (adapter != 0 || !IsDisplayFormat(fmt) || fmt == D3DFMT_A8R8G8B8) return 0;
    return m_modeCount;
}

HRESULT STDMETHODCALLTYPE Interface::EnumAdapterModes(UINT adapter, D3DFORMAT fmt, UINT index, D3DDISPLAYMODE *mode)
{
    if (adapter != 0 || !mode || !IsDisplayFormat(fmt) || fmt == D3DFMT_A8R8G8B8) return D3DERR_INVALIDCALL;
    if (index >= m_modeCount) return D3DERR_INVALIDCALL;
    mode->Width = m_modes[index].w;
    mode->Height = m_modes[index].h;
    mode->RefreshRate = m_modes[index].refresh;
    mode->Format = fmt;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Interface::GetAdapterDisplayMode(UINT adapter, D3DDISPLAYMODE *mode)
{
    if (adapter != 0 || !mode) return D3DERR_INVALIDCALL;
    DEVMODEW dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) {
        mode->Width = dm.dmPelsWidth;
        mode->Height = dm.dmPelsHeight;
        mode->RefreshRate = dm.dmDisplayFrequency;
    } else {
        mode->Width = GetSystemMetrics(SM_CXSCREEN);
        mode->Height = GetSystemMetrics(SM_CYSCREEN);
        mode->RefreshRate = 60;
    }
    mode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Interface::CheckDeviceType(UINT adapter, D3DDEVTYPE type, D3DFORMAT display, D3DFORMAT backbuffer, BOOL windowed)
{
    (void)type;
    if (adapter != 0) return D3DERR_INVALIDCALL;
    if (!IsDisplayFormat(display) || display == D3DFMT_A8R8G8B8) return D3DERR_NOTAVAILABLE;
    if (backbuffer == D3DFMT_UNKNOWN) return windowed ? D3D_OK : D3DERR_INVALIDCALL;
    if (!IsDisplayFormat(backbuffer) && backbuffer != D3DFMT_A1R5G5B5) return D3DERR_NOTAVAILABLE;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Interface::CheckDeviceFormat(UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFmt, DWORD usage,
                                                       D3DRESOURCETYPE rtype, D3DFORMAT fmt)
{
    (void)type; (void)adapterFmt;
    if (adapter != 0) return D3DERR_INVALIDCALL;
    FormatInfo fi = GetFormatInfo(fmt);
    if (fi.romtl == ROMTL_FMT_NONE) return D3DERR_NOTAVAILABLE;
    if (rtype == D3DRTYPE_VOLUMETEXTURE || rtype == D3DRTYPE_VOLUME) return D3DERR_NOTAVAILABLE;
    if (usage & (D3DUSAGE_QUERY_SRGBREAD | D3DUSAGE_QUERY_SRGBWRITE | D3DUSAGE_QUERY_VERTEXTEXTURE |
                 D3DUSAGE_QUERY_LEGACYBUMPMAP | D3DUSAGE_DMAP))
        return D3DERR_NOTAVAILABLE;
    if (usage & D3DUSAGE_DEPTHSTENCIL) return fi.depth ? D3D_OK : D3DERR_NOTAVAILABLE;
    if (fi.depth) {
        // Depth formats as plain surfaces only; as textures they would need
        // shadow sampling, which the fixed-function pipeline does not do.
        return rtype == D3DRTYPE_SURFACE ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    if (usage & D3DUSAGE_RENDERTARGET && !fi.renderable) return D3DERR_NOTAVAILABLE;
    if (usage & D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING && !fi.renderable) return D3DERR_NOTAVAILABLE;
    if (usage & D3DUSAGE_AUTOGENMIPMAP) {
        if (fi.block || fi.romtl == ROMTL_FMT_R32F) return D3DOK_NOAUTOGEN;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Interface::CheckDeviceMultiSampleType(UINT adapter, D3DDEVTYPE type, D3DFORMAT fmt, BOOL windowed,
                                                                D3DMULTISAMPLE_TYPE ms, DWORD *quality)
{
    (void)type; (void)fmt; (void)windowed;
    if (adapter != 0) return D3DERR_INVALIDCALL;
    if (ms == D3DMULTISAMPLE_NONE) {
        if (quality) *quality = 1;
        return D3D_OK;
    }
    if (quality) *quality = 0;
    return D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE Interface::CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE type, D3DFORMAT adapterFmt, D3DFORMAT rtFmt, D3DFORMAT dsFmt)
{
    (void)type; (void)adapterFmt; (void)rtFmt;
    if (adapter != 0) return D3DERR_INVALIDCALL;
    return GetFormatInfo(dsFmt).depth ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE Interface::CheckDeviceFormatConversion(UINT adapter, D3DDEVTYPE type, D3DFORMAT src, D3DFORMAT dst)
{
    (void)type;
    if (adapter != 0) return D3DERR_INVALIDCALL;
    return GetFormatInfo(src).renderable && GetFormatInfo(dst).renderable ? D3D_OK : D3DERR_NOTAVAILABLE;
}

void Interface::FillCaps(D3DCAPS9 *c) const
{
    memset(c, 0, sizeof(*c));
    c->DeviceType = D3DDEVTYPE_HAL;
    c->AdapterOrdinal = 0;
    c->Caps = 0;
    c->Caps2 = D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA | D3DCAPS2_CANMANAGERESOURCE;
    c->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD | D3DCAPS3_COPY_TO_VIDMEM | D3DCAPS3_COPY_TO_SYSTEMMEM;
    c->PresentationIntervals = D3DPRESENT_INTERVAL_IMMEDIATE | D3DPRESENT_INTERVAL_ONE;
    c->CursorCaps = D3DCURSORCAPS_COLOR;
    c->DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                 D3DDEVCAPS_TLVERTEXVIDEOMEMORY | D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                 D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP | D3DDEVCAPS_TEXTURENONLOCALVIDMEM |
                 D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_HWTRANSFORMANDLIGHT |
                 D3DDEVCAPS_CANBLTSYSTONONLOCAL | D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_PUREDEVICE;
    c->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW |
                           D3DPMISCCAPS_COLORWRITEENABLE | D3DPMISCCAPS_TSSARGTEMP | D3DPMISCCAPS_BLENDOP |
                           D3DPMISCCAPS_SEPARATEALPHABLEND | D3DPMISCCAPS_FOGANDSPECULARALPHA |
                           D3DPMISCCAPS_PERSTAGECONSTANT | D3DPMISCCAPS_FOGVERTEXCLAMPED;
    c->RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE |
                    D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_ZFOG | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_FOGRANGE |
                    D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_SCISSORTEST | D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS |
                    D3DPRASTERCAPS_DEPTHBIAS;
    DWORD cmp = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL |
                D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    c->ZCmpCaps = cmp;
    c->AlphaCmpCaps = cmp;
    DWORD blend = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR |
                  D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA |
                  D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_INVDESTCOLOR |
                  D3DPBLENDCAPS_SRCALPHASAT | D3DPBLENDCAPS_BOTHSRCALPHA | D3DPBLENDCAPS_BOTHINVSRCALPHA |
                  D3DPBLENDCAPS_BLENDFACTOR;
    c->SrcBlendCaps = blend;
    c->DestBlendCaps = blend;
    c->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB |
                   D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
    c->TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_PROJECTED |
                     D3DPTEXTURECAPS_CUBEMAP | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_MIPCUBEMAP |
                     D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE;
    DWORD filter = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC |
                   D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
                   D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    c->TextureFilterCaps = filter;
    c->CubeTextureFilterCaps = filter;
    c->VolumeTextureFilterCaps = 0;
    DWORD address = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                    D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV | D3DPTADDRESSCAPS_MIRRORONCE;
    c->TextureAddressCaps = address;
    c->VolumeTextureAddressCaps = 0;
    c->LineCaps = D3DLINECAPS_TEXTURE | D3DLINECAPS_ZTEST | D3DLINECAPS_BLEND | D3DLINECAPS_ALPHACMP | D3DLINECAPS_FOG;
    c->MaxTextureWidth = 8192;
    c->MaxTextureHeight = 8192;
    c->MaxVolumeExtent = 0;
    c->MaxTextureRepeat = 8192;
    c->MaxTextureAspectRatio = 8192;
    c->MaxAnisotropy = 16;
    c->MaxVertexW = 1e10f;
    c->GuardBandLeft = -32768.0f;
    c->GuardBandTop = -32768.0f;
    c->GuardBandRight = 32768.0f;
    c->GuardBandBottom = 32768.0f;
    c->ExtentsAdjust = 0.0f;
    c->StencilCaps = D3DSTENCILCAPS_KEEP | D3DSTENCILCAPS_ZERO | D3DSTENCILCAPS_REPLACE | D3DSTENCILCAPS_INCRSAT |
                     D3DSTENCILCAPS_DECRSAT | D3DSTENCILCAPS_INVERT | D3DSTENCILCAPS_INCR | D3DSTENCILCAPS_DECR |
                     D3DSTENCILCAPS_TWOSIDED;
    c->FVFCaps = 8 | D3DFVFCAPS_PSIZE;
    c->TextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 |
                       D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_MODULATE2X | D3DTEXOPCAPS_MODULATE4X |
                       D3DTEXOPCAPS_ADD | D3DTEXOPCAPS_ADDSIGNED | D3DTEXOPCAPS_ADDSIGNED2X |
                       D3DTEXOPCAPS_SUBTRACT | D3DTEXOPCAPS_ADDSMOOTH | D3DTEXOPCAPS_BLENDDIFFUSEALPHA |
                       D3DTEXOPCAPS_BLENDTEXTUREALPHA | D3DTEXOPCAPS_BLENDFACTORALPHA |
                       D3DTEXOPCAPS_BLENDTEXTUREALPHAPM | D3DTEXOPCAPS_BLENDCURRENTALPHA |
                       D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATECOLOR_ADDALPHA |
                       D3DTEXOPCAPS_MODULATEINVALPHA_ADDCOLOR | D3DTEXOPCAPS_MODULATEINVCOLOR_ADDALPHA |
                       D3DTEXOPCAPS_DOTPRODUCT3 | D3DTEXOPCAPS_MULTIPLYADD | D3DTEXOPCAPS_LERP;
    c->MaxTextureBlendStages = 8;
    c->MaxSimultaneousTextures = 8;
    c->VertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 | D3DVTXPCAPS_DIRECTIONALLIGHTS |
                              D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER | D3DVTXPCAPS_TEXGEN_SPHEREMAP;
    c->MaxActiveLights = ROMTL_MAX_LIGHTS;
    c->MaxUserClipPlanes = 0;
    c->MaxVertexBlendMatrices = 0;
    c->MaxVertexBlendMatrixIndex = 0;
    c->MaxPointSize = 256.0f;
    c->MaxPrimitiveCount = 0x555555;
    c->MaxVertexIndex = 0xffffff;
    c->MaxStreams = 1;
    c->MaxStreamStride = 508;
    // No shaders: ROMetal is the fixed-function pipeline, and saying so is
    // what keeps a client that has both paths on the one that works.
    c->VertexShaderVersion = D3DVS_VERSION(0, 0);
    c->MaxVertexShaderConst = 0;
    c->PixelShaderVersion = D3DPS_VERSION(0, 0);
    c->PixelShader1xMaxValue = 0.0f;
    c->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET | D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES;
    c->MaxNpatchTessellationLevel = 0.0f;
    c->MasterAdapterOrdinal = 0;
    c->AdapterOrdinalInGroup = 0;
    c->NumberOfAdaptersInGroup = 1;
    c->DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N | D3DDTCAPS_SHORT2N | D3DDTCAPS_SHORT4N |
                   D3DDTCAPS_USHORT2N | D3DDTCAPS_USHORT4N | D3DDTCAPS_FLOAT16_2 | D3DDTCAPS_FLOAT16_4;
    c->NumSimultaneousRTs = 1;
    c->StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                               D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    c->VertexTextureFilterCaps = 0;
    c->MaxVShaderInstructionsExecuted = 0;
    c->MaxPShaderInstructionsExecuted = 0;
}

HRESULT STDMETHODCALLTYPE Interface::GetDeviceCaps(UINT adapter, D3DDEVTYPE type, D3DCAPS9 *caps)
{
    if (adapter != 0 || !caps) return D3DERR_INVALIDCALL;
    FillCaps(caps);
    caps->DeviceType = type;
    return D3D_OK;
}

HMONITOR STDMETHODCALLTYPE Interface::GetAdapterMonitor(UINT adapter)
{
    if (adapter != 0) return nullptr;
    POINT pt = { 0, 0 };
    return MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
}

HRESULT Interface::CreateDeviceInternal(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                        D3DPRESENT_PARAMETERS *pp, bool ex, IDirect3DDevice9Ex **device)
{
    if (!device) return D3DERR_INVALIDCALL;
    *device = nullptr;
    if (adapter != 0 || !pp) return D3DERR_INVALIDCALL;
    if (type == D3DDEVTYPE_NULLREF) return D3DERR_NOTAVAILABLE;
    Device *d = new Device(this, adapter, type, focus, flags, ex);
    HRESULT hr = d->Init(pp);
    if (FAILED(hr)) {
        RLOG_WARN("CreateDevice%s failed: %#lx", ex ? "Ex" : "", (unsigned long)hr);
        d->Release();
        return hr;
    }
    *device = d;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Interface::CreateDevice(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                                  D3DPRESENT_PARAMETERS *pp, IDirect3DDevice9 **device)
{
    IDirect3DDevice9Ex *d = nullptr;
    HRESULT hr = CreateDeviceInternal(adapter, type, focus, flags, pp, false, &d);
    if (device) *device = d;
    return hr;
}

HRESULT STDMETHODCALLTYPE Interface::CreateDeviceEx(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                                    D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *mode,
                                                    IDirect3DDevice9Ex **device)
{
    (void)mode; // the fullscreen mode follows from the backbuffer size, as for CreateDevice
    return CreateDeviceInternal(adapter, type, focus, flags, pp, true, device);
}

UINT STDMETHODCALLTYPE Interface::GetAdapterModeCountEx(UINT adapter, const D3DDISPLAYMODEFILTER *filter)
{
    return GetAdapterModeCount(adapter, filter ? filter->Format : D3DFMT_X8R8G8B8);
}

HRESULT STDMETHODCALLTYPE Interface::EnumAdapterModesEx(UINT adapter, const D3DDISPLAYMODEFILTER *filter, UINT index,
                                                        D3DDISPLAYMODEEX *mode)
{
    if (!mode) return D3DERR_INVALIDCALL;
    D3DDISPLAYMODE m;
    HRESULT hr = EnumAdapterModes(adapter, filter ? filter->Format : D3DFMT_X8R8G8B8, index, &m);
    if (FAILED(hr)) return hr;
    mode->Width = m.Width;
    mode->Height = m.Height;
    mode->RefreshRate = m.RefreshRate;
    mode->Format = m.Format;
    mode->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Interface::GetAdapterDisplayModeEx(UINT adapter, D3DDISPLAYMODEEX *mode, D3DDISPLAYROTATION *rotation)
{
    D3DDISPLAYMODE m;
    HRESULT hr = GetAdapterDisplayMode(adapter, &m);
    if (FAILED(hr)) return hr;
    if (mode) {
        mode->Width = m.Width;
        mode->Height = m.Height;
        mode->RefreshRate = m.RefreshRate;
        mode->Format = m.Format;
        mode->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    }
    if (rotation) *rotation = D3DDISPLAYROTATION_IDENTITY;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE Interface::GetAdapterLUID(UINT adapter, LUID *luid)
{
    if (adapter != 0 || !luid) return D3DERR_INVALIDCALL;
    luid->LowPart = 0x524f4d54; // "ROMT": stable, and unlike any real adapter's
    luid->HighPart = 0;
    return D3D_OK;
}

} // namespace rometal
