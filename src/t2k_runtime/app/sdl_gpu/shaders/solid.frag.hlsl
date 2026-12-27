#include "material.hlsli"
float4 main(GlowVertex p):SV_Target{return materialPixel(p);}
