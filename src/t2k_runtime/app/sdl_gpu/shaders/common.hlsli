// SDL GPU's layout (MACOS.md "Enhanced / Remaster on SDL_GPU"): fragment textures tN / samplers sN in space2 (a texture
// and its sampler share N), fragment constants b0 in space3, vertex constants b0 in space1.
struct TriangleVertex {float4 p:SV_Position;centroid float3 c:TEXCOORD0;};
struct GlowVertex {float4 p:SV_Position;float2 uv:TEXCOORD0;float4 colour:TEXCOORD1;nointerpolation uint region:TEXCOORD2;};
struct ShotVertex {float4 pos:SV_Position;float2 uv:TEXCOORD0;};
