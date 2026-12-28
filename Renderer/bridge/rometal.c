/*
 * rometal.dll — the PE half of the bridge between ROMetal's d3d9.dll and
 * Metal.
 *
 * It holds no logic. Wine loads it as a builtin (the build stamps the builtin
 * marker into it), which is what earns it a unixlib: rometal.so, found in the
 * aarch64-unix folder beside the i386-windows folder it came from. This file
 * does what Wine's own winecrt0 would — ask ntdll for the unixlib handle and
 * the dispatcher — so it builds with a stock mingw and no Wine import
 * libraries, then exports one function, rometal_call, for d3d9.dll to send
 * everything through.
 */
#include <windows.h>
#include <winternl.h>
#include <stdint.h>

typedef uint64_t unixlib_handle_t;
typedef NTSTATUS (WINAPI *unix_call_dispatcher_t)(unixlib_handle_t, unsigned int, void *);
typedef NTSTATUS (WINAPI *nt_query_virtual_memory_t)(HANDLE, const void *, ULONG, void *, SIZE_T, SIZE_T *);

/* MEMORY_INFORMATION_CLASS values Wine adds for builtins. */
#define MemoryWineUnixFuncs 1000

extern IMAGE_DOS_HEADER __ImageBase;

static unixlib_handle_t unixlib_handle;
static unix_call_dispatcher_t dispatcher;

static BOOL init_unix_call(void)
{
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    nt_query_virtual_memory_t query;
    unix_call_dispatcher_t *exported;

    if (!ntdll) return FALSE;
    query = (nt_query_virtual_memory_t)(void *)GetProcAddress(ntdll, "NtQueryVirtualMemory");
    exported = (unix_call_dispatcher_t *)(void *)GetProcAddress(ntdll, "__wine_unix_call_dispatcher");
    if (!query || !exported || !*exported) return FALSE;
    if (query(GetCurrentProcess(), &__ImageBase, MemoryWineUnixFuncs,
              &unixlib_handle, sizeof(unixlib_handle), NULL))
        return FALSE;
    dispatcher = *exported;
    return unixlib_handle != 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(instance);
    /* Loading without a unixlib is not an error the loader should report:
     * rometal_call says so on first use, and d3d9.dll turns that into a
     * Direct3DCreate9 that returns NULL with a message. */
    init_unix_call();
    return TRUE;
}

/* Returns the NTSTATUS of the unix call; STATUS_DLL_NOT_FOUND when there is
 * no unixlib behind this DLL — run outside Wine, or rometal.so missing. */
__declspec(dllexport) NTSTATUS WINAPI rometal_call(unsigned int code, void *args)
{
    if (!dispatcher) return (NTSTATUS)0xC0000135L; /* STATUS_DLL_NOT_FOUND */
    return dispatcher(unixlib_handle, code, args);
}
