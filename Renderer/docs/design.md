# How ROMetal works

Why it exists, what it is made of, and what happens to a frame on its way to Metal.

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

## Measured

`make rometal-bench` runs [`Renderer/test/upbench.cpp`](../test/upbench.cpp),
the Ragnarok-shaped load [DXVK](../../docs/dxvk.md) is measured with. Per frame it draws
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

## Fullscreen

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

## The encoding thread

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

## What happens to a frame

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
