// (MACOS.md) feedback_gpu.h's logo program

Texture2D<uint> logo:register(t0);RWTexture2D<uint> image:register(u1,space1);
cbuffer Params:register(b0,space2){int2 origin;uint2 end;float2 topLeft;float2 spacing;uint2 logoSize;};
float3 rgb(uint p){return float3((p>>16)&255,(p>>8)&255,p&255);}
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){
    uint2 p=origin+id.xy;if(any(p>=end))return;
    float2 uv=(float2(p)+.5-topLeft)/spacing-.5;int2 base=int2(floor(uv));
    float2 f=frac(uv);float3 sum=0;float alpha=0;
    [unroll]for(int j=0;j<2;j++)[unroll]for(int i=0;i<2;i++){
        int2 at=base+int2(i,j);if(any(at<0)||any(at>=int2(logoSize)))continue;
        uint c=logo.Load(int3(at,0));if(!c)continue;
        float weight=(i?f.x:1-f.x)*(j?f.y:1-f.y);sum+=weight*rgb(c);alpha+=weight;
    }
    uint3 colour=uint3(floor(sum+(1-alpha)*rgb(image[p])+.5));
    image[p]=(colour.r<<16)|(colour.g<<8)|colour.b;
}
