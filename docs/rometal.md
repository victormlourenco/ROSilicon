# ROMetal

[DXVK](dxvk.md) turns the client's Direct3D 9 into Vulkan, and a Vulkan driver
turns that into Metal. ROMetal is a renderer written for this one client: a
Direct3D 9 that implements what Ragnarok uses and nothing else, recording
each frame and handing it to Metal in one call. No Vulkan, no SPIR-V, and no
shader compiler at run time. It carries a DirectDraw 7 / Direct3D 7 on the same
device for the client's other renderer (see [DirectX 7](#directx-7)). Its
source is in [`Renderer/`](../Renderer).
The ⌥ menu's **Direct3D 9 Backend** picker is how it gets tried.

It is experimental. DXVK stays the default. `make all` and `make bundle` build
and validate ROMetal, so a release always carries it. A plain `make` ships it
when `make rometal` has been run, and the picker hides itself in an app built
without it.

A ROMetal run loads no Vulkan driver at all. Wine would otherwise still start
MoltenVK for its own GPU enumeration behind the client's DirectDraw, which is
where the `[mvk-info]` lines in a ROMetal log came from. The launcher removes
every variable that names a driver and sets `VK_LOADER_DRIVERS_DISABLE=*`;
Wine's adapter queries work the same without one, and the client's DirectDraw
is now ROMetal's own.

```sh
RO_D3D9_BACKEND=rometal open ROSilicon.app
```

## Why a renderer of our own

