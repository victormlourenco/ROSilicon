# DirectX 7

The client has two renderers, and its graphics settings pick one
(`RENDERSYSTEM` in its options: 1 is DirectX 7, 2 DirectX 9). ROMetal's
`ddraw.dll` is the DirectX 7 one's: DirectDraw 7 and Direct3D 7, drawing
through the same Direct3D 9 device as `d3d9.dll`, so the DirectX 7 renderer
gets the same command stream, Metal backend, render scale, anti-aliasing,
frame cap and fullscreen handling. A ROMetal run links it into the prefix's
`syswow64` over wineboot's copy of Wine's own and loads it with `ddraw=n,b`;
any other run links Wine's back where it finds ROMetal's.

What it implements is what the client's renderer uses (`Render/DX7` in the
decompilation, with `DeviceOwnerDX7` setting it up):

- `DirectDrawCreateEx`, `DirectDrawEnumerateEx`, and `IDirectDraw7`'s display
  modes, caps, cooperative levels and surfaces. `SetDisplayMode` is
  remembered rather than applied: the fullscreen swapchain the flip chain
  creates changes the mode and fits the window, as for Direct3D 9.
- Surfaces of every kind it makes: the primary (a `Blt` into it presents),
  the windowed backbuffer (`OFFSCREENPLAIN | 3DDEVICE`, the D3D9 device's
  backbuffer) or the fullscreen flip chain's, managed textures in 1555, 4444,
  565 and 8888 with their mip chains reached by `GetAttachedSurface`, the
  render-target texture its render-to-texture draws into, depth buffers
  attached with `AddAttachedSurface`, and system-memory surfaces, which are
  DIB sections so that `GetDC` costs nothing.
- `Blt` and `BltFast` between all of them: GPU copies between GPU surfaces,
  CPU copies (scaled, colour-keyed, converted) for system memory and texture
  levels, colour fills, and colour-keyed blits from system memory into the
  backbuffer drawn as an alpha-tested quad.
- `IDirect3D7` (devices, depth formats, vertex buffers) and
  `IDirect3DDevice7`: its draws become D3D9 UP draws, its render and stage
  states go through under the numbers D3D9 kept, the filtering and
  addressing D3D7 keeps among the stage states become sampler states, and
  the states D3D9 dropped (texture perspective, colour-key enable) are kept
  and ignored. D3D7 keeps the viewport across `SetRenderTarget`, where D3D9
  resets it, so the device keeps the client's and applies it clipped to
  each target.

The renderer locks the backbuffer and unlocks it again on every Present,
without touching it in between unless it is taking a screenshot or shaking
the screen. Reading a render target back means waiting for the GPU, so the
lock reads nothing up front: it hands out the system copy with no access,
and the first touch faults into a vectored exception handler that reads the
frame back and lets the access through. The first write marks it dirty, and
only then does `Unlock` upload. A lock nobody touches costs two
`VirtualProtect` calls. `ROMETAL_DDRAW_EAGER_LOCKS=1` reads back on every
lock instead, should the handler ever be in the way.

Not implemented, each logged once: DirectDraw before version 7, palettes,
overlays, rendering straight into the primary without a backbuffer, locking
the primary or a depth buffer, depth fills, destination colour keys, and
colour-keyed textures (the client keys only 565 textures, which it makes
only on a 16-bit desktop, and a Mac's is 32-bit).

`make rometal-test` also runs [`Renderer/test/dx7test.cpp`](../test/dx7test.cpp),
which sets itself up the way `DeviceOwnerDX7` does and checks 53 things:
the device, depth and format enumeration the client relies on, clears,
draws, the depth test, a mip-mapped 1555 texture filled by `Lock` and its
levels by `Blt`, alpha test, a colour-keyed `BltFast` and a stretched `Blt`
from system memory, capturing and restoring the backbuffer, a write through
the backbuffer lock, GDI on the backbuffer, render-to-texture, Present, and
`DirectDraw` released to zero.
