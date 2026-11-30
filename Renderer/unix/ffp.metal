// ROMetal's whole shader set: Direct3D 9's fixed-function pipeline as one
// pair of uniform-driven shaders, plus the two small pipelines the backend
// needs for itself (clears inside a pass, and blits/presents).
//
// Everything Direct3D 9 calls "state" — the vertex layout, the texture stage
// ops, fog, lighting — arrives as constants rather than as compiled-in
// variants. The branches are uniform across a draw, so they cost the GPU next
// to nothing, and what that buys is a pipeline state that depends only on
// blending and target formats: a handful of PSOs for the whole client, all
// built from this one precompiled library, with no shader compiler at run
// time. The constant layouts mirror rometal_protocol.h exactly.

#include <metal_stdlib>
using namespace metal;

// ---- constants (see rometal_protocol.h) -------------------------------------

struct VSTransform {
    float4x4 world_view_proj;
    float4x4 world_view;
    float4   normal_matrix[3];
    float4   viewport;      // x, y, w, h
    float4   depth_range;   // min, max, 1/(max-min) or 0
    float4   point_size;    // size, min, max
    uint     flags;
    float    target_scale;  // pixels drawn per client pixel
    uint     pad[2];
};

struct VSFixed {
    float4x4 tex_matrix[8];
    float4   material_diffuse;
    float4   material_ambient;
    float4   material_specular;
    float4   material_emissive;
    float4   global_ambient;
    float4   fog_params;    // start, end, density, 1/(end-start)

    uint stride;
    uint position_type, position_offset;
    uint normal_type, normal_offset;
    uint diffuse_type, diffuse_offset;
    uint specular_type, specular_offset;
    uint psize_type, psize_offset;
    uint pad0;

    uint texcoord_type[8];
    uint texcoord_offset[8];

    uint stage_texcoord_index[8];
    uint stage_texgen[8];
    uint stage_transform[8];

    uint lighting;
    uint light_count;
    uint specular_enable;
    uint local_viewer;
    uint normalize_normals;
    uint color_vertex;
    uint diffuse_source, ambient_source, specular_source, emissive_source;
    uint fog_mode;
    uint fog_formula;
    uint fog_range;
    uint pad1[3];
};

struct Light {
    float4 diffuse;
    float4 specular;
    float4 ambient;
    float4 position;
    float4 direction;
    float4 attenuation;  // att0, att1, att2, range
    float4 spot;         // cos(theta/2), cos(phi/2), falloff
    uint   type;
    uint   pad[3];
};

struct VSLights {
    Light light[8];
};

struct PSStage {
    float4 stage_constant;
    uint color_op, color_arg0, color_arg1, color_arg2;
    uint alpha_op, alpha_arg0, alpha_arg1, alpha_arg2;
    uint result_temp;
    uint texture_bound;
    uint projected;
    uint coord_count;
};

struct PSConstants {
    PSStage stage[8];
    float4 texture_factor;
    float4 fog_color;
    float4 fog_params;
    uint   alpha_func;
    float  alpha_ref;
    uint   fog_mode;
    uint   fog_formula;
    uint   specular_enable;
    uint   sharp_texels;    // the target scale, for a pre-transformed draw into a scaled target; else 0
    uint   pad[2];
};

constant uint XF_RHW = 1u;

constant uint DECL_FLOAT1 = 0, DECL_FLOAT2 = 1, DECL_FLOAT3 = 2, DECL_FLOAT4 = 3,
              DECL_D3DCOLOR = 4, DECL_UBYTE4 = 5, DECL_SHORT2 = 6, DECL_SHORT4 = 7,
              DECL_UBYTE4N = 8, DECL_SHORT2N = 9, DECL_SHORT4N = 10,
              DECL_USHORT2N = 11, DECL_USHORT4N = 12,
              DECL_FLOAT16_2 = 15, DECL_FLOAT16_4 = 16, DECL_NONE = 17;

constant uint FOG_NONE = 0, FOG_SPECULAR = 1, FOG_VERTEX = 2, FOG_TABLE = 3;

// ---- vertex fetch -------------------------------------------------------------

// Vertex buffers are bound as raw words and decoded here (programmable vertex
// pulling), so the vertex layout is data rather than pipeline state. D3D9
// strides and element offsets are always multiples of four, which keeps every
// read a whole word.
static float4 fetch(const device uint *vb, uint byte_offset, uint type, float4 fallback)
{
    if (type == DECL_NONE) return fallback;
    const device uint *p = vb + (byte_offset >> 2);
    switch (type) {
    case DECL_FLOAT1: return float4(as_type<float>(p[0]), 0, 0, 1);
    case DECL_FLOAT2: return float4(as_type<float>(p[0]), as_type<float>(p[1]), 0, 1);
    case DECL_FLOAT3: return float4(as_type<float>(p[0]), as_type<float>(p[1]), as_type<float>(p[2]), 1);
    case DECL_FLOAT4: return float4(as_type<float>(p[0]), as_type<float>(p[1]), as_type<float>(p[2]), as_type<float>(p[3]));
    case DECL_D3DCOLOR: {
        // ARGB in a little-endian word: bytes B, G, R, A.
        float4 c = unpack_unorm4x8_to_float(p[0]);
        return c.zyxw;
    }
    case DECL_UBYTE4: {
        uint v = p[0];
        return float4(v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff, v >> 24);
    }
    case DECL_UBYTE4N: return unpack_unorm4x8_to_float(p[0]);
    case DECL_SHORT2: {
        int v = as_type<int>(p[0]);
        return float4(float((v << 16) >> 16), float(v >> 16), 0, 1);
    }
    case DECL_SHORT4: {
        int a = as_type<int>(p[0]), b = as_type<int>(p[1]);
        return float4(float((a << 16) >> 16), float(a >> 16), float((b << 16) >> 16), float(b >> 16));
    }
    case DECL_SHORT2N: return float4(unpack_snorm2x16_to_float(p[0]), 0, 1);
    case DECL_SHORT4N: return float4(unpack_snorm2x16_to_float(p[0]), unpack_snorm2x16_to_float(p[1]));
    case DECL_USHORT2N: return float4(unpack_unorm2x16_to_float(p[0]), 0, 1);
    case DECL_USHORT4N: return float4(unpack_unorm2x16_to_float(p[0]), unpack_unorm2x16_to_float(p[1]));
    case DECL_FLOAT16_2: return float4(float2(as_type<half2>(p[0])), 0, 1);
    case DECL_FLOAT16_4: return float4(float2(as_type<half2>(p[0])), float2(as_type<half2>(p[1])));
    default: return fallback;
    }
}

