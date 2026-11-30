/*
 * ROMetal wire protocol: what the PE d3d9.dll hands the Metal unixlib.
 *
 * Shared, byte for byte, by an i686 PE compiled with mingw and an x86_64
 * Mach-O compiled with clang, which is why it holds nothing whose size or
 * alignment differs between them: no pointers (a guest address travels as a
 * uint32_t, which is all a 32-bit PE has), no long, no enums in structs, and
 * every 64-bit field on an 8-byte boundary. The static asserts at the bottom
 * fail the build on either side the moment that stops being true.
 *
 * The d3d9.dll does not call into Metal per D3D9 call. It records commands
 * into a stream — self-contained, with uploads and UP vertex data inlined —
 * and hands the whole stream over in one unix call, normally once per frame.
 * Object ids are allocated on the PE side, so creating a texture needs no
 * round trip either; only reading pixels back and attaching a window wait.
 */
#ifndef ROMETAL_PROTOCOL_H
#define ROMETAL_PROTOCOL_H

#include <stdint.h>

#define ROMTL_PROTOCOL_VERSION 3u

/* ---- unix calls -------------------------------------------------------- */

enum {
    ROMTL_CALL_INIT = 0,
    ROMTL_CALL_SHUTDOWN,
    ROMTL_CALL_ATTACH_WINDOW,
    ROMTL_CALL_SUBMIT,
    ROMTL_CALL_READBACK,
    ROMTL_CALL_LOG,
    ROMTL_CALL_DETACH_WINDOW,
    ROMTL_CALL_COUNT
};

#define ROMTL_OK            0u
#define ROMTL_ERR_VERSION   1u
#define ROMTL_ERR_NO_DEVICE 2u
#define ROMTL_ERR_NO_WINDOW 3u
#define ROMTL_ERR_BAD_ID    4u
#define ROMTL_ERR_STREAM    5u

typedef struct romtl_init_params {
    uint64_t recommended_working_set; /* out: bytes */
    uint32_t version;                 /* in: ROMTL_PROTOCOL_VERSION */
    uint32_t status;                  /* out */
    uint32_t max_texture_size;        /* out */
    uint32_t log_level;               /* out: what ROMETAL_LOG asked for */
    char     device_name[128];        /* out: NUL-terminated */
} romtl_init_params;

typedef struct romtl_attach_window_params {
    uint32_t swapchain_id; /* in: allocated by the PE side */
    uint32_t hwnd;         /* in */
    uint32_t status;       /* out */
    uint32_t pad;
} romtl_attach_window_params;

#define ROMTL_SUBMIT_COMMIT 0x1u /* end the Metal command buffer after this stream */
#define ROMTL_SUBMIT_WAIT   0x2u /* and wait for the GPU to finish it */
#define ROMTL_SUBMIT_DRAIN  0x4u /* return only once every stream submitted so far has been executed */
#define ROMTL_SUBMIT_FRAME  0x8u /* the stream ends a frame (Present): the frame cap paces these */

/*
 * Streams are executed by a thread of rometal.so's own: a submit queues the
 * stream and returns, and the client records the next frame meanwhile. The
 * stream's memory therefore stays rometal.so's until it has been executed;
 * `next` names the buffer d3d9.dll will write into next, and the call
 * returns once that one is free.
 */
typedef struct romtl_submit_params {
    uint32_t data;   /* in: guest address of the first command */
    uint32_t size;   /* in: bytes */
    uint32_t flags;  /* in: ROMTL_SUBMIT_* */
    uint32_t status; /* out */
    uint32_t next;   /* in: guest address of the buffer to be written next, 0 for none */
    uint32_t pad;
} romtl_submit_params;

typedef struct romtl_detach_window_params {
    uint32_t swapchain_id;
    uint32_t pad;
} romtl_detach_window_params;

/*
 * Copies a rectangle of a texture into guest memory, in the texture's storage
 * layout (see romtl_storage_bytes_per_pixel on the unix side: every colour
 * render target is stored BGRA8). Everything submitted before it is executed
 * first, so it sees every draw that came before.
 */
typedef struct romtl_readback_params {
    uint32_t texture_id;
    uint32_t face;
    uint32_t level;
    uint32_t x, y, width, height;
    uint32_t dst;       /* guest address */
    uint32_t dst_pitch; /* bytes per row */
    uint32_t status;    /* out */
} romtl_readback_params;

