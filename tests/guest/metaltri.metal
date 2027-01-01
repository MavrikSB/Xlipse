// SPDX-License-Identifier: GPL-3.0-or-later

#include <metal_stdlib>
using namespace metal;

struct Vertex {
  float4 position [[position]];
};

struct Uniforms {
  float4 colour;
};

constant float2 kCorners[3] = {float2(-1, -1), float2(1, -1), float2(-1, 1)};

vertex Vertex tri_vertex_own(uint id [[vertex_id]]) {
  Vertex out;
  out.position = float4(kCorners[id], 0.0, 1.0);
  return out;
}

vertex Vertex tri_vertex_buffer(uint id [[vertex_id]], const device float2* positions [[buffer(0)]]) {
  Vertex out;
  out.position = float4(positions[id], 0.0, 1.0);
  return out;
}

fragment float4 tri_fragment_own(Vertex in [[stage_in]]) {
  return float4(1.0, 0.5, 0.25, 1.0);
}

fragment float4 tri_fragment_buffer(Vertex in [[stage_in]], constant Uniforms& uniforms [[buffer(0)]]) {
  return uniforms.colour;
}

constant float2 kWhole[3] = {float2(-1, -1), float2(3, -1), float2(-1, 3)};

vertex Vertex whole_vertex(uint id [[vertex_id]]) {
  Vertex out;
  out.position = float4(kWhole[id], 0.0, 1.0);
  return out;
}

fragment float4 surface_coords(Vertex in [[stage_in]]) {
  return float4(float2(uint2(in.position.xy)) / 255.0, 0, 1);
}

fragment float4 surface_capture(Vertex in [[stage_in]], texture2d<float, access::read> frame [[texture(0)]]) {
  uint2 size = uint2(frame.get_width(), frame.get_height());
  return float4(frame.read(min(uint2(in.position.xy), size - 1)).rg, float2(size) / 255.0);
}

fragment float4 fetch_fragment(Vertex in [[stage_in]], float4 was [[color(0)]]) {
  return float4(was.r + 0.25, was.g, was.b, 1.0);
}

fragment float4 fetch_rounded(Vertex in [[stage_in]], float4 was [[color(0)]],
                              constant float4& rect [[buffer(1)]]) {
  float radius = min(rect.z, rect.w) * 0.25;
  float2 q = abs(in.position.xy - (rect.xy + rect.zw * 0.5)) - (rect.zw * 0.5 - radius);
  float distance = length(max(q, float2(0))) + min(max(q.x, q.y), 0.0) - radius;
  float alpha = clamp(0.5 - distance, 0.0, 1.0) * 0.5;
  return float4(float3(0.25, 0.5, 0.75) * alpha, alpha) + was * (1.0 - alpha);
}

struct Three {
  half4 c0 [[color(0)]];
  half4 c1 [[color(1)]];
  float c2 [[color(2)]];
};

fragment Three seed_three(Vertex in [[stage_in]], constant Uniforms& uniforms [[buffer(0)]]) {
  Three out;
  out.c0 = half4(0.0h, 0.0h, 0.0h, 1.0h);
  out.c1 = half4(uniforms.colour);
  out.c2 = uniforms.colour.w;
  return out;
}

fragment Three carry_three(Vertex in [[stage_in]], Three was) {
  Three out;
  out.c1 = half4(was.c1.r + 0.125h, was.c1.g, was.c1.b, 1.0h);
  out.c2 = was.c2 + 0.25;
  out.c0 = half4(out.c1.r, out.c1.g, half(out.c2), 1.0h);
  return out;
}

vertex Vertex whole_vertex_twice(uint id [[vertex_id]]) {
  Vertex out;
  out.position = float4(kWhole[id % 3], 0.0, 1.0);
  return out;
}

fragment Three carry_three_short(Vertex in [[stage_in]], Three was) {
  Three out;
  out.c1 = half4(was.c1.r + 0.125h, was.c1.g, was.c1.b, 1.0h);
  out.c2 = was.c2 + 0.25;
  out.c0 = half4(out.c1.r, out.c1.g, half(out.c2), 1.0h);
  return out;
}