// ---- vertex stage ---------------------------------------------------------------

struct VSOut {
    float4 position [[position]];
    float4 diffuse;
    float4 specular;
    float4 texcoord0;
    float4 texcoord1;
    float4 texcoord2;
    float4 texcoord3;
    float4 texcoord4;
    float4 texcoord5;
    float4 texcoord6;
    float4 texcoord7;
    float  fog;          // the fog factor, or for table fog the depth it is computed from
    float  point_size [[point_size]];
};

static float fog_factor(uint formula, float d, float4 params)
{
    switch (formula) {
    case 1: return exp(-d * params.z);                         // EXP
    case 2: { float x = d * params.z; return exp(-x * x); }    // EXP2
    case 3: return (params.y - d) * params.w;                  // LINEAR
    default: return 1.0;
    }
}

static float4 material_color(uint source, float4 material, float4 diffuse, float4 specular)
{
    switch (source) {
    case 1: return diffuse;   // D3DMCS_COLOR1
    case 2: return specular;  // D3DMCS_COLOR2
    default: return material; // D3DMCS_MATERIAL
    }
}

vertex VSOut ffp_vs(uint vid [[vertex_id]],
                    const device uint *vb       [[buffer(0)]],
                    constant VSTransform &xf    [[buffer(1)]],
                    constant VSFixed &fx        [[buffer(2)]],
                    constant VSLights &lights   [[buffer(3)]])
{
    VSOut out;
    uint base = vid * fx.stride;

    float4 pos = fetch(vb, base + fx.position_offset, fx.position_type, float4(0, 0, 0, 1));
    float4 diffuse = fetch(vb, base + fx.diffuse_offset, fx.diffuse_type, float4(1));
    float4 specular = fetch(vb, base + fx.specular_offset, fx.specular_type, float4(0));
    float3 normal = fetch(vb, base + fx.normal_offset, fx.normal_type, float4(0)).xyz;

    float3 eye_pos = float3(0);
    float3 eye_normal = float3(0, 0, 1);

    if (xf.flags & XF_RHW) {
        // Pre-transformed: x/y are pixels in D3D9's convention, where pixel
        // centres sit on integers. Metal puts them on halves, hence the 0.5.
        //
        // Drawn at a scale, a client pixel is several pixels here, and the
        // shift that turns D3D9's "pixel i is covered if i is inside" into
        // Metal's coverage only works for edges between centres. An edge on
        // an integer is one D3D9 rounds to that pixel's boundary, so it stays
        // there; shifted, it would cut every pixel along it in half and leave
        // a strip uncovered along the target's top and left. The 2D art the
        // client draws sits on integers; projected geometry rarely does, and
        // a shared vertex is moved the same for every triangle that uses it.
        float w = (pos.w != 0.0 && isfinite(pos.w)) ? 1.0 / pos.w : 1.0;
        float2 shift = float2(0.5);
        if (xf.target_scale > 1.0) shift = select(float2(0.5), float2(0.0), abs(pos.xy - round(pos.xy)) < 1e-3);
        float2 ndc = float2(((pos.x + shift.x - xf.viewport.x) / xf.viewport.z) * 2.0 - 1.0,
                            1.0 - ((pos.y + shift.y - xf.viewport.y) / xf.viewport.w) * 2.0);
        // Metal applies the viewport's depth range to what we output, and an
        // RHW vertex's z is already final depth, so undo it.
        float z = xf.depth_range.z != 0.0 ? (pos.z - xf.depth_range.x) * xf.depth_range.z : pos.z;
        out.position = float4(ndc * w, z * w, w);
        eye_pos = float3(0, 0, w);
    } else {
        float4 p = float4(pos.xyz, 1.0);
        float4 clip = xf.world_view_proj * p;
        // The same half-pixel shift, for transformed vertices: one Metal pixel
        // is 2/size in NDC, so half of one is 1/size, scaled by w.
        clip.x += clip.w / xf.viewport.z;
        clip.y -= clip.w / xf.viewport.w;
        out.position = clip;
        eye_pos = (xf.world_view * p).xyz;
        eye_normal = float3(dot(xf.normal_matrix[0].xyz, normal),
                            dot(xf.normal_matrix[1].xyz, normal),
                            dot(xf.normal_matrix[2].xyz, normal));
        if (fx.normalize_normals && any(eye_normal != 0.0)) eye_normal = normalize(eye_normal);
    }

    // ---- lighting ----
    if (fx.lighting && !(xf.flags & XF_RHW)) {
        bool cv = fx.color_vertex != 0;
        float4 mat_diffuse  = cv ? material_color(fx.diffuse_source,  fx.material_diffuse,  diffuse, specular) : fx.material_diffuse;
        float4 mat_ambient  = cv ? material_color(fx.ambient_source,  fx.material_ambient,  diffuse, specular) : fx.material_ambient;
        float4 mat_specular = cv ? material_color(fx.specular_source, fx.material_specular, diffuse, specular) : fx.material_specular;
        float4 mat_emissive = cv ? material_color(fx.emissive_source, fx.material_emissive, diffuse, specular) : fx.material_emissive;
        float power = fx.material_specular.w; // the PE side stores Power in specular.w

        float3 n = eye_normal;
        float3 ambient = fx.global_ambient.rgb;
        float3 dsum = float3(0), ssum = float3(0);
        float3 to_eye = fx.local_viewer ? normalize(-eye_pos) : float3(0, 0, -1);

        for (uint i = 0; i < fx.light_count; ++i) {
            constant Light &L = lights.light[i];
            float3 l;
            float att = 1.0;
            if (L.type == 3) { // directional
                l = L.direction.xyz;
            } else {
                float3 d = L.position.xyz - eye_pos;
                float dist = length(d);
                if (dist > L.attenuation.w) continue;
                l = dist > 0.0 ? d / dist : float3(0, 0, 1);
                float denom = L.attenuation.x + L.attenuation.y * dist + L.attenuation.z * dist * dist;
                att = denom > 0.0 ? 1.0 / denom : 1.0;
                if (L.type == 2) { // spot
                    float rho = dot(-l, -L.direction.xyz);
                    if (rho <= L.spot.y) att = 0.0;
                    else if (rho < L.spot.x) {
                        float t = (rho - L.spot.y) / max(L.spot.x - L.spot.y, 1e-6);
                        att *= L.spot.z == 1.0 ? t : pow(max(t, 0.0), L.spot.z);
                    }
                }
            }
            ambient += L.ambient.rgb * att;
            float ndl = dot(n, l);
            if (ndl > 0.0) {
                dsum += L.diffuse.rgb * ndl * att;
                if (fx.specular_enable) {
                    float3 h = normalize(to_eye + l);
                    float ndh = dot(n, h);
                    if (ndh > 0.0 && power > 0.0) ssum += L.specular.rgb * pow(ndh, power) * att;
                }
            }
        }
        float3 col = mat_emissive.rgb + mat_ambient.rgb * ambient + mat_diffuse.rgb * dsum;
        diffuse = float4(saturate(col), saturate(mat_diffuse.a));
        specular = float4(saturate(mat_specular.rgb * ssum), specular.a);
    }

    out.diffuse = saturate(diffuse);
    out.specular = saturate(specular);

    // ---- texture coordinates ----
    float4 tc[8];
    for (uint s = 0; s < 8; ++s) {
        uint gen = fx.stage_texgen[s];
        float4 c;
        if (gen == 1)      c = float4(eye_normal, 1);
        else if (gen == 2) c = float4(eye_pos, 1);
        else if (gen == 3 || gen == 4) {
            float3 e = fx.local_viewer ? normalize(eye_pos) : float3(0, 0, 1);
            float3 r = reflect(e, eye_normal);
            if (gen == 3) c = float4(r, 1);
            else {
                float m = 2.0 * sqrt(r.x * r.x + r.y * r.y + (r.z + 1.0) * (r.z + 1.0));
                c = float4(r.x / m + 0.5, r.y / m + 0.5, 0, 1);
            }
        } else {
            uint set = min(fx.stage_texcoord_index[s], 7u);
            c = fetch(vb, base + fx.texcoord_offset[set], fx.texcoord_type[set], float4(0, 0, 0, 1));
            // D3D pads a missing component with 1 only where the count stops,
            // and a 2-component set feeds a matrix as (u, v, 1, 0).
            if (fx.texcoord_type[set] == DECL_FLOAT2) c = float4(c.xy, 1, 0);
            else if (fx.texcoord_type[set] == DECL_FLOAT1) c = float4(c.x, 1, 0, 0);
            else if (fx.texcoord_type[set] == DECL_FLOAT3) c = float4(c.xyz, 1);
        }
        uint count = fx.stage_transform[s] & 0xffu;
        if (count != 0) {
            c = fx.tex_matrix[s] * c;
        }
        tc[s] = c;
    }
    out.texcoord0 = tc[0]; out.texcoord1 = tc[1]; out.texcoord2 = tc[2]; out.texcoord3 = tc[3];
    out.texcoord4 = tc[4]; out.texcoord5 = tc[5]; out.texcoord6 = tc[6]; out.texcoord7 = tc[7];

    // ---- fog ----
    switch (fx.fog_mode) {
    case FOG_SPECULAR: out.fog = specular.a; break;
    case FOG_VERTEX: {
        float d = fx.fog_range ? length(eye_pos) : abs(eye_pos.z);
        out.fog = saturate(fog_factor(fx.fog_formula, d, fx.fog_params));
        break;
    }
    case FOG_TABLE:
        // D3D's "W-friendly" table fog: eye depth for a perspective projection.
        out.fog = (xf.flags & XF_RHW) ? out.position.w : abs(eye_pos.z);
        break;
    default: out.fog = 1.0; break;
    }

    float psize = fetch(vb, base + fx.psize_offset, fx.psize_type, float4(xf.point_size.x)).x;
    out.point_size = clamp(psize, max(xf.point_size.y, 1.0), max(xf.point_size.z, 1.0)) * max(xf.target_scale, 1.0);
    return out;
}