typedef struct romtl_log_params {
    uint32_t text; /* guest address of a NUL-terminated string */
    uint32_t length;
} romtl_log_params;

/* ---- formats ------------------------------------------------------------ */

/* What a texture holds, as the PE side writes it. The unix side decides the
 * Metal storage: 16-bit colour formats are widened to BGRA8 on upload, and
 * the X variants read alpha as one. */
enum {
    ROMTL_FMT_NONE = 0,
    ROMTL_FMT_BGRA8,     /* D3DFMT_A8R8G8B8 */
    ROMTL_FMT_BGRX8,     /* D3DFMT_X8R8G8B8 */
    ROMTL_FMT_B5G6R5,    /* D3DFMT_R5G6B5 */
    ROMTL_FMT_B5G5R5A1,  /* D3DFMT_A1R5G5B5 */
    ROMTL_FMT_B5G5R5X1,  /* D3DFMT_X1R5G5B5 */
    ROMTL_FMT_B4G4R4A4,  /* D3DFMT_A4R4G4B4 */
    ROMTL_FMT_B4G4R4X4,  /* D3DFMT_X4R4G4B4 */
    ROMTL_FMT_RGBA8,     /* D3DFMT_A8B8G8R8 */
    ROMTL_FMT_RGBX8,     /* D3DFMT_X8B8G8R8 */
    ROMTL_FMT_A8,        /* D3DFMT_A8 */
    ROMTL_FMT_L8,        /* D3DFMT_L8 */
    ROMTL_FMT_A8L8,      /* D3DFMT_A8L8 */
    ROMTL_FMT_DXT1,
    ROMTL_FMT_DXT3,      /* and DXT2 */
    ROMTL_FMT_DXT5,      /* and DXT4 */
    ROMTL_FMT_R32F,
    ROMTL_FMT_D16,
    ROMTL_FMT_D24S8,     /* also D24X8, D24FS8, D24X4S4, D15S1 */
    ROMTL_FMT_D32F,      /* also D32, D32F_LOCKABLE */
    ROMTL_FMT_COUNT
};

/* ---- the command stream ------------------------------------------------- */

/*
 * Every command starts with this header; `size` covers header and payload and
 * is a multiple of 4, so the next command starts at (uint8_t *)cmd + size.
 */
typedef struct romtl_cmd {
    uint16_t op;
    uint16_t pad;
    uint32_t size;
} romtl_cmd;

enum {
    ROMTL_OP_NOP = 0,
    ROMTL_OP_CREATE_TEXTURE,
    ROMTL_OP_DESTROY_TEXTURE,
    ROMTL_OP_UPLOAD_TEXTURE,
    ROMTL_OP_GENERATE_MIPS,
    ROMTL_OP_CREATE_BUFFER,
    ROMTL_OP_DESTROY_BUFFER,
    ROMTL_OP_UPLOAD_BUFFER,
    ROMTL_OP_SET_TARGETS,
    ROMTL_OP_CLEAR,
    ROMTL_OP_SET_VIEWPORT,
    ROMTL_OP_SET_SCISSOR,
    ROMTL_OP_SET_BLEND,
    ROMTL_OP_SET_DEPTH_STENCIL,
    ROMTL_OP_SET_RASTER,
    ROMTL_OP_SET_TEXTURE,
    ROMTL_OP_SET_SAMPLER,
    ROMTL_OP_SET_VS_TRANSFORM,
    ROMTL_OP_SET_VS_FIXED,
    ROMTL_OP_SET_VS_LIGHTS,
    ROMTL_OP_SET_PS_CONSTANTS,
    ROMTL_OP_SET_VERTEX_BUFFER,
    ROMTL_OP_SET_INDEX_BUFFER,
    ROMTL_OP_DRAW,
    ROMTL_OP_DRAW_INDEXED,
    ROMTL_OP_DRAW_UP,
    ROMTL_OP_DRAW_INDEXED_UP,
    ROMTL_OP_STRETCH_RECT,
    ROMTL_OP_COLOR_FILL,
    ROMTL_OP_PRESENT,
    ROMTL_OP_DETACH_WINDOW,
    ROMTL_OP_COUNT
};

#define ROMTL_TEX_RENDER_TARGET 0x1u
#define ROMTL_TEX_DEPTH_STENCIL 0x2u
#define ROMTL_TEX_CUBE          0x4u
/* A render target or depth buffer the backbuffer's size (the backbuffer
 * among them). With ROMETAL_RENDER_SCALE the unix side stores these at that
 * many times their size and draws into them at it; every coordinate on the
 * wire stays in the client's pixels. */
