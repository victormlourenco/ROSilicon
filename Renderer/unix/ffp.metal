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
    uint     pad[3];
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
    uint   pad[3];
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
        float w = (pos.w != 0.0 && isfinite(pos.w)) ? 1.0 / pos.w : 1.0;
        float2 ndc = float2(((pos.x + 0.5 - xf.viewport.x) / xf.viewport.z) * 2.0 - 1.0,
                            1.0 - ((pos.y + 0.5 - xf.viewport.y) / xf.viewport.w) * 2.0);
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
    out.point_size = clamp(psize, max(xf.point_size.y, 1.0), max(xf.point_size.z, 1.0));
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

static float4 sample_stage(texture2d<float> t, sampler s, float4 coord, constant PSStage &st)
{
    if (!st.texture_bound) return float4(0, 0, 0, 1);
    float2 uv = coord.xy;
    if (st.projected) {
        float q = st.coord_count == 3 ? coord.z : (st.coord_count == 2 ? coord.y : coord.w);
        if (q != 0.0) uv /= q;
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
        case 0: si.texture = sample_stage(t0, s0, in.texcoord0, st); break;
        case 1: si.texture = sample_stage(t1, s1, in.texcoord1, st); break;
        case 2: si.texture = sample_stage(t2, s2, in.texcoord2, st); break;
        case 3: si.texture = sample_stage(t3, s3, in.texcoord3, st); break;
        case 4: si.texture = sample_stage(t4, s4, in.texcoord4, st); break;
        case 5: si.texture = sample_stage(t5, s5, in.texcoord5, st); break;
        case 6: si.texture = sample_stage(t6, s6, in.texcoord6, st); break;
        default: si.texture = sample_stage(t7, s7, in.texcoord7, st); break;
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