Ragnarok is fixed-function Direct3D 9 drawing thousands of one-quad
`DrawPrimitiveUP` sprites a frame, and every layer between the client and the
GPU runs as translated x86 under Rosetta. DXVK is built for the opposite
case: shaders, big draws, and a state tracker shaped by Vulkan. Most of what
it costs here is per-draw plumbing. [d9mt](https://github.com/neo773/d9mt-v2)
removes Vulkan but keeps DXVK's front end and its shader translation.

ROMetal is built around what this client does:

- **The fixed-function pipeline is one pair of shaders.** Vertex layout,
  texture stage ops, fog, lighting and alpha test reach the GPU as constants,
  not as compiled variants, so a pipeline state depends only on blending and
  target formats. The whole client runs on a handful of PSOs, all from one
  precompiled `metallib` embedded in `rometal.so`. Vertices are fetched in the
  shader (programmable vertex pulling), so switching between the 2D and 3D
  sprite formats costs no pipeline change at all.
- **One unix call a frame.** `d3d9.dll` records every D3D9 call that matters
  into a command stream, inlining UP vertices and resource uploads. At
  `Present` the whole stream crosses to `rometal.so` in a single
  `__wine_unix_call`, which encodes it straight into Metal. Object ids are
  allocated on the PE side, so creating a texture does not wait on a round
  trip; only pixel readbacks and attaching a window do.
- **No Vulkan-shaped state in between.** D3D9 state becomes four small
  constant blocks (transform, fixed function, lights, pixel stages), each sent
  only when it changed, and Metal state is set only when it differs from what
  the open encoder already has.

### Measured

`make rometal-bench` runs [`Renderer/test/upbench.cpp`](../Renderer/test/upbench.cpp),
the Ragnarok-shaped load [DXVK](dxvk.md) is measured with. Per frame it draws
3,000 one-quad UP sprites, 30% of them world-transformed, with a texture change
every four, and presents every tenth frame so the time is work and not vsync.
It runs the same executable under the same Wine on ROMetal and on the DXVK the
app ships, on MoltenVK. On an M4 Max:

| | ms per frame |
|---|---|
| DXVK (`.d9vk`) on MoltenVK | 2.38–2.56 |
| ROMetal | 1.22–1.24 |

ROMetal's statistics (`ROMETAL_STATS=1`) for that run show all 30,000 draws
between presents landing in one render pass, on three pipeline states.

## The pieces

```
Renderer/include/rometal_protocol.h  the wire format, shared by both sides
Renderer/d3d9/                       d3d9.dll — i686 PE, C++, the D3D9 API
Renderer/ddraw/                      ddraw.dll — i686 PE, DirectDraw 7 / D3D7 on that D3D9
Renderer/bridge/rometal.c            rometal.dll — i686 PE, a Wine builtin
Renderer/unix/rometal_unix.m         rometal.so — x86_64 Mach-O, Metal
Renderer/unix/ffp.metal              the shaders, compiled at build time
Renderer/test/ffptest.cpp            the pixel test
Renderer/test/dx7test.cpp            the DirectX 7 pixel test
Renderer/test/upbench.cpp            the benchmark
tools/rometal/                       build, validate, test, bench
```

The app carries `d3d9.dll` and `ddraw.dll` in `Resources/rometal/`, and the
bridge inside the bundled Wine tree:

```
Resources/rometal/d3d9.dll
Resources/rometal/ddraw.dll
Resources/Wine/lib/wine/i386-windows/rometal.dll
Resources/Wine/lib/wine/x86_64-unix/rometal.so
```

`d3d9.dll` is linked into the prefix's `syswow64` like DXVK's, and loaded
native-first with `d3d9=n,b`. It reaches Metal through `rometal.dll`, which
does nothing but forward `rometal_call` to its unixlib. Wine gives a PE DLL a
unixlib only when the DLL is a builtin (`make-builtin.py` stamps the marker
`winebuild --builtin` would) and was found in a Wine library folder. It then
loads `rometal.so` from the `x86_64-unix` folder beside the `i386-windows`
folder it found the DLL in.

The bridge has to be in Wine's own `lib/wine`, which is why `build.sh`
overlays it there before signing, as the d9mt branch does for its bridge. A
`WINEDLLPATH` set by the launcher looked cleaner and worked for every test
client started directly. It did not reach the game: the Steam stub starts the
patcher, the patcher starts `Ragexe.exe`, and something in that chain hands
its child an environment of its own. `LoadLibrary("rometal.dll")` then failed
with error 126 and the client said it found no compatible devices. The real cause
turned out to be different: Wine finds a builtin by name only when the
system folder has a file for it. `wineboot` writes those placeholders for
Wine's own builtins, and a prefix made before the bridge existed has none for
`rometal.dll`. So `GameRunner.prepare()` links
`windows/syswow64/rometal.dll` to the bridge in the bundled tree on every
ROMetal launch, the way it links `d3d9.dll`. Wine sees the builtin marker in
the linked file and loads the real one, unixlib and all. The test scripts
still use `WINEDLLPATH` against an unmodified `.wine-runtime`.

Under Wine's new WoW64 a 32-bit PE's memory is directly addressable from the
64-bit unix side. Every parameter block in the protocol is made of
fixed-width fields with guest addresses carried as `uint32_t`, so 32-bit
callers need no thunks: the same functions fill both of `rometal.so`'s
unix-call tables. The protocol header asserts its layout on both compilers.

The window comes from the runtime's Mac driver: `macdrv_functions`, the table
WineAndAqua's Wine exports for DXMT, hands out a `CAMetalLayer` for an
`HWND`. Present draws the backbuffer into the layer's drawable, so a
backbuffer that is not the window's size is scaled, not cropped. At a
whole-number scale (fullscreen, and a window the client sized to its
backbuffer) the drawable is the screen's own pixel size and Present's
nearest copy does the upscale, so the client's pixels stay sharp. It is not
left to the layer's filter: once the window covers the screen, macOS may
hand the drawable straight to the display, whose scaler smooths it. Any
other scale (a window dragged to an odd size, an external display at a
"looks like" resolution) also gets a drawable at the screen's pixel size,
drawn with a sharp-bilinear shader: each client pixel stays a flat block
and only the screen pixel straddling a seam blends, so pixels neither blur
the way plain bilinear blurs them nor come out uneven the way nearest
would make them. `ROMETAL_SHARP=0` brings back plain bilinear for
comparison.

### Anti-aliasing

`ROMETAL_AA=fxaa` (⌥ "ROMetal Anti-Aliasing") runs FXAA on the 3D scene and
not on the interface, which FXAA would blur. The client draws its world —
ground, models, characters, effects — with the depth test on, and its
interface over it with the depth test off. The whole frame is in the stream
before it runs, so `find_aa_point` scans ahead to the frame's Present and
finds the last depth-tested draw into the backbuffer it presents. Once that
draw has run, `apply_scene_aa` puts the backbuffer through FXAA into fresh
storage (renamed, as render-target versions are, so draws already encoded
keep the old), and the interface is drawn onto that. 0.53 ms of GPU for a
3024x1964 backbuffer on an M4 Max, on worst-case noise.

The shader follows FXAA 3.11's quality path (contrast test, edge direction,
a search along the edge to its ends, an offset across it by the position in
the span, a sub-pixel blend at half strength). Axis-aligned edges come
through unchanged.