#define ROMTL_TEX_DISPLAY_SCALED 0x8u

typedef struct romtl_cmd_create_texture {
    romtl_cmd hdr;
    uint32_t id;
    uint32_t format; /* ROMTL_FMT_* */
    uint32_t width, height, levels;
    uint32_t flags;  /* ROMTL_TEX_* */
} romtl_cmd_create_texture;

typedef struct romtl_cmd_id {
    romtl_cmd hdr;
    uint32_t id;
} romtl_cmd_id; /* DESTROY_TEXTURE, GENERATE_MIPS, DESTROY_BUFFER, DETACH_WINDOW */

/* Followed by `rows` rows of `pitch` bytes: pixel rows, or block rows for the
 * DXT formats, in the texture's ROMTL_FMT layout. */
typedef struct romtl_cmd_upload_texture {
    romtl_cmd hdr;
    uint32_t id;
    uint32_t face, level;
    uint32_t x, y, width, height;
    uint32_t pitch, rows;
} romtl_cmd_upload_texture;

typedef struct romtl_cmd_create_buffer {
    romtl_cmd hdr;
    uint32_t id;
    uint32_t size;
} romtl_cmd_create_buffer;

#define ROMTL_UPLOAD_DISCARD     0x1u /* nothing else in the buffer needs keeping */
#define ROMTL_UPLOAD_NOOVERWRITE 0x2u /* the GPU is not reading the bytes written */

/* Followed by `size` bytes (padded to 4). */
typedef struct romtl_cmd_upload_buffer {
    romtl_cmd hdr;
    uint32_t id;
    uint32_t offset, size;
    uint32_t flags;
} romtl_cmd_upload_buffer;

/* 0 is "none" for every id. */
typedef struct romtl_cmd_set_targets {
    romtl_cmd hdr;
    uint32_t color_id;
    uint32_t depth_id;
} romtl_cmd_set_targets;

#define ROMTL_CLEAR_COLOR   0x1u
#define ROMTL_CLEAR_DEPTH   0x2u
#define ROMTL_CLEAR_STENCIL 0x4u

/* Followed by rect_count rects of four int32 (left, top, right, bottom),
 * already clipped to the viewport and the scissor; no rects means the whole
 * of that intersection, which the PE side sends as one rect anyway. */
typedef struct romtl_cmd_clear {
    romtl_cmd hdr;
    uint32_t flags;
    uint32_t color; /* D3DCOLOR, ARGB */
    float    depth;
    uint32_t stencil;
    uint32_t rect_count;
} romtl_cmd_clear;

typedef struct romtl_cmd_set_viewport {
    romtl_cmd hdr;
    float x, y, width, height, min_z, max_z;
} romtl_cmd_set_viewport;

typedef struct romtl_cmd_set_scissor {
    romtl_cmd hdr;
    int32_t left, top, right, bottom; /* the PE side folds "disabled" into the whole target */
} romtl_cmd_set_scissor;

/* Blend factors and operations use the D3DBLEND / D3DBLENDOP numbering. */
typedef struct romtl_cmd_set_blend {
    romtl_cmd hdr;
    uint32_t enable;
    uint32_t src_rgb, dst_rgb, op_rgb;
    uint32_t src_alpha, dst_alpha, op_alpha;
    uint32_t write_mask;   /* D3DCOLORWRITEENABLE bits */
    uint32_t blend_factor; /* D3DCOLOR */
} romtl_cmd_set_blend;

/* Comparison functions use D3DCMPFUNC, stencil ops D3DSTENCILOP. */
typedef struct romtl_cmd_set_depth_stencil {
    romtl_cmd hdr;
    uint32_t depth_enable, depth_write, depth_func;
    uint32_t stencil_enable, two_sided;
    uint32_t stencil_ref, stencil_read_mask, stencil_write_mask;
    uint32_t front_func, front_fail, front_depth_fail, front_pass;
    uint32_t back_func, back_fail, back_depth_fail, back_pass;
} romtl_cmd_set_depth_stencil;

#define ROMTL_CULL_NONE  0u
#define ROMTL_CULL_CW    1u /* D3DCULL_CW: cull clockwise faces */
#define ROMTL_CULL_CCW   2u