// ---- fragment stage ---------------------------------------------------------------

constant uint TA_SELECTMASK = 0xf, TA_DIFFUSE = 0, TA_CURRENT = 1, TA_TEXTURE = 2,
              TA_TFACTOR = 3, TA_SPECULAR = 4, TA_TEMP = 5, TA_CONSTANT = 6,
              TA_COMPLEMENT = 0x10, TA_ALPHAREPLICATE = 0x20;

constant uint TOP_DISABLE = 1, TOP_SELECTARG1 = 2, TOP_SELECTARG2 = 3,
              TOP_MODULATE = 4, TOP_MODULATE2X = 5, TOP_MODULATE4X = 6,
              TOP_ADD = 7, TOP_ADDSIGNED = 8, TOP_ADDSIGNED2X = 9, TOP_SUBTRACT = 10,
              TOP_ADDSMOOTH = 11, TOP_BLENDDIFFUSEALPHA = 12, TOP_BLENDTEXTUREALPHA = 13,
              TOP_BLENDFACTORALPHA = 14, TOP_BLENDTEXTUREALPHAPM = 15,
              TOP_BLENDCURRENTALPHA = 16, TOP_PREMODULATE = 17,
              TOP_MODULATEALPHA_ADDCOLOR = 18, TOP_MODULATECOLOR_ADDALPHA = 19,
              TOP_MODULATEINVALPHA_ADDCOLOR = 20, TOP_MODULATEINVCOLOR_ADDALPHA = 21,
              TOP_BUMPENVMAP = 22, TOP_BUMPENVMAPLUMINANCE = 23, TOP_DOTPRODUCT3 = 24,
              TOP_MULTIPLYADD = 25, TOP_LERP = 26;

struct StageInputs {
    float4 diffuse, specular, current, temp, texture, tfactor, constant_;
};

static float4 stage_arg(uint arg, thread const StageInputs &in)
{
    float4 r;
    switch (arg & TA_SELECTMASK) {
    case TA_DIFFUSE:  r = in.diffuse; break;
    case TA_CURRENT:  r = in.current; break;
    case TA_TEXTURE:  r = in.texture; break;
    case TA_TFACTOR:  r = in.tfactor; break;
    case TA_SPECULAR: r = in.specular; break;
    case TA_TEMP:     r = in.temp; break;
    case TA_CONSTANT: r = in.constant_; break;
    default:          r = float4(1); break;
    }
    if (arg & TA_COMPLEMENT) r = 1.0 - r;
    if (arg & TA_ALPHAREPLICATE) r = float4(r.a);
    return r;
}

