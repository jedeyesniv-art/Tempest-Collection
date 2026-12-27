Texture2D<uint> mask:register(t0,space2);
float4 main(float4 p:SV_Position):SV_Target{
    uint s=mask.Load(int3(0,280,0));uint2 cell=uint2(p.xy)/s;cell.x-=mask.Load(int3(1,280,0));if(!mask.Load(int3(cell,0)))discard;return 0;
}
