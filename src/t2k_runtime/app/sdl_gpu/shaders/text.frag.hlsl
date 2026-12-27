// where.y = the target page's scale (a light page is drawn smaller: light_scale)
Texture2D<float4> ink:register(t0,space2);
cbuffer Where:register(b0,space3){int4 where;};
float4 main(float4 pos:SV_Position):SV_Target{
    float4 c=ink.Load(int3(uint2(pos.xy)/uint(where.y),0));if(c.a==0)discard;return c;
}