static float4 stage_op(uint op, float4 a0, float4 a1, float4 a2, float4 dst,
                       thread const StageInputs &in)
{
    switch (op) {
    case TOP_SELECTARG1: return a1;
    case TOP_SELECTARG2: return a2;
    case TOP_MODULATE: return a1 * a2;
    case TOP_MODULATE2X: return saturate(a1 * a2 * 2.0);
    case TOP_MODULATE4X: return saturate(a1 * a2 * 4.0);
    case TOP_ADD: return saturate(a1 + a2);
    case TOP_ADDSIGNED: return saturate(a1 + a2 - 0.5);
    case TOP_ADDSIGNED2X: return saturate((a1 + a2 - 0.5) * 2.0);
    case TOP_SUBTRACT: return saturate(a1 - a2);
    case TOP_ADDSMOOTH: return saturate(fma(1.0 - a1, a2, a1));
    case TOP_BLENDDIFFUSEALPHA: return mix(a2, a1, in.diffuse.a);
    case TOP_BLENDTEXTUREALPHA: return mix(a2, a1, in.texture.a);
    case TOP_BLENDFACTORALPHA: return mix(a2, a1, in.tfactor.a);
    case TOP_BLENDTEXTUREALPHAPM: return saturate(fma(a2, 1.0 - in.texture.a, a1));
    case TOP_BLENDCURRENTALPHA: return mix(a2, a1, in.current.a);
    case TOP_MODULATEALPHA_ADDCOLOR: return saturate(fma(float4(a1.a), a2, a1));
    case TOP_MODULATECOLOR_ADDALPHA: return saturate(fma(a1, a2, float4(a1.a)));
    case TOP_MODULATEINVALPHA_ADDCOLOR: return saturate(fma(float4(1.0 - a1.a), a2, a1));
    case TOP_MODULATEINVCOLOR_ADDALPHA: return saturate(fma(1.0 - a1, a2, float4(a1.a)));
    case TOP_DOTPRODUCT3: return float4(saturate(dot(a1.rgb - 0.5, a2.rgb - 0.5) * 4.0));
    case TOP_MULTIPLYADD: return saturate(fma(a1, a2, a0));
    case TOP_LERP: return mix(a2, a1, a0);
    default: return dst; // PREMODULATE and bump mapping: unsupported, pass through
    }
}

static bool alpha_test(uint func, float a, float ref)
{
    switch (func) {
    case 1: return false;      // NEVER
    case 2: return a < ref;    // LESS
    case 3: return a == ref;   // EQUAL
    case 4: return a <= ref;   // LESSEQUAL
    case 5: return a > ref;    // GREATER
    case 6: return a != ref;   // NOTEQUAL
    case 7: return a >= ref;   // GREATEREQUAL
    default: return true;      // ALWAYS
    }
}

static float4 sample_stage(texture2d<float> t, sampler s, float4 coord, constant PSStage &st, uint sharp)
{
    if (!st.texture_bound) return float4(0, 0, 0, 1);
    float2 uv = coord.xy;
    if (st.projected) {
        float q = st.coord_count == 3 ? coord.z : (st.coord_count == 2 ? coord.y : coord.w);
        if (q != 0.0) uv /= q;
    }
    if (sharp) {
        // Drawing the client's 2D art (pre-transformed, one texel to a
        // client pixel) into a target stored at `sharp` times its size: a
        // linear filter would now land between texels and soften every
        // glyph and icon that was crisp at 1x. Where the texel footprint is
        // one client pixel, snap the sample to the texel it covers, blending
        // only the one screen pixel that straddles a seam. Scaled art (the
        // world, stretched sprites) keeps its filtering.
        float2 size = float2(t.get_width(), t.get_height());
        float2 p = uv * size;
        float2 tpp = fwidth(p); // texels per drawn pixel
        float2 per_client = tpp * float(sharp);
        if (all(abs(per_client - 1.0) < 0.05)) {
            float2 seam = floor(p + 0.5);
            p = seam + clamp((p - seam) / max(tpp, float2(1e-6)), -0.5, 0.5);
            uv = p / size;
        }
    }
    return t.sample(s, uv);
}

fragment float4 ffp_fs(VSOut in [[stage_in]],
                       constant PSConstants &pc [[buffer(0)]],
                       texture2d<float> t0 [[texture(0)]], sampler s0 [[sampler(0)]],
                       texture2d<float> t1 [[texture(1)]], sampler s1 [[sampler(1)]],
                       texture2d<float> t2 [[texture(2)]], sampler s2 [[sampler(2)]],
                       texture2d<float> t3 [[texture(3)]], sampler s3 [[sampler(3)]],
                       texture2d<float> t4 [[texture(4)]], sampler s4 [[sampler(4)]],
                       texture2d<float> t5 [[texture(5)]], sampler s5 [[sampler(5)]],
                       texture2d<float> t6 [[texture(6)]], sampler s6 [[sampler(6)]],
                       texture2d<float> t7 [[texture(7)]], sampler s7 [[sampler(7)]])
{
    StageInputs si;
    si.diffuse = in.diffuse;
    si.specular = in.specular;
    si.current = in.diffuse;
    si.temp = float4(0);
    si.tfactor = pc.texture_factor;

    for (uint i = 0; i < 8; ++i) {
        constant PSStage &st = pc.stage[i];
        if (st.color_op == TOP_DISABLE) break;

        switch (i) {
        case 0: si.texture = sample_stage(t0, s0, in.texcoord0, st, pc.sharp_texels); break;
        case 1: si.texture = sample_stage(t1, s1, in.texcoord1, st, pc.sharp_texels); break;
        case 2: si.texture = sample_stage(t2, s2, in.texcoord2, st, pc.sharp_texels); break;
        case 3: si.texture = sample_stage(t3, s3, in.texcoord3, st, pc.sharp_texels); break;
        case 4: si.texture = sample_stage(t4, s4, in.texcoord4, st, pc.sharp_texels); break;
        case 5: si.texture = sample_stage(t5, s5, in.texcoord5, st, pc.sharp_texels); break;
        case 6: si.texture = sample_stage(t6, s6, in.texcoord6, st, pc.sharp_texels); break;
        default: si.texture = sample_stage(t7, s7, in.texcoord7, st, pc.sharp_texels); break;
        }
        si.constant_ = st.stage_constant;

        float4 dst = st.result_temp ? si.temp : si.current;

        float4 c = stage_op(st.color_op,
                            stage_arg(st.color_arg0, si), stage_arg(st.color_arg1, si),
                            stage_arg(st.color_arg2, si), dst, si);
        float4 result;
        if (st.color_op == TOP_DOTPRODUCT3) {
            result = c; // DOTPRODUCT3 writes alpha too, whatever the alpha op says
        } else {
            float a = dst.a;
            if (st.alpha_op != TOP_DISABLE) {
                a = stage_op(st.alpha_op,
                             stage_arg(st.alpha_arg0, si), stage_arg(st.alpha_arg1, si),
                             stage_arg(st.alpha_arg2, si), dst, si).a;
            }
            result = float4(c.rgb, a);
        }
        if (st.result_temp) si.temp = result; else si.current = result;
    }

    float4 color = si.current;
    if (pc.specular_enable) color.rgb = saturate(color.rgb + in.specular.rgb);

    if (pc.fog_mode != FOG_NONE) {
        float f = in.fog;
        if (pc.fog_mode == FOG_TABLE) f = fog_factor(pc.fog_formula, in.fog, pc.fog_params);
        color.rgb = mix(pc.fog_color.rgb, color.rgb, saturate(f));
    }

    // D3D9 compares alpha at 8 bits of precision; quantise so an ALPHAREF of
    // 0x80 with a texel of 0x80 passes GREATEREQUAL the way it does there.
    float a8 = round(saturate(color.a) * 255.0) / 255.0;
    if (!alpha_test(pc.alpha_func, a8, pc.alpha_ref)) discard_fragment();
    return color;
}

