// Native T2K on SDL's GPU renderer (t2kn_gpu.cpp): Frogacuda's heated claw blade (app/triangle_gpu.h draw_blade, his
// Direct3D 11 pixel shader): two faces, antialiased by distance to their edges, shaded across, with an orange heat
// glow stretched the way the blade just moved. Drawn over the blade's box; uv = page pixel coordinates (his
// SV_Position). Premultiplied output (blend ONE, 1 - source alpha).

Texture2D u_texture : register(t0, space2);
SamplerState u_sampler : register(s0, space2);

cbuffer Material : register(b0, space3) {
  float4 points[6];   // xy: cells, z: shade (0..1)
  float4 hues[2];
  float4 heat;        // xy: lag, z: radius, w: page scale
};

struct PSInput {
  float4 v_color : TEXCOORD0;
  float2 v_uv : TEXCOORD1;
};

struct PSOutput {
  float4 o_color : SV_Target;
};

float cross2(float2 a, float2 b) { return a.x * b.y - a.y * b.x; }
float2 outsideEdge(float2 p, float2 a, float2 b) {
  float2 e = b - a;
  return p - a - e * saturate(dot(p - a, e) / max(dot(e, e), 1e-8));
}

PSOutput main(PSInput input) {
  PSOutput output;
  float2 p = input.v_uv / heat.w - .5;
  float3 core = 0;
  float coverage = 0, emission = 0;
  [unroll] for (int f = 0; f < 2; f++) {
    float4 a = points[f * 3], b = points[f * 3 + 1], c = points[f * 3 + 2];
    float area = cross2(b.xy - a.xy, c.xy - a.xy);
    if (abs(area) < 1e-6) continue;
    float3 weights = float3(cross2(b.xy - p, c.xy - p), cross2(c.xy - p, a.xy - p), cross2(a.xy - p, b.xy - p)) / area;
    float2 d0 = outsideEdge(p, a.xy, b.xy), d1 = outsideEdge(p, b.xy, c.xy), d2 = outsideEdge(p, c.xy, a.xy);
    float2 d = dot(d0, d0) < dot(d1, d1) ? d0 : d1;
    if (dot(d2, d2) < dot(d, d)) d = d2;
    bool inside = min(weights.x, min(weights.y, weights.z)) >= 0;
    float cov = saturate(.5 + (inside ? 1 : -1) * length(d) * heat.w);
    float shade = saturate(dot(weights, float3(a.z, b.z, c.z)));
    core = lerp(core, hues[f].rgb * shade, cov / max(coverage + cov, 1e-6));
    coverage = saturate(coverage + cov);
    float lag = length(heat.xy);
    float2 dir = heat.xy / max(lag, .0001);
    float along = max(0, dot(d, dir));
    float2 spread = d - dir * along * (lag / (lag + heat.z));
    emission = max(emission, exp2(-dot(spread, spread) / (heat.z * heat.z)));
  }
  output.o_color = float4(core * coverage + float3(.55, .145, .014) * emission * (1 - coverage), coverage);
  return output;
}
