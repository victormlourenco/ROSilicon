#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

namespace rometal {

int g_logLevel = 1;

typedef NTSTATUS (WINAPI *rometal_call_t)(unsigned int, void *);
static rometal_call_t g_call;

void Log(int level, const char *fmt, ...)
{
    if (level > g_logLevel) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof(buf)) n = sizeof(buf) - 1;
    if (g_call) {
        romtl_log_params p = { GuestAddress(buf), (uint32_t)n };
        g_call(ROMTL_CALL_LOG, &p);
    } else {
        // No unix side to log through, and a GUI client's stderr goes
        // nowhere: append to C:\\rometal.log as well, so a failure to start
        // is never silent.
        OutputDebugStringA(buf);
        fprintf(stderr, "rometal: %s\n", buf);
        HANDLE f = CreateFileA("C:\\rometal.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD written;
            WriteFile(f, "rometal: ", 9, &written, nullptr);
            WriteFile(f, buf, (DWORD)n, &written, nullptr);
            WriteFile(f, "\r\n", 2, &written, nullptr);
            CloseHandle(f);
        }
    }
}

bool BridgeInit(romtl_init_params *out)
{
    char env[16];
    if (GetEnvironmentVariableA("ROMETAL_LOG", env, sizeof(env))) g_logLevel = atoi(env);

    if (!g_call) {
        HMODULE bridge = LoadLibraryA("rometal.dll");
        if (!bridge) {
            Log(1, "rometal.dll did not load (error %lu): the prefix needs windows\\syswow64\\rometal.dll, which the launcher links on Play",
                GetLastError());
            return false;
        }
        g_call = (rometal_call_t)(void *)GetProcAddress(bridge, "rometal_call");
        if (!g_call) {
            Log(1, "rometal.dll exports no rometal_call");
            return false;
        }
    }
    memset(out, 0, sizeof(*out));
    out->version = ROMTL_PROTOCOL_VERSION;
    NTSTATUS st = g_call(ROMTL_CALL_INIT, out);
    if (st) {
        rometal_call_t c = g_call;
        g_call = nullptr; // log locally: the unix side is not there
        Log(1, "rometal.so is not loaded (status %#lx): rometal.dll was not loaded as a Wine builtin",
            (unsigned long)st);
        g_call = c;
        return false;
    }
    if (out->status != ROMTL_OK) {
        Log(1, "rometal.so refused to start (status %u)", out->status);
        return false;
    }
    return true;
}

NTSTATUS BridgeCall(unsigned code, void *args)
{
    if (!g_call) return (NTSTATUS)0xC0000135L;
    return g_call(code, args);
}

// ---- CmdStream ----------------------------------------------------------------

bool CmdStream::Init(uint32_t capacity)
{
    for (int i = 0; i < kBuffers; ++i) {
        m_bufs[i] = (uint8_t *)VirtualAlloc(nullptr, capacity, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!m_bufs[i]) return false;
        m_caps[i] = capacity;
    }
    m_index = 0;
    m_buf = m_bufs[0];
    m_cap = m_caps[0];
    m_used = 0;
    return true;
}

uint8_t *CmdStream::Reserve(uint32_t size)
{
    if (m_used + size > m_cap) {
        Submit(0);
        if (size > m_cap) {
            // One command bigger than a whole buffer — a large texture level.
            // The buffer about to be written is free (Submit waited for it),
            // so it can be replaced by a bigger one.
            uint32_t cap = m_cap;
            while (cap < size) cap *= 2;
            VirtualFree(m_buf, 0, MEM_RELEASE);
            m_buf = (uint8_t *)VirtualAlloc(nullptr, cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!m_buf) {
                Log(1, "out of memory growing the command stream to %u bytes", cap);
                abort();
            }
            m_cap = cap;
            m_bufs[m_index] = m_buf;
            m_caps[m_index] = m_cap;
            RLOG_INFO("command stream grew to %u bytes", cap);
        }
    }
    uint8_t *p = m_buf + m_used;
    m_used += size;
    return p;
}

uint32_t CmdStream::Submit(uint32_t flags)
{
    if (!m_used && !flags) return ROMTL_OK;
    int next = (m_index + 1) % kBuffers;
    romtl_submit_params p;
    p.data = GuestAddress(m_buf);
    p.size = m_used;
    p.flags = flags;
    p.status = ROMTL_OK;
    p.next = GuestAddress(m_bufs[next]);
    p.pad = 0;
    NTSTATUS st = BridgeCall(ROMTL_CALL_SUBMIT, &p);
    m_index = next;
    m_buf = m_bufs[next];
    m_cap = m_caps[next];
    m_used = 0;
    if (st) {
        RLOG_WARN("submit of %u bytes faulted in rometal.so (status %#lx)", p.size, (unsigned long)st);
        return ROMTL_ERR_STREAM;
    }
    if (p.status != ROMTL_OK) RLOG_WARN_ONCE("submit failed with status %u", p.status);
    return p.status;
}

// ---- IdAllocator ------------------------------------------------------------------

uint32_t IdAllocator::Alloc()
{
    if (m_freeCount) return m_free[--m_freeCount];
    return m_next++;
}

void IdAllocator::Free(uint32_t id)
{
    if (!id) return;
    if (m_freeCount == m_freeCap) {
        m_freeCap = m_freeCap ? m_freeCap * 2 : 256;
        m_free = (uint32_t *)realloc(m_free, m_freeCap * sizeof(uint32_t));
    }
    m_free[m_freeCount++] = id;
}