// ---- backend helpers ------------------------------------------------------------

struct QuadOut {
    float4 position [[position]];
    float2 uv;
};

// A full-target triangle, for presenting and for stretching a rect: the
// vertex constants say where in NDC to put the destination and which part of
// the source to read.
struct BlitConstants {
    float4 dst_ndc;  // left, top, right, bottom in NDC
    float4 src_uv;   // left, top, right, bottom in UV
};

vertex QuadOut blit_vs(uint vid [[vertex_id]], constant BlitConstants &bc [[buffer(0)]])
{
    float2 corner = float2(vid & 1, vid >> 1); // 0,0 1,0 0,1 1,1 as a strip
    QuadOut o;
    o.position = float4(mix(bc.dst_ndc.x, bc.dst_ndc.z, corner.x),
                        mix(bc.dst_ndc.y, bc.dst_ndc.w, corner.y), 0, 1);
    o.uv = float2(mix(bc.src_uv.x, bc.src_uv.z, corner.x),
                  mix(bc.src_uv.y, bc.src_uv.w, corner.y));
    return o;
}

fragment float4 blit_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]],
                        sampler smp [[sampler(0)]])
{
    return src.sample(smp, in.uv);
}

// Presenting at a scale that is not a whole number ("sharp bilinear"): each
// source pixel stays a flat block, and only the screen pixel that straddles
// a seam between two of them blends, by how much of it falls on each side.
// Away from a seam the coordinate snaps to the texel's centre, so the linear
// sampler returns that texel exactly; at a seam the blend is one screen pixel
// wide whatever the scale. Plain bilinear smears every source pixel across
// its neighbours instead, and nearest makes them uneven widths.
//
// Below 1x — a backbuffer drawn at a render scale above what the screen
// shows — it averages every source pixel under the destination one: a grid
// of taps across the footprint, one per source pixel along each axis, up to
// four. At a whole ratio the taps land on texel centres and this is an exact
// box filter; a single bilinear tap would skip texels and alias.
// smp must be linear.
fragment float4 present_sharp_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]],
                                 sampler smp [[sampler(0)]])
{
    float2 size = float2(src.get_width(), src.get_height());
    float2 p = in.uv * size;
    float2 texels_per_pixel = max(fwidth(p), float2(1e-6));
    if (any(texels_per_pixel > 1.001)) {
        int2 n = clamp(int2(ceil(texels_per_pixel - 0.001)), 1, 4);
        float4 sum = float4(0);
        for (int j = 0; j < n.y; ++j) {
            for (int i = 0; i < n.x; ++i) {
                float2 f = (float2(i, j) + 0.5) / float2(n) - 0.5;
                sum += src.sample(smp, (p + f * texels_per_pixel) / size);
            }
        }
        return sum / float(n.x * n.y);
    }
    float2 seam = floor(p + 0.5);
    p = seam + clamp((p - seam) / texels_per_pixel, -0.5, 0.5);
    return src.sample(smp, p / size);
}

// ---- xBR: presenting a 1x frame on a screen with more pixels -----------------
//
// The client's sprites are pixel art, and a frame shown at 2x with nearest
// turns every diagonal and curve of their outlines into a staircase of 2x2
// blocks. xBR (Hyllian's level-2 rules) reads each source pixel's 5x5
// neighbourhood, decides which of its four corners an edge runs past, and
// for those cuts the corner along the edge, at 45 degrees or, where the edge
// is shallower or steeper, at 1:2 — filling the cut with the colour on the
// other side. Flat areas, gradients and single-pixel details come out as
// nearest would have them: the restrictions below keep a corner from being
// cut where that would round off a 1-pixel stroke of text or a dot.
//
// Two passes: xbr_analyze_fs decides every source pixel's corners once, at
// the frame's resolution, and present_xbr_fs draws them at the screen's.
//
// The neighbourhood, for the corner toward I (each corner is the same rules
// with the grid mirrored):
//         A1 B1 C1
//      A0 A  B  C  C4
//      D0 D  E  F  F4
//      G0 G  H  I  I4
//         G5 H5 I5

// YUV, with alpha carried along: a sprite's outline is where alpha changes.
static float4 xbr_yuv(float4 c)
{
    return float4(dot(c.rgb, float3(0.299, 0.587, 0.114)),
                  dot(c.rgb, float3(-0.169, -0.331, 0.499)),
                  dot(c.rgb, float3(0.499, -0.418, -0.0813)), c.a);
}

// Distance between two colours, weighted toward brightness as the eye is.
static float xbr_df(float4 a, float4 b) { return dot(abs(a - b), float4(48.0, 7.0, 6.0, 48.0)); }
// Equal to within about three levels of brightness.
static bool xbr_eq(float4 a, float4 b) { return xbr_df(a, b) < 0.6; }

// How much of a screen pixel, `s` source pixels across, lies on the positive
// side of a line whose value changes by `slope` per source pixel along it.
static float xbr_cover(float v, float slope, float s) { return saturate(v / (slope * s) + 0.5); }

