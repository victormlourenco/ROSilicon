// Shared plumbing for ROMetal's d3d9.dll: logging, the bridge to rometal.so,
// the command stream, COM reference counting and format tables.
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>
#include <d3d9.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <new>

#include "rometal_protocol.h"

namespace rometal {

// ---- logging -----------------------------------------------------------------

extern int g_logLevel; // 0 quiet, 1 warnings, 2 info, 3 debug

void Log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define RLOG_WARN(...)  ::rometal::Log(1, __VA_ARGS__)
#define RLOG_INFO(...)  ::rometal::Log(2, __VA_ARGS__)
#define RLOG_DEBUG(...) ::rometal::Log(3, __VA_ARGS__)
#define RLOG_WARN_ONCE(...) do { static bool once_; if (!once_) { once_ = true; RLOG_WARN(__VA_ARGS__); } } while (0)

// A D3D9 entry point the client called that ROMetal does not implement. Said
// once per entry point: the log of a first run is the list of what to build.
#define ROMTL_STUB() RLOG_WARN_ONCE("not implemented: %s", __FUNCTION__)

// ---- the bridge -----------------------------------------------------------------

bool BridgeInit(romtl_init_params *out);
NTSTATUS BridgeCall(unsigned code, void *args);

// ---- the command stream ---------------------------------------------------------

inline uint32_t Align4(uint32_t v) { return (v + 3u) & ~3u; }
inline uint32_t GuestAddress(const void *p) { return (uint32_t)(uintptr_t)p; }

class CmdStream {
public:
    bool Init(uint32_t capacity);

    // Reserves a command of type T followed by `extra` payload bytes and
    // fills in its header. The payload starts right after the T. Flushes
    // (without committing) when the stream has no room, so a pointer it
    // returned earlier must not be held across another call.
    template <class T>
    T *Cmd(uint16_t op, uint32_t extra = 0) {
        uint32_t size = Align4((uint32_t)sizeof(T) + extra);
        uint8_t *p = Reserve(size);
        memset(p, 0, sizeof(T));
        romtl_cmd *h = reinterpret_cast<romtl_cmd *>(p);
        h->op = op;
        h->size = size;
        return reinterpret_cast<T *>(p);
    }

    // Hands everything recorded so far to rometal.so, whose own thread
    // executes it; recording carries on in the next buffer meanwhile.
    uint32_t Submit(uint32_t flags);
    bool Empty() const { return m_used == 0; }

private:
    uint8_t *Reserve(uint32_t size);

    // Three buffers in turn: one being recorded, the others queued or being
    // executed. rometal.so returns from a submit once the next one is free.
    static constexpr int kBuffers = 3;
    uint8_t *m_bufs[kBuffers] = {};
    uint32_t m_caps[kBuffers] = {};
    int m_index = 0;
    uint8_t *m_buf = nullptr;
    uint32_t m_cap = 0;
    uint32_t m_used = 0;
};

// ---- ids --------------------------------------------------------------------------

// Texture, buffer and swapchain ids are allocated here and only named to
// rometal.so, which grows its tables to fit, so creating an object never waits
// on a round trip. Freed ids are reused, keeping those tables dense.
class IdAllocator {
public:
    uint32_t Alloc();
    void Free(uint32_t id);
private:
    uint32_t m_next = 1;
    uint32_t *m_free = nullptr;
    uint32_t m_freeCount = 0, m_freeCap = 0;
};

// ---- COM ------------------------------------------------------------------------

// Direct3D 9 objects have two kinds of reference: the client's, which
// AddRef/Release count and which are what the client sees returned, and the
// device's own — a bound texture, the current render target — which must keep
// the object alive without showing up in the client's counts. The object goes
// when both reach zero.
class RefCounted {
public:
    virtual ~RefCounted() {}
    ULONG AddRefPublic() { return (ULONG)InterlockedIncrement(&m_public); }
    ULONG ReleasePublic() {
        LONG r = InterlockedDecrement(&m_public);
        if (r == 0) { OnPublicZero(); MaybeDestroy(); }
        return (ULONG)r;
    }
    void AddRefPrivate() { InterlockedIncrement(&m_private); }
    void ReleasePrivate() {
        if (InterlockedDecrement(&m_private) == 0) MaybeDestroy();
    }
    LONG PublicRefs() const { return m_public; }
protected:
    virtual void OnPublicZero() {}
private:
    void MaybeDestroy() {
        if (m_public == 0 && m_private == 0) delete this;
    }
    volatile LONG m_public = 1;
    volatile LONG m_private = 0;
};

// Holds a private reference: what the device uses for bound objects.
template <class T>
class PrivateRef {
public:
    PrivateRef() {}
    ~PrivateRef() { Reset(nullptr); }
    PrivateRef(const PrivateRef &) = delete;
    PrivateRef &operator=(const PrivateRef &) = delete;
    void Reset(T *p) {
        if (p == m_p) return;
        if (p) p->AddRefPrivate();
        if (m_p) m_p->ReleasePrivate();
        m_p = p;
    }
    T *Get() const { return m_p; }
    T *operator->() const { return m_p; }
    explicit operator bool() const { return m_p != nullptr; }
private:
    T *m_p = nullptr;
};

// ---- formats ------------------------------------------------------------------------

struct FormatInfo {
    uint32_t romtl;      // ROMTL_FMT_*, NONE when unsupported
    uint32_t bpp;        // bytes per pixel, or per 4x4 block for DXT
    bool     block;      // DXT
    bool     depth;
    bool     renderable; // can be a colour render target
};

FormatInfo GetFormatInfo(D3DFORMAT f);

// Bytes per row and number of rows of a w x h image in format f, rows being
// block rows for DXT.
uint32_t FormatPitch(D3DFORMAT f, uint32_t width);
uint32_t FormatRows(D3DFORMAT f, uint32_t height);

// Primitive count to vertex/index count.
uint32_t VertexCount(D3DPRIMITIVETYPE type, UINT primitives);

// ---- matrices -----------------------------------------------------------------------

void MatrixMultiply(D3DMATRIX *out, const D3DMATRIX &a, const D3DMATRIX &b);
void MatrixIdentity(D3DMATRIX *out);
// Inverse transpose of the upper 3x3, as three float4 columns of the result.
void NormalMatrix(float out[12], const D3DMATRIX &m);
bool IsIdentity(const D3DMATRIX &m);

inline float DwordToFloat(DWORD v) { float f; memcpy(&f, &v, 4); return f; }
inline DWORD FloatToDword(float f) { DWORD v; memcpy(&v, &f, 4); return v; }

inline void ColorToFloat4(DWORD c, float out[4]) {
    out[0] = ((c >> 16) & 0xff) / 255.0f;
    out[1] = ((c >> 8) & 0xff) / 255.0f;
    out[2] = (c & 0xff) / 255.0f;
    out[3] = (c >> 24) / 255.0f;
}

inline void ColorValueToFloat4(const D3DCOLORVALUE &c, float out[4]) {
    out[0] = c.r; out[1] = c.g; out[2] = c.b; out[3] = c.a;
}

} // namespace rometal