typedef struct romtl_cmd_set_raster {
    romtl_cmd hdr;
    uint32_t cull;      /* ROMTL_CULL_* */
    uint32_t wireframe;
    float    depth_bias;       /* D3DRS_DEPTHBIAS, in depth units */
    float    slope_scale_bias; /* D3DRS_SLOPESCALEDEPTHBIAS */
} romtl_cmd_set_raster;

typedef struct romtl_cmd_set_texture {
    romtl_cmd hdr;
    uint32_t stage;
    uint32_t id;
} romtl_cmd_set_texture;

/* Filters use D3DTEXTUREFILTERTYPE, address modes D3DTEXTUREADDRESS. */
typedef struct romtl_cmd_set_sampler {
    romtl_cmd hdr;
    uint32_t stage;
    uint32_t min_filter, mag_filter, mip_filter;
    uint32_t address_u, address_v, address_w;
    uint32_t max_anisotropy;
    uint32_t border_color; /* D3DCOLOR */
    float    lod_bias;
    uint32_t max_mip_level;
} romtl_cmd_set_sampler;

/* ---- shader constants ----------------------------------------------------
 *
 * Laid out for MSL's constant address space: float4x4 and float4 are 16-byte
 * aligned there, so every block is a multiple of 16 and the matrices come
 * first. Matrices are D3D's row-vector matrices stored as D3D stores them;
 * MSL reads that memory as the transpose, which is exactly what makes
 * `m * v` there equal to D3D's `v * M`.
 */

#define ROMTL_XF_RHW        0x1u /* positions are pre-transformed XYZRHW */
#define ROMTL_XF_NEED_EYE   0x2u /* lighting, vertex fog or texgen want eye space */

typedef struct romtl_vs_transform {
    float    world_view_proj[16];
    float    world_view[16];
    float    normal_matrix[12];    /* inverse transpose of world_view's 3x3, as three float4 columns */
    float    viewport[4];          /* x, y, width, height of the D3D viewport */
    float    depth_range[4];       /* min_z, max_z, 1/(max_z-min_z) or 0, pad */
    float    point_size[4];        /* size, min, max, pad */
    uint32_t flags;                /* ROMTL_XF_* */
    float    target_scale;         /* the unix side fills it: pixels drawn per client pixel */
    uint32_t pad[2];
} romtl_vs_transform;

/* Vertex element types: a subset of D3DDECLTYPE, numbered as D3D numbers them,
 * plus NONE for an element the layout does not carry. */
#define ROMTL_DECL_FLOAT1    0u
#define ROMTL_DECL_FLOAT2    1u
#define ROMTL_DECL_FLOAT3    2u
#define ROMTL_DECL_FLOAT4    3u
#define ROMTL_DECL_D3DCOLOR  4u
#define ROMTL_DECL_UBYTE4    5u
#define ROMTL_DECL_SHORT2    6u
#define ROMTL_DECL_SHORT4    7u
#define ROMTL_DECL_UBYTE4N   8u
#define ROMTL_DECL_SHORT2N   9u
#define ROMTL_DECL_SHORT4N   10u
#define ROMTL_DECL_USHORT2N  11u
#define ROMTL_DECL_USHORT4N  12u
#define ROMTL_DECL_FLOAT16_2 15u
#define ROMTL_DECL_FLOAT16_4 16u
#define ROMTL_DECL_NONE      17u

/* Texture coordinate generation, per stage (D3DTSS_TEXCOORDINDEX's high word). */
#define ROMTL_TCG_PASSTHRU     0u
#define ROMTL_TCG_CAMERANORMAL 1u
#define ROMTL_TCG_CAMERAPOS    2u
#define ROMTL_TCG_REFLECTION   3u
#define ROMTL_TCG_SPHEREMAP    4u

/* Fog, as the vertex shader has to produce it. */
#define ROMTL_FOG_NONE      0u
#define ROMTL_FOG_SPECULAR  1u /* fog factor is the specular colour's alpha */
#define ROMTL_FOG_VERTEX    2u /* computed per vertex, from eye-space depth */
#define ROMTL_FOG_TABLE     3u /* computed per pixel */

/* Material colour sources: D3DMATERIALCOLORSOURCE. */

