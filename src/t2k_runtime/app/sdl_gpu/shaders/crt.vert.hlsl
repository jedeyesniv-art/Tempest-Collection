// (MACOS.md) collection_crt.cpp's full-screen triangle, with the outputs its pixel shaders read (TEXCOORD0 / 1)
struct P{float4 p:SV_Position;float4 c:TEXCOORD0;float2 uv:TEXCOORD1;};
P main(uint i:SV_VertexID){P v;v.uv=float2((i<<1)&2,i&2);v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);v.c=1;return v;}
