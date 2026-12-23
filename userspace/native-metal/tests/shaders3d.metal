// SPDX-License-Identifier: MIT
// Test shaders for the 3D part of the Metal driver: one feature each, plain floats so that the software renderer
// on a PC can run them too (the *_half ones are for the phone).
#include <metal_stdlib>
using namespace metal;

struct Uni { float4x4 mvp; float4 color; float point; float pad[3]; };
struct VIn { float3 pos [[attribute(0)]]; float4 color [[attribute(1)]]; float2 uv [[attribute(2)]]; };
struct VOut { float4 pos [[position]]; float4 color; float2 uv; };
struct VPoint { float4 pos [[position]]; float4 color; float size [[point_size]]; };
struct VLayer { float4 pos [[position]]; float4 color; uint layer [[render_target_array_index]]; };

// no attributes: positions out of a buffer
vertex VOut v_buffer(uint id [[vertex_id]], constant packed_float4 *pos [[buffer(0)]], constant Uni &u [[buffer(1)]]) {
    VOut o; o.pos = u.mvp * float4(pos[id]); o.color = u.color; o.uv = o.pos.xy * 0.5 + 0.5; return o;
}
vertex VOut v_attr(VIn in [[stage_in]], constant Uni &u [[buffer(1)]]) {
    VOut o; o.pos = u.mvp * float4(in.pos, 1); o.color = in.color; o.uv = in.uv; return o;
}
vertex VOut v_inst(uint id [[vertex_id]], uint inst [[instance_id]], constant packed_float4 *pos [[buffer(0)]],
                   constant packed_float4 *offs [[buffer(2)]]) {
    VOut o; o.pos = float4(pos[id]) + float4(offs[inst].xy, 0, 0); o.color = float4(offs[inst].zw, 0, 1); o.uv = float2(0); return o;
}
vertex VOut v_texture(uint id [[vertex_id]], constant packed_float4 *pos [[buffer(0)]], texture2d<float> t [[texture(0)]],
                      sampler s [[sampler(0)]]) {
    VOut o; o.pos = float4(pos[id]); o.color = t.sample(s, float2(0.25, 0.25), level(0)); o.uv = float2(0); return o;
}
vertex VPoint v_point(uint id [[vertex_id]], constant packed_float4 *pos [[buffer(0)]], constant Uni &u [[buffer(1)]]) {
    VPoint o; o.pos = float4(pos[id]); o.color = u.color; o.size = u.point; return o;
}
vertex VLayer v_layer(uint id [[vertex_id]], uint inst [[instance_id]], constant packed_float4 *pos [[buffer(0)]]) {
    VLayer o; o.pos = float4(pos[id]); o.color = float4(inst == 0, inst == 1, inst == 2, 1); o.layer = inst; return o;
}

