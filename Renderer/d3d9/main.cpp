// ROMetal's d3d9.dll entry points.
#include "common.h"
#include "interface.h"

using namespace rometal;

extern "C" {

__declspec(dllexport) IDirect3D9 *WINAPI Direct3DCreate9(UINT sdk)
{
    romtl_init_params init;
    if (!BridgeInit(&init)) {
        Log(1, "Direct3DCreate9 failed: ROMetal's Metal backend is not available");
        return nullptr;
    }
    Log(2, "Direct3DCreate9(%u) on %s", sdk, init.device_name);
    return new Interface(init, false);
}

__declspec(dllexport) HRESULT WINAPI Direct3DCreate9Ex(UINT sdk, IDirect3D9Ex **out)
{
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    romtl_init_params init;
    if (!BridgeInit(&init)) {
        Log(1, "Direct3DCreate9Ex failed: ROMetal's Metal backend is not available");
        return D3DERR_NOTAVAILABLE;
    }
    Log(2, "Direct3DCreate9Ex(%u) on %s", sdk, init.device_name);
    *out = new Interface(init, true);
    return D3D_OK;
}

__declspec(dllexport) int WINAPI D3DPERF_BeginEvent(D3DCOLOR color, LPCWSTR name) { (void)color; (void)name; return 0; }
__declspec(dllexport) int WINAPI D3DPERF_EndEvent(void) { return 0; }
__declspec(dllexport) DWORD WINAPI D3DPERF_GetStatus(void) { return 0; }
__declspec(dllexport) BOOL WINAPI D3DPERF_QueryRepeatFrame(void) { return FALSE; }
__declspec(dllexport) void WINAPI D3DPERF_SetMarker(D3DCOLOR color, LPCWSTR name) { (void)color; (void)name; }
__declspec(dllexport) void WINAPI D3DPERF_SetOptions(DWORD options) { (void)options; }
__declspec(dllexport) void WINAPI D3DPERF_SetRegion(D3DCOLOR color, LPCWSTR name) { (void)color; (void)name; }
__declspec(dllexport) void WINAPI DebugSetLevel(void) {}
__declspec(dllexport) void WINAPI DebugSetMute(void) {}
__declspec(dllexport) void *WINAPI Direct3DShaderValidatorCreate9(void) { return nullptr; }
__declspec(dllexport) void WINAPI PSGPError(void) {}
__declspec(dllexport) void WINAPI PSGPSampleTexture(void) {}
__declspec(dllexport) int WINAPI Direct3D9EnableMaximizedWindowedModeShim(UINT unknown) { (void)unknown; return 0; }
__declspec(dllexport) IDirect3D9 *WINAPI Direct3DCreate9On12(UINT sdk, void *args, UINT count)
{
    (void)args; (void)count;
    return Direct3DCreate9(sdk);
}
__declspec(dllexport) HRESULT WINAPI Direct3DCreate9On12Ex(UINT sdk, void *args, UINT count, IDirect3D9Ex **out)
{
    (void)args; (void)count;
    return Direct3DCreate9Ex(sdk, out);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
    return TRUE;
}

} // extern "C"
