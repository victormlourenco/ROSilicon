# In the client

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
work, with sharp 2× scaling on a Retina screen (see [Fullscreen](design.md#fullscreen)).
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