MSAA was the alternative and is not practical here: the client breaks the
backbuffer's pass about a hundred times a frame for its character target,
and every break would store and reload every sample. Render scale 3x or 4x
is supersampling, for more than FXAA gives.

A frame the client submits in more than one stream is only scanned from its
last one, and gets no AA if the world ended in an earlier one;
`ROMETAL_STATS` reports the share of frames AA applied to.

### Sprite upscaling

The frame filters below find the interface's edges and not the sprites':
the client draws each character's sprites into a render target of its own
(the 1024x1024 one) and that onto the frame, scaled with the camera's zoom
and filtered, so in the frame a sprite pixel is a soft blob a little over a
screen pixel wide. `ROMETAL_SPRITES=mmpx|xbr` (⌥ "ROMetal Sprite
Upscaling") works on the sprites instead:

- Every 2D texture drawn into a render target that is not the backbuffer or
  its size is drawn from a copy upscaled 2x with MMPX or xBR (alpha
  included: a sprite's outline is where alpha changes). The copy is made on
  the upload command buffer, ahead of the frame, the first time the texture
  is drawn that way after it last changed, into new storage each time, since
  draws already encoded may hold the old one. Contents the frame's own
  command buffer wrote on the GPU are drawn from the original that once.
- Those render targets and their depth buffers are drawn at render_scale,
  so the detail survives to the screen. At a render scale of 1 there is
  nowhere for it to go, so sprite upscaling is off there (the launcher greys
  it out). That is the cost to watch: the client uses the character target
  about a hundred times a frame, and each use now has four times the pixels.

Text and the interface, drawn straight onto the backbuffer, are never
touched. Test 22 in the pixel test draws a texture magnified into a render
target and that onto the backbuffer, the client's pattern.

### Pixel-art upscaling

At 1x on a Retina screen, nearest turns every diagonal and curve of the
client's sprites into a staircase of 2x2 blocks. `ROMETAL_UPSCALER` (an
extra variable; the launcher no longer offers it, since sprite upscaling is
what reaches the sprites) picks one of three instead. Each runs
as two passes: an analysis of every backbuffer pixel once, into a 16-bit
texture the swapchain keeps, then the present at the screen's resolution.
All apply to the whole frame — at 1x the interface is in the same pixels as
the sprites — and only when the screen has more pixels than the backbuffer.

- `mmpx`: MMPX (McGuire and Gagiu, JCGT 2021). Each pixel becomes four
  sub-pixels, each its own colour or an edge neighbour's: nothing blended,
  so the palette and hard edges stay. Rules keep outlines, thin lines and
  text intact and carry 2:1 edges on. 0.27 ms of GPU for a Retina frame on
  an M4 Max.
- `scale2x`: Scale2x/EPX, the same sub-pixel idea with only the basic corner
  rule; it clips the corners of boxes by a sub-pixel. 0.08 ms.
- `xbr`: below. Smooth rather than stepped.

Colours count as equal to within about two levels per channel, which is exact
for pixel art and forgiving of 16-bit textures' rounding.

### xBR

At 1x on a Retina screen, nearest turns every diagonal and curve of the
client's sprites into a staircase of 2x2 blocks. `ROMETAL_UPSCALER=xbr` (the
an extra variable) upscales instead with xBR: Hyllian's
level-2 rules, which read each pixel's 5x5 neighbourhood and cut the corners
an edge runs past, at 45 degrees or 1:2, filling the cut from across the
edge. The "corner C" restrictions keep square corners (every window of the
interface) square and 1-pixel strokes and dots whole; flat areas and
gradients come out as nearest would have them. How much of a screen pixel a
cut covers is computed rather than sampled, so it works at any ratio, with
the cut's edge antialiased over one screen pixel.

It runs as two passes: `xbr_analyze_fs` decides each backbuffer pixel's four
corners once, into a 16-bit texture the swapchain keeps, and
`present_xbr_fs` draws them at the screen's resolution, returning at once
for the pixels with no cut. A Retina frame (1512x982 to 3024x1964) takes
0.37 ms of GPU on an M4 Max on worst-case noise, against 0.18 for nearest;
in one pass it took 1.6. It applies to the whole frame — at 1x the
interface is in the same pixels as the sprites — and only when the screen
has more pixels than the backbuffer, so it does nothing at a render scale
that already matches the screen.

