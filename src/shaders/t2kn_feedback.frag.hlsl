// Native T2K on SDL's GPU renderer (t2kn_gpu.cpp): Frogacuda's feedback pass (app/feedback_gpu.h, his Direct3D 11
// compute shader, RESIDENT) as a fragment shader - one output pixel each. Melt-O-Vision, the title's history: the
// last picture through the inverse map z' = a*z + b, bicubic (clamped to the middle four), its brightness raised
// or lowered by `fade`; the cartridge-cell maps (title) move whole cells with their detail. Outside the source:
// the prior picture.
// His engine sends the title (and its cartridge-cell scenes) through this pass; the failfade melt, Game Over and
// the in-play scars run his CPU code at the Jaguar's resolution (the original's blocky smear, which t2k.exe's
// scar shader imitates with noise), so no melt of ours is added here.

Texture2D u_texture : register(t0, space2);   // the history (the picture being warped)
SamplerState u_sampler : register(s0, space2);
Texture2D prior : register(t1, space2);       // the destination's previous picture
SamplerState s1 : register(s1, space2);

cbuffer Transform : register(b0, space3) {
  float2 rotationScale;
  float2 shift;
  uint2 size;
  float fade;
  uint cellScale;
  int2 origin16;
  int2 column16;
  int2 row16;
  float phase;
  float unused;
};

struct PSInput {
  float4 v_color : TEXCOORD0;
  float2 v_uv : TEXCOORD1;
};

struct PSOutput {
  float4 o_color : SV_Target;
};

float3 HistoryAt(int2 at) { return round(u_texture.Load(int3(at, 0)).rgb * 255); }
float4 PriorAt(int2 at) { return float4(prior.Load(int3(at, 0)).rgb, 1); }

float4 weights(float t) {
  float t2 = t * t, t3 = t2 * t;
  return float4(-0.5 * t + t2 - 0.5 * t3, 1 - 2.5 * t2 + 1.5 * t3, 0.5 * t + 2 * t2 - 1.5 * t3, -0.5 * t2 + 0.5 * t3);
}
float4 Shaded(float3 colour) {
  float peak = max(colour.r, max(colour.g, colour.b));
  float3 v = round(colour * clamp(peak + fade, 0.0, 255.0) / max(peak, 0.0001));
  return float4(v / 255, 1);
}
int2 mappedCell(int2 cell) { return (origin16 + cell.x * column16 + cell.y * row16) >> 16; }
float2 patchPosition(float2 d) {
  int2 cell = int2(floor(d - .5));
  float2 f = frac(d - .5);
  return .5 + lerp(lerp(float2(mappedCell(cell)), float2(mappedCell(cell + int2(1, 0))), f.x),
                   lerp(float2(mappedCell(cell + int2(0, 1))), float2(mappedCell(cell + 1)), f.x), f.y);
}

float3 Bicubic(float2 q) {
  q -= 0.5;
  int2 anchor = int2(floor(q));
  float4 wx = weights(frac(q.x)), wy = weights(frac(q.y));
  float3 sum = 0, lo = 255, hi = 0;
  [unroll] for (int y = 0; y < 4; ++y) [unroll] for (int x = 0; x < 4; ++x) {
    int2 at = clamp(anchor + int2(x - 1, y - 1), int2(0, 0), int2(size) - 1);
    float3 c = HistoryAt(at);
    sum += c * (wx[x] * wy[y]);
    if (x >= 1 && x <= 2 && y >= 1 && y <= 2) { lo = min(lo, c); hi = max(hi, c); }
  }
  return clamp(sum, lo, hi);
}

PSOutput main(PSInput input) {
  PSOutput output;
  uint2 id = uint2(input.v_uv * float2(size));
  float2 p = float2(id) + 0.5;
  float2 q = float2(rotationScale.x * p.x - rotationScale.y * p.y, rotationScale.y * p.x + rotationScale.x * p.y) + shift;
  if (cellScale && phase >= 1) {
    int2 cell = int2(id / cellScale);
    int2 sourceCell = (origin16 + cell.x * column16 + cell.y * row16) >> 16;
    int2 at = sourceCell * int(cellScale) + int2(id % cellScale);
    if (any(at < 0) || any(at >= int2(size))) { output.o_color = PriorAt(id); return output; }
    output.o_color = Shaded(HistoryAt(at));
    return output;
  }
  if (cellScale) {
    float2 u = p / cellScale;
    float2 cx = column16 / 65536.0, cy = row16 / 65536.0;
    float2 ax = lerp(cx, float2(1, 0), phase), ay = lerp(cy, float2(0, 1), phase);
    float2 v = u - (1 - phase) * origin16 / 65536.0;
    float det = ax.x * ay.y - ay.x * ax.y;
    float2 d = float2(ay.y * v.x - ay.x * v.y, ax.x * v.y - ax.y * v.x) / det;
    [unroll] for (int iteration = 0; iteration < 3; iteration++) {
      float2 error = u - lerp(patchPosition(d), d, phase);
      d += float2(ay.y * error.x - ay.x * error.y, ax.x * error.y - ax.y * error.x) / det;
    }
    int2 cell = int2(floor(d));
    int2 sourceCell = (origin16 + cell.x * column16 + cell.y * row16) >> 16;
    q = p + phase * float(cellScale) * (sourceCell - cell);
  }
  if (any(q < 0) || any(q >= float2(size))) { output.o_color = PriorAt(id); return output; }
  float3 colour = Bicubic(q);
  output.o_color = Shaded(colour);
  return output;
}