// Which cuts a corner gets, as bits: 1 the 45-degree one, 2 the shallow one
// (an edge through G and F), 4 the steep one (through C and H); 8 fills it
// from F rather than H.
//
// e..i5: the neighbourhood in YUV, mirrored so the corner decided is toward
// I. F is the neighbour along x toward it, H along y.
static uint xbr_corner(float4 e, float4 f, float4 h, float4 i, float4 b, float4 d, float4 c, float4 g,
                       float4 f4, float4 h5, float4 i4, float4 i5)
{
    // Not where E already matches a neighbour on the edge, and only where
    // cutting keeps square corners square and 1-pixel features whole
    // (Hyllian's "corner C" rules): the edge has to carry on past F or past
    // H, or run through E as a diagonal line, or E be part of a larger shape
    // along it. The corner of a window or a box has neither, so it stays.
    bool restrict_ = !xbr_eq(e, f) && !xbr_eq(e, h) &&
                     ((!xbr_eq(f, b) && !xbr_eq(f, c)) ||
                      (!xbr_eq(h, d) && !xbr_eq(h, g)) ||
                      (xbr_eq(e, i) && ((!xbr_eq(f, f4) && !xbr_eq(f, i4)) || (!xbr_eq(h, h5) && !xbr_eq(h, i5)))) ||
                      xbr_eq(e, g) || xbr_eq(e, c));
    if (!restrict_) return 0;
    // Is there an edge along F-H (pixels alike across the anti-diagonal)
    // rather than along E-I?
    float e_r = xbr_df(e, c) + xbr_df(e, g) + xbr_df(i, h5) + xbr_df(i, f4) + 4.0 * xbr_df(h, f);
    float i_r = xbr_df(h, d) + xbr_df(h, i5) + xbr_df(f, i4) + xbr_df(f, b) + 4.0 * xbr_df(e, i);
    if (!(e_r < i_r)) return 0;
    uint bits = 1;
    if (2.0 * xbr_df(f, g) <= xbr_df(h, c) && !xbr_eq(e, g) && !xbr_eq(d, g)) bits |= 2;
    if (xbr_df(f, g) >= 2.0 * xbr_df(h, c) && !xbr_eq(e, c) && !xbr_eq(b, c)) bits |= 4;
    if (xbr_df(e, f) <= xbr_df(e, h)) bits |= 8;
    return bits;
}

// First pass, at the frame's own resolution: each pixel's four corners
// decided once, four bits each (corner k is toward x = k & 1 ? -1 : +1,
// y = k & 2 ? -1 : +1), however many screen pixels the pixel becomes.
fragment ushort xbr_analyze_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]])
{
    int2 size = int2(src.get_width(), src.get_height());
    int2 ip = int2(in.position.xy);
    float4 yuv[5][5];
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            int2 q = clamp(ip + int2(x - 2, y - 2), int2(0), size - 1);
            yuv[y][x] = xbr_yuv(src.read(uint2(q)));
        }
    }
    uint flags = 0;
    for (int k = 0; k < 4; ++k) {
        int sx = (k & 1) ? -1 : 1, sy = (k & 2) ? -1 : 1;
        #define N(dx, dy) yuv[2 + (dy) * sy][2 + (dx) * sx]
        flags |= xbr_corner(N(0, 0), N(1, 0), N(0, 1), N(1, 1), N(0, -1), N(-1, 0), N(1, -1), N(-1, 1),
                            N(2, 0), N(0, 2), N(2, 1), N(1, 2)) << (4 * k);
        #undef N
    }
    return ushort(flags);
}

// Second pass, at the screen's: each screen pixel takes its source pixel's
// colour and, for each corner cut, how much of the screen pixel the cut
// covers — computed, not sampled, so it works at any ratio and the cut's
// edge is antialiased over one screen pixel.
fragment float4 present_xbr_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]],
                               texture2d<ushort> corners [[texture(1)]])
{
    int2 size = int2(src.get_width(), src.get_height());
    float2 p = in.uv * float2(size);
    float s = max(max(fwidth(p).x, fwidth(p).y), 1e-6); // source pixels per screen pixel
    int2 ip = clamp(int2(floor(p)), int2(0), size - 1);
    float2 fp = p - float2(ip);
    float4 col = src.read(uint2(ip));
    uint flags = corners.read(uint2(ip)).r;
    if (flags == 0) return col;
    for (int k = 0; k < 4; ++k) {
        uint bits = (flags >> (4 * k)) & 0xf;
        if (!(bits & 7)) continue;
        int sx = (k & 1) ? -1 : 1, sy = (k & 2) ? -1 : 1;
        float2 u = float2(sx > 0 ? fp.x : 1.0 - fp.x, sy > 0 ? fp.y : 1.0 - fp.y);
        float cover = xbr_cover(u.x + u.y - 1.5, 2.0, s);
        if (bits & 2) cover = max(cover, xbr_cover(u.y + 0.5 * u.x - 1.0, 1.5, s));
        if (bits & 4) cover = max(cover, xbr_cover(u.x + 0.5 * u.y - 1.0, 1.5, s));
        if (cover <= 0.0) continue;
        int2 q = clamp(ip + ((bits & 8) ? int2(sx, 0) : int2(0, sy)), int2(0), size - 1);
        col = mix(col, src.read(uint2(q)), cover);
    }
    return col;
}

// ---- MMPX and Scale2x: pixel art at 2x, by moving whole sub-pixels -----------
//
// Both split each source pixel into four (J top-left, K top-right, L
// bottom-left, M bottom-right) and give each the colour of E or of one of
// its four edge neighbours: nothing is blended, so the art keeps its palette
// and its hard edges. Scale2x (EPX) fills a sub-pixel where two alike
// neighbours meet at its corner. MMPX (McGuire and Gagiu, "MMPX
// Style-Preserving Pixel Art Magnification", JCGT 2021) does that only where
// it does not eat into outlines, thin lines and text, and adds rules for
// shallow (2:1) edges and for where lines cross.
//
// The analysis pass writes each pixel's four choices, three bits each:
// 0 E, 1 B (above), 2 D (left), 3 F (right), 4 H (below). The present pass
// shows the one for the quadrant each screen pixel falls in.

static float4 pa_px(texture2d<float> src, int2 ip, int2 size, int dx, int dy)
{
    return src.read(uint2(clamp(ip + int2(dx, dy), int2(0), size - 1)));
}

// Alike to within about two levels per channel: exact for pixel art, and
// forgiving of the rounding a 16-bit texture picks up on its way to 8 bits.
static bool pa_eq(float4 a, float4 b) { return all(abs(a - b) < 0.009); }
// MMPX's brightness, which counts transparency as brighter than any colour.
static float pa_luma(float4 c) { return (dot(c.rgb, float3(255.0)) + 1.0) * (256.0 - c.a * 255.0); }

fragment ushort scale2x_analyze_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]])
{
    int2 size = int2(src.get_width(), src.get_height());
    int2 ip = int2(in.position.xy);
    float4 B = pa_px(src, ip, size, 0, -1), D = pa_px(src, ip, size, -1, 0);
    float4 F = pa_px(src, ip, size, 1, 0), H = pa_px(src, ip, size, 0, 1);
    uint J = 0, K = 0, L = 0, M = 0;
    if (pa_eq(D, B) && !pa_eq(B, F) && !pa_eq(D, H)) J = 2;
    if (pa_eq(B, F) && !pa_eq(B, D) && !pa_eq(F, H)) K = 3;
    if (pa_eq(D, H) && !pa_eq(D, B) && !pa_eq(H, F)) L = 2;
    if (pa_eq(H, F) && !pa_eq(D, H) && !pa_eq(B, F)) M = 3;
    return ushort(J | (K << 3) | (L << 6) | (M << 9));
}

