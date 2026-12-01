# Picture settings

What the launcher's ROMetal sheet and the `ROMETAL_*` variables change, and how each is done.

## Anti-aliasing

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

## Sprite upscaling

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

## Pixel-art upscaling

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

## xBR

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

## Render scale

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

## Frame rate limit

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
