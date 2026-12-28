// (MACOS.md) triangle_gpu.h store_page: a feedback result (packed 0x00RRGGBB) written into a page
Texture2D<uint> tex:register(t0,space2);
cbuffer Window:register(b0,space3){int4 offset;};
float4 main(float4 pos:SV_Position):SV_Target{uint c=tex.Load(int3(int2(pos.xy)+offset.xy,0));return float4(float3(c>>16,(c>>8)&255,c&255)/255,1);}