typedef struct romtl_vs_fixed {
    float    tex_matrix[8][16];  /* D3DTS_TEXTURE0..7 */
    float    material_diffuse[4];
    float    material_ambient[4];
    float    material_specular[4];
    float    material_emissive[4];
    float    global_ambient[4];  /* D3DRS_AMBIENT */
    float    fog_params[4];      /* start, end, density, 1/(end-start) or 0 */

    uint32_t stride;
    uint32_t position_type;      /* FLOAT3, or FLOAT4 for XYZRHW and XYZW */
    uint32_t position_offset;
    uint32_t normal_type, normal_offset;
    uint32_t diffuse_type, diffuse_offset;
    uint32_t specular_type, specular_offset;
    uint32_t psize_type, psize_offset;
    uint32_t pad0;

    uint32_t texcoord_type[8];   /* per vertex texcoord set */
    uint32_t texcoord_offset[8];

    uint32_t stage_texcoord_index[8]; /* which set each stage reads */
    uint32_t stage_texgen[8];         /* ROMTL_TCG_* */
    uint32_t stage_transform[8];      /* D3DTTFF count (0..4), | 0x100 when projected */

    uint32_t lighting;
    uint32_t light_count;
    uint32_t specular_enable;
    uint32_t local_viewer;
    uint32_t normalize_normals;
    uint32_t color_vertex;
    uint32_t diffuse_source, ambient_source, specular_source, emissive_source;
    uint32_t fog_mode;           /* ROMTL_FOG_* */
    uint32_t fog_formula;        /* D3DFOGMODE: 1 exp, 2 exp2, 3 linear */
    uint32_t fog_range;          /* D3DRS_RANGEFOGENABLE */
    uint32_t pad1[3];
} romtl_vs_fixed;

#define ROMTL_MAX_LIGHTS 8

typedef struct romtl_light {
    float    diffuse[4];
    float    specular[4];
    float    ambient[4];
    float    position[4];   /* eye space */
    float    direction[4];  /* eye space, normalised, pointing *towards* the light */
    float    attenuation[4];/* att0, att1, att2, range */
    float    spot[4];       /* cos(theta/2), cos(phi/2), falloff, pad */
    uint32_t type;          /* D3DLIGHTTYPE */
    uint32_t pad[3];
} romtl_light;

typedef struct romtl_vs_lights {
    romtl_light light[ROMTL_MAX_LIGHTS];
} romtl_vs_lights;

typedef struct romtl_ps_stage {
    float    constant[4];   /* D3DTSS_CONSTANT */
    uint32_t color_op, color_arg0, color_arg1, color_arg2;
    uint32_t alpha_op, alpha_arg0, alpha_arg1, alpha_arg2;
    uint32_t result_temp;   /* D3DTSS_RESULTARG == D3DTA_TEMP */
    uint32_t texture_bound;
    uint32_t projected;     /* divide by the last generated coordinate */
    uint32_t coord_count;   /* how many components the projection reads */
} romtl_ps_stage;

typedef struct romtl_ps_constants {
    romtl_ps_stage stage[8];
    float    texture_factor[4]; /* D3DRS_TEXTUREFACTOR */
    float    fog_color[4];
    float    fog_params[4];     /* start, end, density, 1/(end-start) or 0 */
    uint32_t alpha_func;        /* D3DCMPFUNC, D3DCMP_ALWAYS when the test is off */
    float    alpha_ref;         /* 0..1 */
    uint32_t fog_mode;          /* ROMTL_FOG_* (TABLE is the only one the pixel shader computes) */
    uint32_t fog_formula;
    uint32_t specular_enable;
    uint32_t sharp_texels;      /* the unix side fills it: the target scale, for a pre-transformed draw into a scaled target */
    uint32_t pad[2];
} romtl_ps_constants;

typedef struct romtl_cmd_set_vs_transform { romtl_cmd hdr; uint32_t pad[2]; romtl_vs_transform data; } romtl_cmd_set_vs_transform;
typedef struct romtl_cmd_set_vs_fixed     { romtl_cmd hdr; uint32_t pad[2]; romtl_vs_fixed data; } romtl_cmd_set_vs_fixed;
typedef struct romtl_cmd_set_vs_lights    { romtl_cmd hdr; uint32_t pad[2]; romtl_vs_lights data; } romtl_cmd_set_vs_lights;
typedef struct romtl_cmd_set_ps_constants { romtl_cmd hdr; uint32_t pad[2]; romtl_ps_constants data; } romtl_cmd_set_ps_constants;