fragment Three carry_three_read0(Vertex in [[stage_in]], Three was) {
  Three out;
  out.c1 = half4(was.c1.r + 0.125h, was.c1.g, was.c1.b, 1.0h);
  out.c2 = was.c2 + 0.25;
  out.c0 = half4(was.c0.r + 0.015625h, out.c1.r, half(out.c2), 1.0h);
  return out;
}

vertex Vertex tiles_vertex(uint id [[vertex_id]], constant uint2& tiles [[buffer(1)]]) {
  const uint triangle = id / 3, corner = id % 3;
  const uint tile = (triangle / 2) % (tiles.x * tiles.y);
  const float2 corners[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
  const float2 at = (float2(tile % tiles.x, tile / tiles.x) + corners[(triangle % 2) * 3 + corner]) / float2(tiles);
  Vertex out;
  out.position = float4(at.x * 2 - 1, 1 - at.y * 2, 0.0, 1.0);
  return out;
}

// metalxr reads through a second XR10 view while its storage writer is live.

kernel void xr_alpha(texture2d<float, access::read> image [[texture(0)]],
                     device uchar* alpha [[buffer(0)]], uint2 pos [[thread_position_in_grid]]) {
  alpha[pos.y * image.get_width() + pos.x] = uchar(image.read(pos).a * 255.0f);
}

kernel void triple_plus_one(const device uint* in [[buffer(0)]], device uint* out [[buffer(1)]],
                            uint id [[thread_position_in_grid]]) {
  out[id] = in[id] * 3 + 1;
}

// metalroute: an unnormalized byte pair fetched as floats and a read of the
// previous draw at the same sample. Distinct sample values expose a read of
// sample zero in every invocation after the resolve.

struct RouteInput {
  float2 values [[attribute(0)]];
};
struct RouteVertex {
  float4 position [[position]];
  float2 values;
};

vertex RouteVertex route_vertex(RouteInput in [[stage_in]], uint id [[vertex_id]]) {
  return {float4(2 * kCorners[id] + 1, 0, 1), in.values};
}

fragment float4 route_seed(RouteVertex in [[stage_in]], uint sample [[sample_id]]) {
  return float4(in.values / 255.0f, float(sample) / 4.0f, 1);
}

fragment float4 route_fetch(float4 prior [[color(0)]]) {
  return float4(prior.g, prior.r, prior.b, 1);
}

struct PhotoPlanes {
  texture2d<float> source [[id(0)]];
  texture2d<float, access::write> dest [[id(1)]];
};

kernel void photo_planes(constant PhotoPlanes& planes [[buffer(0)]], device float4* result [[buffer(1)]],
                         uint x [[thread_position_in_grid]]) {
  constexpr sampler linear(coord::normalized, address::clamp_to_edge, filter::linear);
  float4 value = planes.source.read(uint2(x, 0));
  result[x * 2] = value;
  result[x * 2 + 1] = planes.source.sample(linear, float2(0.5));
  planes.dest.write(value, uint2(1 - x, 0));
}

// metalmoon: exercise the whole signed 13-bit fraction grid and all packed codes.

kernel void xr_store(texture2d<float, access::write> dst [[texture(0)]],
                     uint2 p [[thread_position_in_grid]]) {
  float f = float(int(p.y * 256 + p.x) - 32768) / 8192.0f;
  dst.write(float4(f, f, f, 1), p);
}

kernel void xr_sample(texture2d<float> src [[texture(0)]], device float4 *o [[buffer(0)]],
                      uint2 p [[thread_position_in_grid]]) {
  constexpr sampler n(coord::normalized, address::clamp_to_edge, filter::nearest);
  float2 xy = (float2(p) + 0.5f) / 256.f;
  float4 r = src.read(p);
  float4 t = src.sample(n, xy);
  o[p.y * 256 + p.x] = float4(r.r, t.r, r.a, t.a);
}

// metalpvrtc: the centre of each block in the top-left 2 × 2, with no filtering.
kernel void pvrtc_centres(texture2d<float> t [[texture(0)]], device uchar4* out [[buffer(0)]],
                          uint i [[thread_position_in_grid]]) {
    constexpr sampler s(coord::pixel, filter::nearest);
    float2 p = float2(i % 2, i / 2) * 4.0f + 2.5f;
    out[i] = uchar4(round(t.sample(s, p) * 255.0f));
}
