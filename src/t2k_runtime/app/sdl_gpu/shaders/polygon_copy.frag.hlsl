// (the multisampled faces are resolved by the render pass: SDL GPU can't read a multisampled texture)
Texture2D faces:register(t0,space2);cbuffer Scale:register(b0,space3){float2 ratio;};
float4 main(float4 p:SV_Position):SV_Target{return faces.Load(int3(uint2(p.xy*ratio),0));}
