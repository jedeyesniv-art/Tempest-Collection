#include "common.hlsli"
struct V {float2 p:TEXCOORD0;float3 c:TEXCOORD1;};
TriangleVertex main(V v){TriangleVertex o;o.p=float4(v.p,0,1);o.c=v.c;return o;}