### Render scale

`ROMETAL_RENDER_SCALE=2` (or 3, or 4) draws the backbuffer, and every render
target and depth buffer the backbuffer's size, at that many times the
client's resolution: at 2x on a Retina screen, one drawn pixel per screen
pixel instead of a 2x2 block. The launcher's ⌥ menu sets it ("ROMetal Render
Scale", shown once ROMetal is the backend); sprite upscaling needs 2x or more,
and one written among the extra variables wins over the menu. 3x and 4x draw more than a Retina screen
shows, and Present averages each screen pixel's block down (an area filter,
exact at whole ratios), so edges come out smoother: supersampling. A scale
that would make a surface wider or taller than 16384 drops until it fits. The
client never sees it. `d3d9.dll` marks those surfaces (`ROMTL_TEX_DISPLAY_SCALED`)
and everything on the wire stays in the client's pixels; `rometal.so` scales
where pixels meet Metal: viewports, scissor rects, pass sizes, copies.
Uploads into a scaled surface are drawn up into it, and readbacks
(`GetRenderTargetData`, `GetFrontBufferData`, a locked backbuffer) are
averaged back down. Other render targets — the 1024x1024 one each character
is drawn into — stay at 1x.

What gets sharper is what the GPU rasterises and filters: terrain and model
edges, textures sampled across the world, effects. The client's 2D art is
1x textures either way. Two things keep it from getting worse:

- A pre-transformed vertex on an integer is not given the half-pixel shift
  that maps D3D9's pixel centres onto Metal's. At 1x the shift is harmless
  there; at 2x it would move the edge into the middle of a client pixel.
- A pre-transformed draw sampling one texel per client pixel snaps to texel
  centres (sharp bilinear), so a linear filter does not soften text and icons
  that were crisp at 1x. `ROMETAL_SHARP_TEXELS=0` turns that off.

A render target the client draws with a depth buffer stored at a larger
scale is promoted to that scale for good, contents carried over, so the two
line up. The client does this: it draws render targets smaller than the
backbuffer (997x626, 220x238) with the backbuffer's own depth buffer, which
D3D9 allows, and without the promotion those draws went without depth at
any render scale above 1 (pixel test 23).

On the client-shaped benchmark (M4 Max): 0.98 ms/frame at 1x, 1.5 at 2x,
4.3 at 3x and 4.8 at 4x.

### Fullscreen

Fullscreen starts the way DXVK's does: the display switches to the
backbuffer's mode and the window becomes a borderless one at the monitor's
corner, sized to the backbuffer. Three things about Wine's Mac driver and
Ragexe make the rest of it different:

- **The mode switch lands late.** Wine switches the display only once the
  app is active, and macOS keeps a window that does not cover the screen
  below the menu bar. So until the switch lands the window is pushed down
  (to y=33 on a notched MacBook), cropping the bottom. `Present` checks the
  window a few times a second and puts it back whenever it is not the
  backbuffer at the monitor's corner, and again shortly after it comes to
  the front. Wine hands a frame to Cocoa only when the Windows rect
  changes, so putting it back moves the window a pixel down and back.
- **Ragexe replaces the window procedure.** DXVK's hook for activation does
  not see every message, so `Present` keeps the watch above rather than
  relying on it.
- **Ragexe minimizes itself on Cmd-Tab, and exits if ROMetal does it too.**
  On deactivation ROMetal does nothing (Wine gives the desktop its mode
  back itself). On activation it restores the minimized window, since macOS
  only un-minimizes on a Dock click, unless focus has gone elsewhere again
  by the time the restore runs.

`ROMETAL_LOG=2` logs each refit, activation, restore and scaling decision.

### The encoding thread

Executing a stream into Metal costs about as much CPU as the client's own
recording of it, and under Rosetta both are slow. So `rometal.so` executes
streams on a thread of its own (`rometal-encoder`). A submit queues the
stream and returns, and the client records the next frame meanwhile.
`d3d9.dll` writes into three stream buffers in turn, and a submit returns as
soon as the next one is free. Calls that need an answer (readbacks,
attaching and detaching windows, shutdown) first wait for the thread to
finish everything, then run on the client's thread as before. Only one
thread ever touches the Metal state, and Wine's Mac driver is only ever
called from the client's.

