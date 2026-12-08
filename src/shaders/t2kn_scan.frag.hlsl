// Native T2K on SDL's GPU renderer (t2kn_gpu.cpp): Frogacuda's scanout (TriangleGpu::scan_pages, his Direct3D 11),
// the picture built cell by cell from the cartridge's own pixels, CPU detail blocks and the hi-res pages.
// The map (NativeBuffers::scan_gpu): two 32-bit words a record, stored here as two ARGB8888 texels (exact) in the
// primary texture, `width` records a row. Pages t1..t3 (framebuffers 0..2), side pages t4..t9. Text is already in
// the pages (t2kn_gpu flattens it), so his ink layers are not needed.
// opts.x = 1: the light pass (step 3, layers) - the pages bound are the light layers (vectors, stars, particles,
// glows) and nothing else shows: no cartridge pixels, no CPU blocks.

Texture2D u_texture : register(t0, space2);   // the map
SamplerState u_sampler : register(s0, space2);
Texture2D page_a : register(t1, space2);
SamplerState s1 : register(s1, space2);
Texture2D page_b : register(t2, space2);
SamplerState s2 : register(s2, space2);
Texture2D page_c : register(t3, space2);
SamplerState s3 : register(s3, space2);
Texture2D side_0 : register(t4, space2);
SamplerState s4 : register(s4, space2);
Texture2D side_1 : register(t5, space2);
SamplerState s5 : register(s5, space2);
Texture2D side_2 : register(t6, space2);
SamplerState s6 : register(s6, space2);
Texture2D side_3 : register(t7, space2);
SamplerState s7 : register(s7, space2);
Texture2D side_4 : register(t8, space2);
SamplerState s8 : register(s8, space2);
Texture2D side_5 : register(t9, space2);
SamplerState s9 : register(s9, space2);

cbuffer Params : register(b0, space3) {
  uint4 info;   // x: scale, y: map records a row (the picture's width in cells), z: picture width in pixels, w: height
  uint4 opts;   // x: 1 = the light pass
};

struct PSInput {
  float4 v_color : TEXCOORD0;
  float2 v_uv : TEXCOORD1;
};

struct PSOutput {
  float4 o_color : SV_Target;
};

uint Word(float4 t) {   // an ARGB8888 texel back to its 32-bit value
  uint4 b = uint4(round(t * 255.0));
  return (b.a << 24) | (b.r << 16) | (b.g << 8) | b.b;
}
uint2 RecordAt(uint i) {
  uint w = info.y;
  int2 at = int2((i % w) * 2, i / w);
  return uint2(Word(u_texture.Load(int3(at, 0))), Word(u_texture.Load(int3(at + int2(1, 0), 0))));
}
float3 Rgb24(uint rgb) { return float3(rgb >> 16, (rgb >> 8) & 255, rgb & 255) / 255.0; }

float4 Page(uint page, int3 at) {
  if (page == 1) return page_a.Load(at);
  if (page == 2) return page_b.Load(at);
  return page_c.Load(at);
}
float4 Side(uint side, int3 at) {
  if (side == 0) return side_0.Load(at);
  if (side == 1) return side_1.Load(at);
  if (side == 2) return side_2.Load(at);
  if (side == 3) return side_3.Load(at);
  if (side == 4) return side_4.Load(at);
  return side_5.Load(at);
}

float4 Layer(uint2 m, uint2 sub, uint scale) {
  const bool light = opts.x != 0;
  float3 base = light ? float3(0, 0, 0) : Rgb24(m.x);
  if (m.y & 0x40000000u) sub.x = scale - 1 - sub.x;
  if (m.y & 0x18000000u) {
    uint k = sub.y * scale + sub.x;
    uint block = (m.y & 0x08000000u) ? m.x : (m.y & 0xfffffff);
    uint2 packed = RecordAt(block + (k >> 1));
    if (light) {
      if (m.y & 0x10000000u) return float4(0, 0, 0, 1);
    } else {
      base = Rgb24((k & 1) ? packed.y : packed.x);
      if (m.y & 0x10000000u) return float4(base, 1);
    }
  }
  uint token = m.y, page = (token >> 20) & 3, index = token & 0xfffff;
  if (token & 0x04000000u) {
    int3 pos = int3(uint2(index % 384, index / 384) * scale + sub, 0);
    float4 v = Side((token >> 20) & 7, pos);
    return float4(v.rgb + base * (1 - v.a), 1);
  }
  if (page == 0) return float4(base, 1);
  int3 at = int3(uint2(index % 384, index / 384) * scale + sub, 0);
  float4 over = Page(page, at);
  return float4(over.rgb + base * (1 - over.a), 1);
}

PSOutput main(PSInput input) {
  PSOutput output;
  uint scale = info.x;
  uint2 pos = uint2(input.v_uv * float2(info.zw));
  uint2 sub = pos % scale;
  uint2 cell = pos / scale;
  uint2 m = RecordAt(cell.y * info.y + cell.x);
  // a layered cell: {under, over}; under may be layered again (see-through objects over each other, at most 4)
  [loop] for (uint d = 0; d < 4 && (m.y & 0x20000000u); ++d) {
    uint index = m.y & 0x1fffffff;
    float4 top = Layer(RecordAt(index + 1), sub, scale);
    if (any(top.rgb > 0)) { output.o_color = top; return output; }
    m = RecordAt(index);
  }
  output.o_color = Layer(m, sub, scale);
  return output;
}
