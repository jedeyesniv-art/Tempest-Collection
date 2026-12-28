#include "common.hlsli"
cbuffer Bounds:register(b0,space1){float4 rect;};
ShotVertex main(uint id:SV_VertexID){ShotVertex p;p.uv=float2(id&1,id>>1);p.pos=float4(rect.xy+p.uv*rect.zw,0,1);return p;}