On the benchmark, presenting every tenth frame so the time is CPU, it takes
a frame from 1.27 ms to 0.73. `ROMETAL_SYNC=1` executes on the client's
thread again, for comparison. `ROMETAL_STATS` shows how long the client's
thread waited in `rometal.so` and how long encoding took.

### Frame rate limit

The client draws a frame on every pass of its main loop (`Update`, then
`Sleep(1)`), but its world moves only on a tick of 1000/60 ms, truncated to
16 ms, so about 62.5 Hz. On a 120 Hz display about half its frames show
nothing new but camera movement. `ROMETAL_FRAME_CAP=N` (the launcher's
**Frame Rate Limit** in ROMetal Settings: off, 30, 60, 90 or 120) lets the
client draw at most N frames a second. It is off by default, which leaves
pacing to the display, as before.

`Present` marks its submit `ROMTL_SUBMIT_FRAME`. Once that stream is queued,
`rometal.so` holds the client's thread until the next frame is due, on a
clock of deadlines one interval apart (`mach_wait_until`), so the rate
doesn't drift with frame times. A client more than a frame late starts the
clock over rather than rushing to catch up. The encoding thread and the GPU
carry on with the queued frame meanwhile. `ROMETAL_STATS` reports how much of
the client's wait was the cap. The benchmark, presenting every tenth frame,
presents exactly 60 and 30 times a second with caps of 60 and 30.

### What happens to a frame

1. D3D9 calls change state on the PE side. Nothing crosses yet.
2. A draw translates whatever changed into stream commands, then records the
   draw. A UP draw inlines its vertices.
3. A `LockRect`/`Unlock` records the changed rectangle, copied into the
   stream. A buffer lock widens a dirty range that is uploaded before the next
   draw that reads it, carrying D3D9's DISCARD and NOOVERWRITE meanings along.
4. `Present` hands the stream to `rometal.so`, whose encoding thread executes it in order. An
   upload into a texture nothing is reading writes straight into shared
   memory. One the GPU may still be reading is renamed instead: it gets new
   storage from a pool, the draws already recorded keep the old storage, and
   the new storage is either written from the CPU (a whole-level rewrite)
   or, for a partial update, filled with a copy of the old contents plus the
   change. That copy runs in a small command buffer committed ahead of the
   frame's, so the frame's render pass is never broken. Buffers are renamed
   the same way. The frame is committed, and frames in flight are capped at
   three.

   Doing those uploads inside the frame, as the first version did, ended
   the render pass for each one. `ROMETAL_NO_RENAME=1` brings that path back,
   for comparison. Render targets, and textures the frame itself wrote on
   the GPU (mip generation), still take it. The client turned out to update
   only about five textures a frame, though. Its 130–270 passes a frame came
   from somewhere else: see the depth buffer, below.

   The client unbinds the depth buffer for its 2D sprites and UI and binds
   it back for 3D, many times a frame. Taken literally, each switch changes
   the pass's attachments and so starts a new pass. ROMetal keeps the depth
   buffer attached instead, and turns "no depth buffer" into depth-stencil
   state (no test, no write, no stencil, clears skip it), which is all D3D9
   can observe. `ROMETAL_STATS` reports why passes ended, per frame, so the
   next thing that breaks them shows by name.

   What it named was a render target. The client draws each character into
   one 1024×1024 target with its own depth buffer, about a hundred times a
   frame: every use starts with a full clear, draws about four sprites, and
   goes back to the backbuffer. That is two passes per use. ROMetal can move
   each use ahead of the frame into a fresh copy of the target, leaving the
   backbuffer's pass open throughout (`ROMETAL_RT_VERSIONS=1`), which brings
   a client-shaped benchmark from 201 passes a frame to 3. It is off by
   default because measuring it showed no gain: on an M4 Max the GPU time
   stayed at 3.7–3.9 ms either way. Each use costs about 13 µs of fixed
   overhead however it is encoded, the extra passes themselves are cheap,
   and limiting them to the area drawn changes nothing. Meanwhile the copies
   cost memory, a 4 MB texture per use kept until the frame completes.
   `ROMETAL_STATS` reports GPU time per frame, which is the number to watch
   on another Mac before turning it on.

## DirectX 7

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

