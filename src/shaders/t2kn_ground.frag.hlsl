// Native T2K on SDL's GPU renderer (t2kn_gpu.cpp): Frogacuda's bonus-round ground plane (app/triangle_gpu.h
// ground_plane, his Direct3D 11 pixel shader): the plane's art through the game's per-row mapping, rows blended at
// higher scales. Drawn over the plane's 128 rows; uv = page pixel coordinates (his SV_Position). The art (320 x 129,
// two bytes a texel: hue index, intensity) comes as an ARGB8888 texture: red = the first byte, green = the second.

Texture2D u_texture : register(t0, space2);
SamplerState u_sampler : register(s0, space2);

cbuffer Rows : register(b0, space3) {
  int4 lines[128];   // x, step, row, light (256 = outside the plane)
  uint scale;
  uint height;
  uint top;
  uint unused;
  uint4 hues[64];    // 256 hues, 0x00RRGGBB
};

struct PSInput {
  float4 v_color : TEXCOORD0;
  float2 v_uv : TEXCOORD1;
};

struct PSOutput {
  float4 o_color : SV_Target;
};

PSOutput main(PSInput input) {
  PSOutput output;
  float2 pos = input.v_uv;
  float x = pos.x / scale - .5, y = top ? pos.y / scale - .5 : height - .5 - pos.y / scale;
  uint rowIndex = clamp(int(floor(y + .5)), 0, 127);
  int4 r = lines[rowIndex];
  if (r.w == 256) discard;
  int sx, sy;
  if (scale == 1) {
    sx = (asint(asuint(r.x) + uint(x) * asuint(r.y))) >> 16;
    sy = (max(r.z, 8388607) - min(r.z, 8388607)) >> 16;
  } else {
    uint other = clamp(int(rowIndex) + (y < rowIndex ? -1 : 1), 0, 127);
    int4 n = lines[other];
    float t = n.w == 256 ? 0 : abs(y - rowIndex);
    sx = int(floor((lerp(float(r.x), float(n.x), t) + x * lerp(float(r.y), float(n.y), t)) / 65536));
    int delta = ((n.z - r.z + 0x800000) & 0xffffff) - 0x800000;
    float row = frac((r.z + t * delta) / 16777216.) * 16777216.;
    sy = int(abs(row - 8388607.) / 65536);
  }
  if (sx < 0 || sx >= 320) discard;
  uint2 texel = uint2(round(u_texture.Load(int3(sx, sy, 0)).rg * 255));
  uint v = clamp(int(texel.y) + r.w, 0, 255);
  uint hue = hues[texel.x / 4][texel.x % 4];
  output.o_color = float4((uint3(hue >> 16, (hue >> 8) & 255, hue & 255) * v / 255) / 255., 1);
  return output;
}
