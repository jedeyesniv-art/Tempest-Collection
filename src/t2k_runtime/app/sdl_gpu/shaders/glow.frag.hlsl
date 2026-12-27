#include "material.hlsli"
float4 main(GlowVertex p):SV_Target{return float4(materialPixel(p).rgb,0);}
