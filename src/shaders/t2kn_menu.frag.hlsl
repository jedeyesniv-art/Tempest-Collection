// Native T2K on SDL's GPU renderer (t2kn_gpu.cpp): Frogacuda's menu warp (app/feedback_gpu.h menu_warp, his
// Direct3D 11 compute shader) as a fragment shader: each output line samples the 320 x 240 menu picture along its
// own line (start, step, v - the game's wave), bicubic, mirrored at the texture's edges. The lines come as a
// 3-texel-wide ARGB8888 texture holding the floats' bits.

Texture2D u_texture : register(t0, space2);   // the menu picture, 320 x 240
SamplerState u_sampler : register(s0, space2);
Texture2D lines : register(t1, space2);       // 3 x height: start, step, v (float bits)
SamplerState s1 : register(s1, space2);

cbuffer Menu : register(b0, space3) {
  uint2 size;
  uint scale;
  uint rows;
  int origin;
};

struct PSInput {
  float4 v_color : TEXCOORD0;
  float2 v_uv : TEXCOORD1;
};

struct PSOutput {
  float4 o_color : SV_Target;
};

uint Word(float4 t) {
  uint4 b = uint4(round(t * 255.0));
  return (b.a << 24) | (b.r << 16) | (b.g << 8) | b.b;
}
float LineValue(uint i, uint y) { return asfloat(Word(lines.Load(int3(i, y, 0)))); }
float4 weights(float t) {
  float t2 = t * t, t3 = t2 * t;
  return float4(-.5 * t + t2 - .5 * t3, 1 - 2.5 * t2 + 1.5 * t3, .5 * t + 2 * t2 - 1.5 * t3, -.5 * t2 + .5 * t3);
}

PSOutput main(PSInput input) {
  PSOutput output;
  uint2 id = uint2(input.v_uv * float2(size));
  float start = LineValue(0, id.y), step = LineValue(1, id.y);
  float2 uv = float2(start + (origin + (id.x + .5) / scale - .5) * step, LineValue(2, id.y));
  int2 base = int2(floor(uv));
  float4 wx = weights(frac(uv.x)), wy = weights(frac(uv.y));
  float3 c = 0, lo = 255, hi = 0;
  [unroll] for (int j = 0; j < 4; j++) [unroll] for (int i = 0; i < 4; i++) {
    int tap = (base.x + i - 1) % 640;
    if (tap < 0) tap += 640;
    float3 v = round(u_texture.Load(int3(min(tap, 639 - tap), clamp(base.y + j - 1, 0, int(rows) - 1), 0)).rgb * 255);
    c += v * (wx[i] * wy[j]);
    if (i >= 1 && i <= 2 && j >= 1 && j <= 2) { lo = min(lo, v); hi = max(hi, v); }
  }
  output.o_color = float4(round(clamp(c, lo, hi)) / 255, 1);
  return output;
}
