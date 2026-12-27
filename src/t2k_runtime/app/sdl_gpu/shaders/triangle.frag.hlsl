#include "common.hlsli"
float4 main(TriangleVertex p):SV_Target{return float4(p.c,1);}
