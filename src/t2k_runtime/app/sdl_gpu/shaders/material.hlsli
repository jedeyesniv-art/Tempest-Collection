#include "common.hlsli"
Texture2D<float> profile:register(t0,space2);
SamplerState beamFilter:register(s0,space2);
float4 materialPixel(GlowVertex p){
    float light;
    if(p.region==0 || p.region==3){
        const int base=p.region==3?256:0;
        light=profile.Load(int3(clamp(int2(p.uv),int2(0,base),int2(255,base+255)),0));
    }
    else {
        float x=p.region==2?768.5:clamp(p.uv.x,256.5,767.5);
        light=profile.SampleLevel(beamFilter,float2(x/769,p.uv.y/1024),0);
    }
    float value=floor(light*p.colour.x+.5);
    return float4(floor(p.colour.yzw*value/255+.00001)/255,light);
}