`make rometal-test` also runs [`Renderer/test/dx7test.cpp`](../Renderer/test/dx7test.cpp),
which sets itself up the way `DeviceOwnerDX7` does and checks 53 things:
the device, depth and format enumeration the client relies on, clears,
draws, the depth test, a mip-mapped 1555 texture filled by `Lock` and its
levels by `Blt`, alpha test, a colour-keyed `BltFast` and a stretched `Blt`
from system memory, capturing and restoring the backbuffer, a write through
the backbuffer lock, GDI on the backbuffer, render-to-texture, Present, and
`DirectDraw` released to zero.

## What it implements, and what it does not

Implemented: `IDirect3D9` and `IDirect3D9Ex` with display modes, format checks
and caps, and `IDirect3DDevice9`/`IDirect3DDevice9Ex` with the full render-state, texture-stage and sampler
model. It covers 2D and cube textures (cube maps are created but not sampled),
surfaces, render targets, depth/stencil, vertex and index buffers (including
system-memory ones), FVFs and single-stream vertex declarations, state blocks
(capture, apply, and `BeginStateBlock` recording, which D3DX's sprite and font
helpers rely on), `GetDC` on surfaces, `StretchRect`, `ColorFill`,
`UpdateSurface`/`UpdateTexture`, `GetRenderTargetData`, event queries,
`Reset`, additional swapchains and private data.

The fixed-function pipeline: XYZ/XYZRHW/XYZW positions, D3D9's half-pixel
convention, eight texture stages with every texture op except bump mapping and
PREMODULATE, TEMP and per-stage constants, texture-coordinate generation and
texture transforms (projected too), D3D lighting (directional, point and spot,
material sources), vertex, table and specular-alpha fog, alpha test at
D3D9's 8-bit precision, specular add, blending with separate alpha, colour
write masks, depth and two-sided stencil, depth bias, scissor, wireframe and
point size. A stage that reads a texture that is not bound passes the current
colour through, as Windows drivers do.

Texture formats: A8R8G8B8, X8R8G8B8, R5G6B5, A1R5G5B5, X1R5G5B5, A4R4G4B4,
X4R4G4B4, A8B8G8R8, X8B8G8R8, A8, L8, A8L8, DXT1–5 and R32F. The 16-bit formats
are widened to BGRA8 on upload, so their channels cannot come out rotated the
way d9mt's 4444 did.

Not implemented, each logged once when the client reaches it:

- **Shaders.** The caps report vertex and pixel shader version 0.0, so a client
  that checks keeps to its fixed-function path. A draw with a shader set is
  skipped.
- Multisampling, volume textures, cube-map sampling, vertex blending, user
  clip planes, point sprites, instancing, more than one vertex stream,
  occlusion queries, `ProcessVertices` and patches.
- The gamma ramp is kept but not applied. Hardware cursors are accepted and
  not drawn. Sampler LOD bias is ignored, since Metal samplers have none.
  Border colours are rounded to the three Metal supports.

## Building, testing, measuring

```sh
make rometal         # -> .rometal, a couple of seconds
make rometal-test    # the pixel test, under .wine-runtime
make rometal-bench   # ROMetal against DXVK on the Ragnarok-shaped load
make                 # the app, with ROMetal in it
make bundle          # validates .rometal with the rest, then the .app and .dmg
```

It needs mingw-w64 (i686), Xcode's clang and its Metal toolchain
(`xcodebuild -downloadComponent MetalToolchain` from Xcode 26). Nothing is
cloned. `tools/rometal/validate.sh` checks what nobody would notice at the
right moment: the machine of each piece, `d3d9.dll`'s exports, the builtin
marker on `rometal.dll` (without it Wine never looks for `rometal.so`), and
the unix-call tables in `rometal.so`.

`run-bench.sh` accepts the benchmark's own arguments. With `uploads` as the
third, the benchmark also rewrites a 16×16 corner of a texture every 16
sprites, about 190 uploads a frame like the client. Its stats then show one
render pass instead of 188 per frame, and 3.76 ms a frame instead of 4.43.

`make rometal-test` runs [`Renderer/test/ffptest.cpp`](../Renderer/test/ffptest.cpp),
a client of its own, never the game. It draws untextured and textured RHW
quads, 8888 and 4444 textures with blending, indexed VB/IB geometry, depth,
alpha test, fans, fog, lighting, TFACTOR, ColorFill and StretchRect, a
dynamic buffer under DISCARD and NOOVERWRITE, a texture rewritten between two
draws, a state block, scissor and a rect clear. Then it reads the backbuffer
back and checks 54 pixels, including the first and last columns of a quad,
which is where a half-pixel mistake shows. All 54 pass, from `.rometal` and
from inside the signed app.