fragment ushort mmpx_analyze_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]])
{
    int2 size = int2(src.get_width(), src.get_height());
    int2 ip = int2(in.position.xy);
    #define S(dx, dy) pa_px(src, ip, size, dx, dy)
    float4 A = S(-1, -1), B = S(0, -1), C = S(1, -1);
    float4 D = S(-1, 0), E = S(0, 0), F = S(1, 0);
    float4 G = S(-1, 1), H = S(0, 1), I = S(1, 1);
    uint J = 0, K = 0, L = 0, M = 0;
    if (!(pa_eq(A, E) && pa_eq(B, E) && pa_eq(C, E) && pa_eq(D, E) && pa_eq(F, E) &&
          pa_eq(G, E) && pa_eq(H, E) && pa_eq(I, E))) {
        float4 P = S(0, -2), Q = S(-2, 0), R = S(2, 0), Sd = S(0, 2);
        float Bl = pa_luma(B), Dl = pa_luma(D), El = pa_luma(E), Fl = pa_luma(F), Hl = pa_luma(H);
        #define EQ(a, b) pa_eq(a, b)
        #define ANY3(x, a, b, c) (EQ(x, a) || EQ(x, b) || EQ(x, c))
        #define ALL2(x, a, b) (EQ(x, a) && EQ(x, b))
        #define ALL3(x, a, b, c) (EQ(x, a) && EQ(x, b) && EQ(x, c))
        #define ALL4(x, a, b, c, d) (EQ(x, a) && EQ(x, b) && EQ(x, c) && EQ(x, d))
        #define NONE2(x, a, b) (!EQ(x, a) && !EQ(x, b))
        #define NONE4(x, a, b, c, d) (!EQ(x, a) && !EQ(x, b) && !EQ(x, c) && !EQ(x, d))

        // 1:1 slopes: a corner where two alike neighbours meet, unless it
        // would cut into a line E belongs to.
        if (EQ(D, B) && !EQ(D, H) && !EQ(D, F) && (El >= Dl || EQ(E, A)) && ANY3(E, A, C, G) &&
            (El < Dl || !EQ(A, D) || !EQ(E, P) || !EQ(E, Q))) J = 2;
        if (EQ(B, F) && !EQ(B, D) && !EQ(B, H) && (El >= Bl || EQ(E, C)) && ANY3(E, A, C, I) &&
            (El < Bl || !EQ(C, B) || !EQ(E, P) || !EQ(E, R))) K = 1;
        if (EQ(H, D) && !EQ(H, F) && !EQ(H, B) && (El >= Hl || EQ(E, G)) && ANY3(E, A, G, I) &&
            (El < Hl || !EQ(G, H) || !EQ(E, Sd) || !EQ(E, Q))) L = 4;
        if (EQ(F, H) && !EQ(F, B) && !EQ(F, D) && (El >= Fl || EQ(E, I)) && ANY3(E, C, G, I) &&
            (El < Fl || !EQ(I, H) || !EQ(E, R) || !EQ(E, Sd))) M = 3;

        // Where lines cross or end against E.
        if (!EQ(E, F) && ALL4(E, C, I, D, Q) && ALL2(F, B, H) && !EQ(F, S(3, 0))) K = M = 3;
        if (!EQ(E, D) && ALL4(E, A, G, F, R) && ALL2(D, B, H) && !EQ(D, S(-3, 0))) J = L = 2;
        if (!EQ(E, H) && ALL4(E, G, I, B, P) && ALL2(H, D, F) && !EQ(H, S(0, 3))) L = M = 4;
        if (!EQ(E, B) && ALL4(E, A, C, H, Sd) && ALL2(B, D, F) && !EQ(B, S(0, -3))) J = K = 1;
        if (Bl < El && ALL4(E, G, H, I, Sd) && NONE4(E, A, D, C, F)) J = K = 1;
        if (Hl < El && ALL4(E, A, B, C, P) && NONE4(E, D, G, I, F)) L = M = 4;
        if (Fl < El && ALL4(E, A, D, G, Q) && NONE4(E, B, C, I, H)) K = M = 3;
        if (Dl < El && ALL4(E, C, F, I, R) && NONE4(E, B, A, G, H)) J = L = 2;

        // 2:1 slopes: a shallow or steep edge carries on into the next
        // sub-pixel along it.
        if (!EQ(H, B)) {
            if (!EQ(H, A) && !EQ(H, E) && !EQ(H, C)) {
                if (ALL3(H, G, F, R) && NONE2(H, D, S(2, -1))) L = M;
                if (ALL3(H, I, D, Q) && NONE2(H, F, S(-2, -1))) M = L;
            }
            if (!EQ(B, I) && !EQ(B, G) && !EQ(B, E)) {
                if (ALL3(B, A, F, R) && NONE2(B, D, S(2, 1))) J = K;
                if (ALL3(B, C, D, Q) && NONE2(B, F, S(-2, 1))) K = J;
            }
        }
        if (!EQ(F, D)) {
            if (!EQ(D, I) && !EQ(D, E) && !EQ(D, C)) {
                if (ALL3(D, A, H, Sd) && NONE2(D, B, S(1, 2))) J = L;
                if (ALL3(D, G, B, P) && NONE2(D, H, S(1, -2))) L = J;
            }
            if (!EQ(F, E) && !EQ(F, A) && !EQ(F, G)) {
                if (ALL3(F, C, H, Sd) && NONE2(F, B, S(-1, 2))) K = M;
                if (ALL3(F, I, B, P) && NONE2(F, H, S(-1, -2))) M = K;
            }
        }
        #undef EQ
        #undef ANY3
        #undef ALL2
        #undef ALL3
        #undef ALL4
        #undef NONE2
        #undef NONE4
    }
    #undef S
    return ushort(J | (K << 3) | (L << 6) | (M << 9));
}

// Shows each screen pixel the sub-pixel of its source pixel it falls in.
fragment float4 present_subpixel_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]],
                                    texture2d<ushort> choices [[texture(1)]])
{
    int2 size = int2(src.get_width(), src.get_height());
    float2 p = in.uv * float2(size);
    int2 ip = clamp(int2(floor(p)), int2(0), size - 1);
    float2 fp = p - float2(ip);
    uint quadrant = (fp.x >= 0.5 ? 1u : 0u) + (fp.y >= 0.5 ? 2u : 0u);
    uint pick = (uint(choices.read(uint2(ip)).r) >> (3 * quadrant)) & 7;
    const int2 offsets[5] = { int2(0, 0), int2(0, -1), int2(-1, 0), int2(1, 0), int2(0, 1) };
    return pa_px(src, ip, size, offsets[min(pick, 4u)].x, offsets[min(pick, 4u)].y);
}

