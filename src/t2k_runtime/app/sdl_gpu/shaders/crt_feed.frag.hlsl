// (MACOS.md) collection_crt.cpp: the trails' feed by layer (channel 1 = web, 2 = stars, else the rest)
Texture2D photons:register(t0);Texture2D ink:register(t1);Texture2D web:register(t2);Texture2D stars:register(t3);
SamplerState s:register(s0);cbuffer Channel:register(b0){float channel;};
float4 main(float4 p:SV_Position,float4 c:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
    float4 all=photons.Sample(s,uv),w=min(all,web.Sample(s,uv));float4 star=min(all-w,stars.Sample(s,uv));
    return channel==1?w:channel==2?star:max(all-w-star,ink.Sample(s,uv));}