### Logging

- `ROMETAL_LOG=0..3` — quiet, warnings (the default), info, debug. Every
  unimplemented entry point the client calls is a warning, once. The log of
  a first run is the list of what to build next.
- `ROMETAL_RENDER_SCALE=1..4` — draw the backbuffer at that many times the
  client's resolution (see Render scale). 1, the default, is off.
- `ROMETAL_AA=fxaa` — FXAA on the 3D scene, before the interface (see
  Anti-aliasing).
- `ROMETAL_SPRITES=mmpx|xbr` — upscale the sprites (see Sprite upscaling);
  needs `ROMETAL_RENDER_SCALE` of 2 or more.
- `ROMETAL_UPSCALER=mmpx|scale2x|xbr` — upscale a frame shown at more pixels
  than it has with that rather than nearest (see Pixel-art upscaling).
- `ROMETAL_SHARP_TEXELS=0` — at a render scale, let the client's 2D art be
  filtered as it asks.
- `ROMETAL_SHARP=0` — scale a backbuffer up by a fractional amount with plain
  bilinear, as before, instead of sharp bilinear.
- `ROMETAL_STATS=1` — every five seconds: frame rate, and per frame the draws,
  render passes, bytes uploaded, UP data, submits, how texture uploads were
  done (direct, renamed whole, renamed and copied, in-pass, new storage
  allocated), pipeline states and upload ring size. A second line counts why
  render passes ended: frame end, blit, target change, clear, copy/fill. Then
  the GPU time per frame, the most frequent target switches, and for each
  busy target its passes, draws per pass, how passes start and the area
  drawn.

Both go to Wine's stderr, so the launcher's log has them. Until the bridge is
up there is no unix side to log through, and a GUI client's own stderr goes
nowhere, so anything logged before then (a `rometal.dll` that did not load,
say) is also appended to `C:\rometal.log` in the prefix.

Ragexe enters through `Direct3DCreate9Ex`, not `Direct3DCreate9`, and does
not fall back when it fails: it reports that there are no compatible devices.
`make rometal-test` runs the pixel test through both. The extra-variables
field behind ⌥ is the place to set them.

## In the client

ROMetal runs the client. It was played on an M4 Max with a 120 Hz display,
through login, towns and crowds. Rendering is correct, auras and transparency
included. With `ROMETAL_LOG=2` the client reaches no entry point ROMetal
leaves unimplemented, and it never creates a shader.

The first runs in the client found what the pixel test had not:

- Ragexe enters through `Direct3DCreate9Ex` and gives up ("no compatible
  devices") if it fails, so D3D9Ex had to be real.
- Wine finds the `rometal.dll` builtin by name only when the prefix's
  `syswow64` has a file for it, hence the link the launcher makes on every
  ROMetal launch.
- Destination alpha has to read as one on the X8R8G8B8 backbuffer, or the
  auras that blend against it come out wrong. An invalid blend factor (the
  client sets 0) is ZERO.

Fullscreen, at the Mac's below-the-notch mode, and Cmd-Tab away and back
work, with sharp 2× scaling on a Retina screen (see Fullscreen above).
Several clients run side by side, each on its own ROMetal.

How it runs there:

- Crowded scenes hold 117–118 fps with the encoding thread, where they ran at
  99–110 fps with encoding on the client's thread.
- GPU time is about 6.5 ms a frame in crowds. Most of it is the client
  drawing every character into a 1024×1024 render target and that onto the
  backbuffer, about 30–40 µs per character.
- Map loads still dip to around 55 fps. That is the client loading on the
  CPU, not rendering.

## What is in the way

- **Untested in the client:** any Mac but an M4 Max. Fullscreen, Cmd-Tab
  and several clients at once have been played on. On a smaller Apple GPU
  the per-character render-target cost above is the likely limit, and
  `ROMETAL_RT_VERSIONS=1` is the first thing to try there.
- The constant blocks are re-sent whole when they change. The 880-byte
  fixed-function block changes on every switch between 2D and 3D sprites.
  Caching blocks on the unix side and naming them by index would cut that.
