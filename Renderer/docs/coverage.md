# What it implements, and what it does not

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
