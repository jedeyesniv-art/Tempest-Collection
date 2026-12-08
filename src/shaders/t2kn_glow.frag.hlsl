// Native T2K on SDL's GPU renderer (t2kn_gpu.cpp): Frogacuda's photon light (TriangleGpu::init_glow, his Direct3D 11)
// for stars, particles and vector beams, additive. His light profile is a baked atlas in texel space: a 256-square
// star (0..255), a 512 x 1024 half-cap (256..767) and one column for the beam's cross-section (768); here the same
// profile is computed from the same texel coordinates (no atlas).
// Vertex colour: rgb = the hue (0..1 of 255), a = the shade (0..1 of 255). uv: atlas texel coordinates.

Texture2D u_texture : register(t0, space2);   // (a white texel: SDL's textured vertex path, uv passed through)
SamplerState u_sampler : register(s0, space2);

struct PSInput {
  float4 v_color : TEXCOORD0;
  float2 v_uv : TEXCOORD1;
};

struct PSOutput {
  float4 o_color : SV_Target;
};

// photon_field.h beam_intensity: the enhanced distance shader's two-lobe profile, in bins of 1/64 squared radius.
float Lobes(float r2) {
  if (r2 >= 16.0) return 0.0;
  r2 = floor(r2 * 64.0) / 64.0;
  return 0.87 * exp2(-4.0 * r2) + 0.13 * exp(-0.4 * r2);
}

PSOutput main(PSInput input) {
  PSOutput output;
  float2 uv = input.v_uv;
  float light;
  if (uv.x < 256.0) {   // star: the atlas texel (x, y) holds round(255 * lobes(((x - 127.5) / 32)^2 + ...)) / 255
    float2 t = (floor(uv) - 127.5) / 32.0;
    light = round(255.0 * Lobes(dot(t, t))) / 255.0;
  } else {
    // half-cap (u from the join) or the body's cross-section (u = 0), v across the beam; his sampler is linear
    float x = uv.x >= 768.0 ? 768.5 : clamp(uv.x, 256.5, 767.5);
    float u = x >= 768.0 ? 0.0 : (x - 256.0) / 128.0;
    float v = (uv.y - 512.0) / 128.0;
    light = Lobes(u * u + v * v);
  }
  float shade = input.v_color.a * 255.0;
  float value = floor(light * shade + 0.5);
  float3 hue = input.v_color.rgb * 255.0;
  output.o_color = float4(floor(hue * value / 255.0 + 0.00001) / 255.0, 0.0);
  return output;
}
