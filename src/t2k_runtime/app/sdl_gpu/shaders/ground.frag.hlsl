Texture2D<uint2> art:register(t0,space2);
cbuffer Rows:register(b0,space3){int4 lines[128];uint scale;uint height;uint top;uint smoothGround;uint4 hues[64];int origin;};
float3 groundColour(int2 cell,int light){
    uint2 texel=art.Load(int3(clamp(cell,int2(0,0),int2(319,127)),0));
    uint hue=hues[texel.x/4][texel.x%4];
    uint v=clamp(int(texel.y)+light,0,255);
    return (uint3(hue>>16,(hue>>8)&255,hue&255)*v/255)/255.;
}
float4 main(float4 p:SV_Position):SV_Target{
    float x=p.x/scale-.5+origin,y=top?p.y/scale-.5:height-.5-p.y/scale;
    uint rowIndex=clamp(int(floor(y+.5)),0,127);int4 r=lines[rowIndex];if(r.w==256)discard;
    int phase=r.z&0xffffff;
    float2 uv;
    if(scale==1){
        int fixedX=asint(asuint(r.x)+asuint(int(x))*asuint(r.y));
        int sx=fixedX>>16;if(sx<0 || sx>=320)discard;
        return float4(groundColour(int2(sx,abs(phase-8388607)>>16),r.w),1);
    }else{
        uint other=clamp(int(rowIndex)+(y<rowIndex?-1:1),0,127);int4 n=lines[other];
        float t=n.w==256?0:abs(y-rowIndex)*(128.-other)/(128.-y);
        int delta=asint(asuint(n.z)-asuint(r.z));
        float row=frac((phase+t*delta)/16777216.)*16777216.;
        uv=float2(lerp(float(r.x),float(n.x),t)+x*lerp(float(r.y),float(n.y),t),abs(row-8388607.))/65536.;
    }
    if(uv.x<0 || uv.x>=320)discard;
    if(!smoothGround)return float4(groundColour(int2(uv),r.w),1);
    float2 centered=uv-.5;
    int2 i=int2(floor(centered));float2 f=frac(centered);
    return float4(lerp(lerp(groundColour(i,r.w),groundColour(i+int2(1,0),r.w),f.x),
                       lerp(groundColour(i+int2(0,1),r.w),groundColour(i+1,r.w),f.x),f.y),1);
}