fragment float4 f_color(VOut in [[stage_in]]) { return in.color; }
fragment half4 f_color_half(VOut in [[stage_in]]) { return half4(in.color); }
fragment float4 f_face(VOut in [[stage_in]], bool front [[front_facing]]) { return front ? float4(0, 1, 0, 1) : float4(1, 0, 0, 1); }
fragment float4 f_texture(VOut in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, in.uv); }
fragment half4 f_texture_half(VOut in [[stage_in]], texture2d<half> t [[texture(0)]], sampler s [[sampler(0)]]) { return t.sample(s, in.uv); }
fragment float4 f_lod(VOut in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float &l [[buffer(0)]]) {
    return t.sample(s, in.uv, level(l));
}
fragment float4 f_array(VOut in [[stage_in]], texture2d_array<float> t [[texture(0)]], sampler s [[sampler(0)]], constant uint &n [[buffer(0)]]) {
    return t.sample(s, in.uv, n);
}
fragment float4 f_cube(VOut in [[stage_in]], texturecube<float> t [[texture(0)]], sampler s [[sampler(0)]], constant packed_float3 &d [[buffer(0)]]) {
    return t.sample(s, float3(d));
}
fragment float4 f_volume(VOut in [[stage_in]], texture3d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float &z [[buffer(0)]]) {
    return t.sample(s, float3(in.uv, z));
}
fragment float4 f_shadow(VOut in [[stage_in]], depth2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float &r [[buffer(0)]]) {
    return float4(float3(t.sample_compare(s, in.uv, r)), 1);
}
fragment float4 f_depth_read(VOut in [[stage_in]], depth2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return float4(float3(t.sample(s, in.uv)), 1); }
fragment float4 f_stencil_read(VOut in [[stage_in]], texture2d<uint> t [[texture(0)]]) { return float4(float3(float(t.read(uint2(in.pos.xy)).r) / 255.0), 1); }
fragment uint4 f_uint(VOut in [[stage_in]]) { return uint4(in.pos.x, in.pos.y, 7, 9); }
fragment float4 f_point(VPoint in [[stage_in]], float2 c [[point_coord]]) { return float4(c, 0, 1); }
fragment float4 f_layer(VLayer in [[stage_in]]) { return in.color; }
fragment float4 f_deriv(VOut in [[stage_in]]) { return float4(fabs(dfdx(in.pos.x)), fabs(dfdy(in.pos.y)), fwidth(in.uv.x) * 8, 1); }
fragment float4 f_discard(VOut in [[stage_in]]) { if (in.pos.x < 8) discard_fragment(); return in.color; }
struct Mrt { float4 a [[color(0)]]; float4 b [[color(1)]]; };
fragment Mrt f_mrt(VOut in [[stage_in]]) { Mrt o; o.a = in.color; o.b = float4(1) - in.color; o.b.a = 1; return o; }
struct DepthOut { float4 c [[color(0)]]; float d [[depth(any)]]; };
fragment DepthOut f_depth(VOut in [[stage_in]]) { DepthOut o; o.c = in.color; o.d = 0.25; return o; }
fragment float4 f_ms(VOut in [[stage_in]], texture2d_ms<float> t [[texture(0)]], constant uint &n [[buffer(0)]]) { return t.read(uint2(in.pos.xy), n); }
constant bool fc_red [[function_constant(0)]];
fragment float4 f_const(VOut in [[stage_in]]) { return fc_red ? float4(1, 0, 0, 1) : float4(0, 0, 1, 1); }
// what WebGL's translator writes: a struct of uniforms, a loop, fract/mod/pow, a branch on a varying
fragment float4 f_webgl(VOut in [[stage_in]], constant Uni &u [[buffer(0)]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {
    float3 c = float3(0);
    for (int i = 0; i < 4; i++) c += pow(max(in.color.rgb * 0.5 + 0.1 * float(i), float3(0)), float3(2));
    c = fract(c) + fmod(in.uv.xyx, float3(0.5));
    if (in.uv.x > 0.5) c = mix(c, t.sample(s, in.uv).rgb, u.color.a);
    return float4(clamp(c, 0.0, 1.0), 1);
}

kernel void k_fill(device uint *out [[buffer(0)]], constant uint &add [[buffer(1)]], uint i [[thread_position_in_grid]]) { out[i] = i * 3 + add; }
kernel void k_image(texture2d<float, access::write> t [[texture(0)]], uint2 p [[thread_position_in_grid]]) { t.write(float4(float(p.x) / 15.0, float(p.y) / 15.0, 0.5, 1), p); }
struct DrawArgs { uint count, instances, start, base; };
kernel void k_args(device DrawArgs &a [[buffer(0)]]) { a.count = 3; a.instances = 2; a.start = 0; a.base = 0; }
kernel void k_atomic(device atomic_uint *a [[buffer(0)]], uint i [[thread_position_in_grid]]) { atomic_fetch_add_explicit(a, i, memory_order_relaxed); }
kernel void k_group(device uint *out [[buffer(0)]], threadgroup uint *tg [[threadgroup(0)]], uint i [[thread_index_in_threadgroup]],
                    uint3 g [[threadgroup_position_in_grid]], uint3 size [[threads_per_threadgroup]]) {
    tg[i] = i; threadgroup_barrier(mem_flags::mem_threadgroup);
    if (i == 0) { uint s = 0; for (uint k = 0; k < size.x; k++) s += tg[k]; out[g.x] = s; }
}
kernel void k_cube(texturecube<float, access::write> t [[texture(0)]], uint2 p [[thread_position_in_grid]]) {
    for (uint side = 0; side < 6; side++) t.write(float4(float(side) / 5.0, float(p.x) / 7.0, float(p.y) / 7.0, 1), p, side);
}
kernel void k_cube_read(texturecube<float, access::read> t [[texture(0)]], device float4 *out [[buffer(0)]], uint i [[thread_position_in_grid]]) {
    out[i] = t.read(uint2(i, 7 - i), i % 6);
}
fragment float4 f_min_lod(VOut in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float &l [[buffer(0)]]) {
    return t.sample(s, in.uv, min_lod_clamp(l));
}
fragment float4 f_which_lod(VOut in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) {
    return float4(t.calculate_clamped_lod(s, in.uv) / 4.0, (t.calculate_unclamped_lod(s, in.uv) + 4.0) / 8.0, 0, 1);
}
kernel void k_image16(texture2d<float, access::write> t [[texture(0)]], ushort2 p [[thread_position_in_grid]]) { t.write(float4(float(p.x) / 15.0, float(p.y) / 15.0, 0.5, 1), p); }
