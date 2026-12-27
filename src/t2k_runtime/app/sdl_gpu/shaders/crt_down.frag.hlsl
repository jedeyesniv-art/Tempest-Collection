// (MACOS.md) collection_crt.cpp: a glow level, a quarter of the one above shifted half a pixel
Texture2D src:register(t0);SamplerState s:register(s0);cbuffer Size:register(b0){float2 halfpixel;};
float4 main(float4 pos:SV_Position,float4 colour:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
    return .25*src.Sample(s,uv-halfpixel);}