typedef struct romtl_cmd_set_vertex_buffer {
    romtl_cmd hdr;
    uint32_t id;
    uint32_t offset; /* bytes */
} romtl_cmd_set_vertex_buffer;

typedef struct romtl_cmd_set_index_buffer {
    romtl_cmd hdr;
    uint32_t id;
    uint32_t index_size; /* 2 or 4 */
} romtl_cmd_set_index_buffer;

/* Primitive types use D3DPRIMITIVETYPE; counts are vertices/indices, not
 * primitives — the PE side converts. */
typedef struct romtl_cmd_draw {
    romtl_cmd hdr;
    uint32_t primitive;
    uint32_t start_vertex;
    uint32_t vertex_count;
} romtl_cmd_draw;

typedef struct romtl_cmd_draw_indexed {
    romtl_cmd hdr;
    uint32_t primitive;
    int32_t  base_vertex;
    uint32_t start_index;
    uint32_t index_count;
} romtl_cmd_draw_indexed;

/* Followed by vertex_count * stride bytes of vertices. */
typedef struct romtl_cmd_draw_up {
    romtl_cmd hdr;
    uint32_t primitive;
    uint32_t vertex_count;
    uint32_t stride;
} romtl_cmd_draw_up;

/* Followed by vertex_count * stride bytes of vertices — starting at the
 * vertex D3D's MinVertexIndex names — then index_count indices of
 * index_size bytes, padded to 4. */
typedef struct romtl_cmd_draw_indexed_up {
    romtl_cmd hdr;
    uint32_t primitive;
    uint32_t min_index;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t index_size;
    uint32_t stride;
} romtl_cmd_draw_indexed_up;

typedef struct romtl_cmd_stretch_rect {
    romtl_cmd hdr;
    uint32_t src_id, src_face, src_level;
    int32_t  src_rect[4];
    uint32_t dst_id, dst_face, dst_level;
    int32_t  dst_rect[4];
    uint32_t linear;
} romtl_cmd_stretch_rect;

typedef struct romtl_cmd_color_fill {
    romtl_cmd hdr;
    uint32_t id, face, level;
    int32_t  rect[4];
    uint32_t color; /* D3DCOLOR */
} romtl_cmd_color_fill;

typedef struct romtl_cmd_present {
    romtl_cmd hdr;
    uint32_t swapchain_id;
    uint32_t backbuffer_id;
    uint32_t sync_interval; /* 0: immediate */
    uint32_t pad;
} romtl_cmd_present;

/* ---- layout checks, on both sides of the wire ----------------------------- */

#if defined(__cplusplus)
#define ROMTL_STATIC_ASSERT(c, m) static_assert(c, m)
#else
#define ROMTL_STATIC_ASSERT(c, m) _Static_assert(c, m)
#endif

ROMTL_STATIC_ASSERT(sizeof(romtl_cmd) == 8, "romtl_cmd");
ROMTL_STATIC_ASSERT(sizeof(romtl_init_params) == 152, "romtl_init_params");
ROMTL_STATIC_ASSERT(sizeof(romtl_readback_params) == 40, "romtl_readback_params");
ROMTL_STATIC_ASSERT(sizeof(romtl_vs_transform) % 16 == 0, "romtl_vs_transform");
ROMTL_STATIC_ASSERT(sizeof(romtl_vs_transform) == 240, "romtl_vs_transform size");
ROMTL_STATIC_ASSERT(sizeof(romtl_vs_fixed) % 16 == 0, "romtl_vs_fixed");
ROMTL_STATIC_ASSERT(sizeof(romtl_vs_fixed) == 880, "romtl_vs_fixed size");
ROMTL_STATIC_ASSERT(sizeof(romtl_light) == 128, "romtl_light");
ROMTL_STATIC_ASSERT(sizeof(romtl_ps_stage) == 64, "romtl_ps_stage");
ROMTL_STATIC_ASSERT(sizeof(romtl_ps_constants) == 592, "romtl_ps_constants");
ROMTL_STATIC_ASSERT(sizeof(romtl_cmd_set_vs_transform) == 16 + sizeof(romtl_vs_transform), "set_vs_transform");
ROMTL_STATIC_ASSERT(sizeof(romtl_cmd_clear) == 28, "romtl_cmd_clear");
ROMTL_STATIC_ASSERT(sizeof(romtl_submit_params) == 24, "romtl_submit_params");

#endif /* ROMETAL_PROTOCOL_H */