// ---- formats ----------------------------------------------------------------------

FormatInfo GetFormatInfo(D3DFORMAT f)
{
    switch ((DWORD)f) {
    case D3DFMT_A8R8G8B8: return { ROMTL_FMT_BGRA8, 4, false, false, true };
    case D3DFMT_X8R8G8B8: return { ROMTL_FMT_BGRX8, 4, false, false, true };
    case D3DFMT_R5G6B5:   return { ROMTL_FMT_B5G6R5, 2, false, false, true };
    case D3DFMT_A1R5G5B5: return { ROMTL_FMT_B5G5R5A1, 2, false, false, true };
    case D3DFMT_X1R5G5B5: return { ROMTL_FMT_B5G5R5X1, 2, false, false, true };
    case D3DFMT_A4R4G4B4: return { ROMTL_FMT_B4G4R4A4, 2, false, false, false };
    case D3DFMT_X4R4G4B4: return { ROMTL_FMT_B4G4R4X4, 2, false, false, false };
    case D3DFMT_A8B8G8R8: return { ROMTL_FMT_RGBA8, 4, false, false, false };
    case D3DFMT_X8B8G8R8: return { ROMTL_FMT_RGBX8, 4, false, false, false };
    case D3DFMT_A8:       return { ROMTL_FMT_A8, 1, false, false, false };
    case D3DFMT_L8:       return { ROMTL_FMT_L8, 1, false, false, false };
    case D3DFMT_A8L8:     return { ROMTL_FMT_A8L8, 2, false, false, false };
    case D3DFMT_DXT1:     return { ROMTL_FMT_DXT1, 8, true, false, false };
    case D3DFMT_DXT2:
    case D3DFMT_DXT3:     return { ROMTL_FMT_DXT3, 16, true, false, false };
    case D3DFMT_DXT4:
    case D3DFMT_DXT5:     return { ROMTL_FMT_DXT5, 16, true, false, false };
    case D3DFMT_R32F:     return { ROMTL_FMT_R32F, 4, false, false, false };
    case D3DFMT_D16:
    case D3DFMT_D16_LOCKABLE: return { ROMTL_FMT_D16, 2, false, true, false };
    case D3DFMT_D24S8:
    case D3DFMT_D24X8:
    case D3DFMT_D24FS8:
    case D3DFMT_D24X4S4:
    case D3DFMT_D15S1:    return { ROMTL_FMT_D24S8, 4, false, true, false };
    case D3DFMT_D32:
    case D3DFMT_D32F_LOCKABLE: return { ROMTL_FMT_D32F, 4, false, true, false };
    default:              return { ROMTL_FMT_NONE, 0, false, false, false };
    }
}

uint32_t FormatPitch(D3DFORMAT f, uint32_t width)
{
    FormatInfo fi = GetFormatInfo(f);
    if (!fi.bpp) return width * 4;
    if (fi.block) return ((width + 3) / 4) * fi.bpp;
    return width * fi.bpp;
}

uint32_t FormatRows(D3DFORMAT f, uint32_t height)
{
    return GetFormatInfo(f).block ? (height + 3) / 4 : height;
}

uint32_t VertexCount(D3DPRIMITIVETYPE type, UINT n)
{
    switch (type) {
    case D3DPT_POINTLIST: return n;
    case D3DPT_LINELIST: return n * 2;
    case D3DPT_LINESTRIP: return n + 1;
    case D3DPT_TRIANGLELIST: return n * 3;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN: return n + 2;
    default: return 0;
    }
}

// ---- matrices ---------------------------------------------------------------------

void MatrixMultiply(D3DMATRIX *out, const D3DMATRIX &a, const D3DMATRIX &b)
{
    D3DMATRIX r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    *out = r;
}

void MatrixIdentity(D3DMATRIX *out)
{
    memset(out, 0, sizeof(*out));
    out->_11 = out->_22 = out->_33 = out->_44 = 1.0f;
}

bool IsIdentity(const D3DMATRIX &m)
{
    D3DMATRIX id;
    MatrixIdentity(&id);
    return !memcmp(&m, &id, sizeof(m));
}

void NormalMatrix(float out[12], const D3DMATRIX &m)
{
    // D3D transforms row vectors, n' = n * M, and normals by the inverse
    // transpose: n' = n * X with X = (M^-1)^T. The shader computes
    // n'_k = dot(out[k], n), so out[k][r] = X[r][k] — and X is exactly the
    // cofactor matrix over the determinant.
    float a = m._11, b = m._12, c = m._13;
    float d = m._21, e = m._22, f = m._23;
    float g = m._31, h = m._32, i = m._33;
    float cof[3][3] = {
        { e * i - f * h, -(d * i - f * g), d * h - e * g },
        { -(b * i - c * h), a * i - c * g, -(a * h - b * g) },
        { b * f - c * e, -(a * f - c * d), a * e - b * d },
    };
    float det = a * cof[0][0] + b * cof[0][1] + c * cof[0][2];
    float inv = fabsf(det) > 1e-20f ? 1.0f / det : 0.0f;
    for (int k = 0; k < 3; ++k) {
        out[k * 4 + 0] = cof[0][k] * inv;
        out[k * 4 + 1] = cof[1][k] * inv;
        out[k * 4 + 2] = cof[2][k] * inv;
        out[k * 4 + 3] = 0.0f;
    }
}

} // namespace rometal
