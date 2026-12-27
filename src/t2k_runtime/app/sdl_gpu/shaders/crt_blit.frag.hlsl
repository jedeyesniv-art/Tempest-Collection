// (MACOS.md) collection_crt.cpp's inline programs: a plain copy
Texture2D src:register(t0);SamplerState s:register(s0);
float4 main(float4 pos:SV_Position,float4 colour:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{return src.Sample(s,uv);}
