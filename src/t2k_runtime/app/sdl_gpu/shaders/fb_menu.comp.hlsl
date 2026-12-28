// (MACOS.md) feedback_gpu.h's menu warp

Texture2D<uint> tex:register(t0);
Texture2D<uint> lines:register(t1);
RWTexture2D<uint> outImage:register(u2,space1);
cbuffer Menu:register(b0,space2){uint2 size;uint scale;uint rows;int origin;};
float4 weights(float t){
    float t2=t*t,t3=t2*t;
    return float4(-.5*t+t2-.5*t3,1-2.5*t2+1.5*t3,.5*t+2*t2-1.5*t3,-.5*t2+.5*t3);
}
[numthreads(8,8,1)] void main(uint3 id:SV_DispatchThreadID){
    if(any(id.xy>=size))return;
    float start=asfloat(lines[uint2(0,id.y)]),step=asfloat(lines[uint2(1,id.y)]);
    float2 uv=float2(start+(origin+(id.x+.5)/scale-.5)*step,asfloat(lines[uint2(2,id.y)]));
    int2 base=int2(floor(uv));
    float4 wx=weights(frac(uv.x)),wy=weights(frac(uv.y));
    float3 c=0,lo=255,hi=0;
    [unroll]for(int j=0;j<4;j++) [unroll]for(int i=0;i<4;i++){
        // Reflect each bicubic tap in source space so subpixel motion also
        // remains continuous when the scanline crosses a texture edge.
        int tap=(base.x+i-1)%640;
        if(tap<0)tap+=640;
        uint t=tex[int2(min(tap,639-tap),clamp(base.y+j-1,0,int(rows)-1))];
        float3 v=float3(t>>16,(t>>8)&255,t&255);
        c+=v*(wx[i]*wy[j]);
        if(i>=1 && i<=2 && j>=1 && j<=2){lo=min(lo,v);hi=max(hi,v);}
    }
    uint3 rgb=uint3(round(clamp(c,lo,hi)));
    outImage[id.xy]=(rgb.r<<16)|(rgb.g<<8)|rgb.b;
}
