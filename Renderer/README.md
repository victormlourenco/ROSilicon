# ROMetal

ROMetal is a renderer written for Ragnarok's client alone. It turns the
client's Direct3D 9, and its Direct3D 7 for the client's other renderer,
straight into Metal: no Vulkan, no SPIR-V, no shader compiler at run time.
Each frame is recorded into a command stream and handed to Metal in one call.

This folder is the source. [docs/rometal.md](../docs/rometal.md) is the full
story: why it exists, how a frame goes through it, what it implements, the
settings, and how it measures against DXVK.

## Layout

```
include/rometal_protocol.h   the wire format both sides share, byte for byte
d3d9/                        d3d9.dll: Direct3D 9, recording the command stream
ddraw/                       ddraw.dll: DirectDraw 7 / Direct3D 7, on d3d9/'s device
bridge/rometal.c             rometal.dll: a Wine builtin that forwards to the unix side
unix/rometal_unix.m          rometal.so: executes the stream with Metal
unix/ffp.metal               the fixed-function shaders, compiled at build time
test/ffptest.cpp             the Direct3D 9 pixel test
test/dx7test.cpp             the DirectX 7 pixel test
test/upbench.cpp             the Ragnarok-shaped benchmark
```

Three machines are involved, which is most of what can go wrong:

- **`d3d9.dll` and `ddraw.dll`**: i686 PE, built with mingw-w64. The client
  loads them.
- **`rometal.dll`**: i686 PE, stamped as a Wine builtin so Wine gives it a
  unixlib.
- **`rometal.so`**: x86_64 Mach-O, running under Rosetta on Wine's unix side.

The PE side never calls Metal per draw: it records the frame, and one
`__wine_unix_call` at Present carries it across. Object ids are allocated on
the PE side, so only readbacks and attaching a window wait for an answer.

`ddraw/` holds the DirectDraw/D3D7 objects. `d3d.h` and `d3d9.h` can't share a
translation unit, so they reach the D3D9 device only through `r9bridge.h`;
`r9bridge.cpp` is the one file on the D3D9 side. `ddraw.dll` links its own
copy of `d3d9/`, less its exports.

## Building and testing

```sh
make rometal         # build into .rometal (tools/rometal/build.sh)
make rometal-test    # the D3D9 test, plain and Ex, then the DirectX 7 test
make rometal-bench   # ROMetal against DXVK on the benchmark
```

It needs mingw-w64 (i686), Xcode's clang and its Metal toolchain
(`xcodebuild -downloadComponent MetalToolchain` from Xcode 26). The tests are
clients of their own, never the game. They run under `.wine-runtime` in a
throwaway prefix, read pixels back and exit with the number of failures.
`tools/rometal/run-test.sh --dx7` runs only the DirectX 7 one.

`make` bundles whatever `.rometal` holds into the app, and
`tools/rometal/validate.sh` checks it first: each piece's machine, the DLLs'
exports, and the builtin marker on `rometal.dll`.

## Running it

ROMetal is picked in the launcher's ⌥ menu (**Direct3D 9 Backend**), or with
`RO_D3D9_BACKEND=rometal`. Which of the client's renderers runs, DirectX 9 or
DirectX 7, is the client's own graphics setting. The main switches are
environment variables, set in the launcher's extra-variables field:

- `ROMETAL_LOG=0..3`: quiet, warnings (the default), info, debug. Anything the
  client calls that ROMetal does not implement is a warning, once.
- `ROMETAL_STATS=1`: frame rate, draws, render passes and GPU time, every five
  seconds.
- `ROMETAL_RENDER_SCALE`, `ROMETAL_AA`, `ROMETAL_SPRITES`, `ROMETAL_FRAME_CAP`:
  the picture settings the launcher's ROMetal sheet sets.

docs/rometal.md lists the rest.
