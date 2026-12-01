# Building, testing, measuring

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

`make rometal-test` runs [`Renderer/test/ffptest.cpp`](../test/ffptest.cpp),
a client of its own, never the game. It draws untextured and textured RHW
quads, 8888 and 4444 textures with blending, indexed VB/IB geometry, depth,
alpha test, fans, fog, lighting, TFACTOR, ColorFill and StretchRect, a
dynamic buffer under DISCARD and NOOVERWRITE, a texture rewritten between two
draws, a state block, scissor and a rect clear. Then it reads the backbuffer
back and checks 54 pixels, including the first and last columns of a quad,
which is where a half-pixel mistake shows. All 54 pass, from `.rometal` and
from inside the signed app.

## Logging

- `ROMETAL_LOG=0..3` — quiet, warnings (the default), info, debug. Every
  unimplemented entry point the client calls is a warning, once. The log of
  a first run is the list of what to build next.
- `ROMETAL_RENDER_SCALE=1..4` — draw the backbuffer at that many times the
  client's resolution (see [Render scale](settings.md#render-scale)). 1, the default, is off.
- `ROMETAL_AA=fxaa` — FXAA on the 3D scene, before the interface (see
  Anti-aliasing).
- `ROMETAL_SPRITES=mmpx|xbr` — upscale the sprites (see [Sprite upscaling](settings.md#sprite-upscaling));
  needs `ROMETAL_RENDER_SCALE` of 2 or more.
- `ROMETAL_UPSCALER=mmpx|scale2x|xbr` — upscale a frame shown at more pixels
  than it has with that rather than nearest (see [Pixel-art upscaling](settings.md#pixel-art-upscaling)).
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
