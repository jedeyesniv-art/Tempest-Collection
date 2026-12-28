// (MACOS.md) collection_crt.cpp: the light a layered picture adds over its raster
Texture2D full:register(t0);Texture2D base:register(t1);SamplerState s:register(s0);
float4 main(float4 p:SV_Position,float4 c:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
    return float4(max(0,full.Sample(s,uv).rgb-base.Sample(s,uv).rgb),1);}
