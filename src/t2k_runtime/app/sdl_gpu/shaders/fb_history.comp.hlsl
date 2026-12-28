// (MACOS.md) feedback_gpu.h's history program; MSL indices: inputs as sampler slots 0-1, the result after them
Texture2D<float4> historyTexture:register(t0);
Texture2D<float4> priorTexture:register(t1);
uint packed(float4 c){uint3 v=uint3(round(c.rgb*255));return (v.r<<16)|(v.g<<8)|v.b;}
uint historyAt(int2 at){return packed(historyTexture.Load(int3(at,0)));}
uint priorAt(int2 at){return packed(priorTexture.Load(int3(at,0)));}
RWTexture2D<uint> result : register(u2,space1);
cbuffer Transform : register(b0,space2) { float2 rotationScale; float2 shift; uint2 size; float fade; uint cellScale; int2 origin16; int2 column16; int2 row16; float phase; float unused; };
float4 weights(float t){
    float t2=t*t,t3=t2*t;
    return float4(-0.5*t+t2-0.5*t3,1-2.5*t2+1.5*t3,0.5*t+2*t2-1.5*t3,-0.5*t2+0.5*t3);
}
float3 rgb(uint p){return float3((p>>16)&255,(p>>8)&255,p&255);}
uint shaded(float3 colour){
    float peak=max(colour.r,max(colour.g,colour.b));
    uint3 v=uint3(round(colour*clamp(peak+fade,0.0,255.0)/max(peak,0.0001)));
    return (v.r<<16)|(v.g<<8)|v.b;
}
int2 mappedCell(int2 cell){
    return (origin16+cell.x*column16+cell.y*row16)>>16;
}
float2 patchPosition(float2 d){
    // Adjacent destination centres mapped to one source centre start together.
    // Interpolating their positions forms a shared, deforming patch boundary.
    int2 cell=int2(floor(d-.5));
    float2 f=frac(d-.5);
    return .5+lerp(lerp(float2(mappedCell(cell)),float2(mappedCell(cell+int2(1,0))),f.x),
                   lerp(float2(mappedCell(cell+int2(0,1))),float2(mappedCell(cell+1)),f.x),f.y);
}
[numthreads(8,8,1)] void main(uint3 id:SV_DispatchThreadID){
    if(any(id.xy>=size))return;
    float2 p=float2(id.xy)+0.5;
    float2 q=float2(rotationScale.x*p.x-rotationScale.y*p.y,rotationScale.y*p.x+rotationScale.x*p.y)+shift;
    if(cellScale && phase>=1){
        // Retail selects cells at integer destination coordinates. Keep their
        // subpixels intact as those same cells move again on subsequent passes.
        int2 cell=int2(id.xy/cellScale);
        int2 sourceCell=(origin16+cell.x*column16+cell.y*row16)>>16;
        int2 at=sourceCell*int(cellScale)+int2(id.xy%cellScale);
        if(any(at<0) || any(at>=int2(size))){result[id.xy]=priorAt(id.xy);return;}
        result[id.xy]=shaded(rgb(historyAt(at)));
        return;
    }
    if(cellScale){
        // Find the destination patch moving through p. Its smooth affine orbit
        // locates the patch; its integer ROM displacement carries the detail.
        float2 u=p/cellScale;
        float2 cx=column16/65536.0,cy=row16/65536.0;
        float2 ax=lerp(cx,float2(1,0),phase),ay=lerp(cy,float2(0,1),phase);
        float2 v=u-(1-phase)*origin16/65536.0;
        float det=ax.x*ay.y-ay.x*ax.y;
        float2 d=float2(ay.y*v.x-ay.x*v.y,ax.x*v.y-ax.y*v.x)/det;
        [unroll]for(int iteration=0;iteration<3;iteration++){
            float2 error=u-lerp(patchPosition(d),d,phase);
            d+=float2(ay.y*error.x-ay.x*error.y,ax.x*error.y-ax.y*error.x)/det;
        }
        int2 cell=int2(floor(d));
        int2 sourceCell=(origin16+cell.x*column16+cell.y*row16)>>16;
        q=p+phase*float(cellScale)*(sourceCell-cell);
    }
    if(any(q<0) || any(q>=float2(size))){result[id.xy]=priorAt(id.xy);return;}
    q-=0.5;
    int2 anchor=int2(floor(q));
    float4 wx=weights(frac(q.x)),wy=weights(frac(q.y));
    float3 sum=0,lo=255,hi=0;
    [unroll] for(int y=0;y<4;++y) [unroll] for(int x=0;x<4;++x){
        int2 at=clamp(anchor+int2(x-1,y-1),int2(0,0),int2(size)-1);
        float3 c=rgb(historyAt(at));
        sum+=c*(wx[x]*wy[y]);
        if(x>=1 && x<=2 && y>=1 && y<=2){lo=min(lo,c);hi=max(hi,c);}
    }
    float3 colour=clamp(sum,lo,hi);
    result[id.xy]=shaded(colour);
}
