#include "common.hlsli"
Texture2D<float4> art:register(t0,space2);SamplerState smoothArt:register(s0,space2);
float4 main(ShotVertex p):SV_Target{return art.Sample(smoothArt,p.uv);}
