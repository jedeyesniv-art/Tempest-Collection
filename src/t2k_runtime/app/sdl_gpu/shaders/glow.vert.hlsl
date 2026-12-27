#include "common.hlsli"
struct V{float2 p:TEXCOORD0;float2 uv:TEXCOORD1;float4 colour:TEXCOORD2;};
GlowVertex main(V v){GlowVertex o;o.p=float4(v.p,0,1);o.uv=v.uv;o.colour=v.colour;
    o.region=v.uv.x<256?0:(v.uv.x<768?1:2);return o;}