// ---- FXAA: anti-aliasing the 3D scene -----------------------------------------
//
// Run on the backbuffer once the client has drawn its world and before it
// draws the interface (see apply_scene_aa). The structure of FXAA 3.11's
// quality path: find pixels on an edge from the local contrast in luma, tell
// a horizontal edge from a vertical one, walk along the edge both ways to its
// ends, and shift the pixel's sample across the edge by how far along that
// span it sits — plus a sub-pixel blend for features smaller than a pixel.
// The result is the staircase of a polygon edge turned into a gradient, at
// the cost of a little softness on texture detail.

static float fxaa_luma(float4 c) { return dot(c.rgb, float3(0.299, 0.587, 0.114)); }

fragment float4 fxaa_fs(QuadOut in [[stage_in]], texture2d<float> src [[texture(0)]],
                        sampler smp [[sampler(0)]])
{
    const float edge_threshold = 0.166, edge_threshold_min = 0.0625, subpix_quality = 0.5;
    const float steps[12] = { 1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 };
    float2 rcp_frame = 1.0 / float2(src.get_width(), src.get_height());
    float2 pos = in.uv;

    float4 rgbM = src.sample(smp, pos);
    float M = fxaa_luma(rgbM);
    float N = fxaa_luma(src.sample(smp, pos, int2(0, -1)));
    float S = fxaa_luma(src.sample(smp, pos, int2(0, 1)));
    float W = fxaa_luma(src.sample(smp, pos, int2(-1, 0)));
    float E = fxaa_luma(src.sample(smp, pos, int2(1, 0)));
    float max_luma = max(max(max(N, S), max(W, E)), M);
    float min_luma = min(min(min(N, S), min(W, E)), M);
    float range = max_luma - min_luma;
    if (range < max(edge_threshold_min, max_luma * edge_threshold)) return rgbM;

    float NW = fxaa_luma(src.sample(smp, pos, int2(-1, -1)));
    float NE = fxaa_luma(src.sample(smp, pos, int2(1, -1)));
    float SW = fxaa_luma(src.sample(smp, pos, int2(-1, 1)));
    float SE = fxaa_luma(src.sample(smp, pos, int2(1, 1)));

    // Horizontal or vertical edge: second differences across each axis.
    float edge_horz = abs(NW - 2.0 * W + SW) + 2.0 * abs(N - 2.0 * M + S) + abs(NE - 2.0 * E + SE);
    float edge_vert = abs(NW - 2.0 * N + NE) + 2.0 * abs(W - 2.0 * M + E) + abs(SW - 2.0 * S + SE);
    bool horz = edge_horz >= edge_vert;
    float step_length = horz ? rcp_frame.y : rcp_frame.x;

    // Which side of the pixel the edge is on: the neighbour across it that
    // differs most.
    float luma1 = horz ? N : W, luma2 = horz ? S : E;
    float gradient1 = luma1 - M, gradient2 = luma2 - M;
    bool side1 = abs(gradient1) >= abs(gradient2);
    float gradient_scaled = 0.25 * max(abs(gradient1), abs(gradient2));
    float local_luma;
    if (side1) { step_length = -step_length; local_luma = 0.5 * (luma1 + M); }
    else local_luma = 0.5 * (luma2 + M);

    // Walk along the edge, half a pixel over onto it, both ways.
    float2 cur = pos;
    if (horz) cur.y += step_length * 0.5; else cur.x += step_length * 0.5;
    float2 offset = horz ? float2(rcp_frame.x, 0.0) : float2(0.0, rcp_frame.y);
    float2 p1 = cur - offset, p2 = cur + offset;
    float end1 = fxaa_luma(src.sample(smp, p1)) - local_luma;
    float end2 = fxaa_luma(src.sample(smp, p2)) - local_luma;
    bool done1 = abs(end1) >= gradient_scaled, done2 = abs(end2) >= gradient_scaled;
    for (int i = 0; i < 12 && !(done1 && done2); ++i) {
        if (!done1) {
            p1 -= offset * steps[i];
            end1 = fxaa_luma(src.sample(smp, p1)) - local_luma;
            done1 = abs(end1) >= gradient_scaled;
        }
        if (!done2) {
            p2 += offset * steps[i];
            end2 = fxaa_luma(src.sample(smp, p2)) - local_luma;
            done2 = abs(end2) >= gradient_scaled;
        }
    }

    // How far along the span this pixel is: the nearer end decides, and only
    // if the luma there goes the way that makes this pixel the edge's.
    float dist1 = horz ? pos.x - p1.x : pos.y - p1.y;
    float dist2 = horz ? p2.x - pos.x : p2.y - pos.y;
    bool nearer1 = dist1 < dist2;
    float dist = min(dist1, dist2);
    float span = dist1 + dist2;
    bool centre_smaller = M < local_luma;
    bool good_span = ((nearer1 ? end1 : end2) < 0.0) != centre_smaller;
    float pixel_offset = good_span ? -dist / span + 0.5 : 0.0;

    // Sub-pixel aliasing: how far the pixel stands out from its 3x3 average.
    float average = (2.0 * (N + S + W + E) + (NW + NE + SW + SE)) / 12.0;
    float sub1 = saturate(abs(average - M) / range);
    float sub2 = (-2.0 * sub1 + 3.0) * sub1 * sub1;
    float sub_offset = sub2 * sub2 * subpix_quality;

    float final_offset = max(pixel_offset, sub_offset);
    float2 final_pos = pos;
    if (horz) final_pos.y += final_offset * step_length; else final_pos.x += final_offset * step_length;
    return src.sample(smp, final_pos);
}

// Clearing a rect inside a pass that has already drawn: a quad at the clear
// depth, with the pipeline's write mask and depth/stencil state doing the rest.
struct ClearConstants {
    float4 dst_ndc;
    float4 color;
    float  depth;
};

vertex QuadOut clear_vs(uint vid [[vertex_id]], constant ClearConstants &cc [[buffer(0)]])
{
    float2 corner = float2(vid & 1, vid >> 1);
    QuadOut o;
    o.position = float4(mix(cc.dst_ndc.x, cc.dst_ndc.z, corner.x),
                        mix(cc.dst_ndc.y, cc.dst_ndc.w, corner.y), cc.depth, 1);
    o.uv = corner;
    return o;
}

fragment float4 clear_fs(QuadOut in [[stage_in]], constant ClearConstants &cc [[buffer(0)]])
{
    return cc.color;
}
