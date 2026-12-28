#include "common.hlsli"
cbuffer PhotonTransform:register(b0,space1){float2 extent;float2 origin;float horizontal;float reach;};
struct Photon{float2 centre:TEXCOORD0;float weight:TEXCOORD1;uint tint:TEXCOORD2;};
// (collection) reach < 1: a particle's square covers only that fraction of its 256-texel block, with the same texels
// where it does (triangle_gpu.h). Stars (weight < 0) keep it all.
GlowVertex main(Photon instance,uint id:SV_VertexID){
    float2 corner=float2(id&1,id>>1);
    float k=instance.weight<0?1:reach;
    float2 radius=4*abs(instance.weight)*k*float2(horizontal,1);
    GlowVertex o;o.p=float4((instance.centre+(2*corner-1)*radius)*extent+origin,0,1);
    o.uv=127.9995+(2*corner-1)*127.9995*k+float2(0,instance.weight<0?256:0);o.region=instance.weight<0?3:0;
    uint c=instance.tint;o.colour=float4(c>>24,(c>>16)&255,(c>>8)&255,c&255);
    return o;
}
