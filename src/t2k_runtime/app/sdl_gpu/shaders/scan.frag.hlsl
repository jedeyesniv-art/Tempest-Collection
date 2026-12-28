Texture2D<uint2> mapping:register(t0,space2);
Texture2D<float4> a:register(t1,space2);
Texture2D<float4> b:register(t2,space2);
Texture2D<float4> c:register(t3,space2);
Texture2D<float4> inkA:register(t4,space2);
Texture2D<float4> inkB:register(t5,space2);
Texture2D<float4> inkC:register(t6,space2);

uint2 recordAt(uint i,uint w){return mapping.Load(int3(i%w,i/w,0));}
float3 rgb24(uint rgb){return float3(rgb>>16,(rgb>>8)&255,rgb&255)/255.;}
float4 layer(uint2 m,uint2 sub,uint scale,uint inkPages,uint w){
    bool lights=(inkPages&0x80000000u)!=0;
    bool scoreArt=(m.y&0x02000000u) && (inkPages&0x40000000u);
    float3 base=lights && !scoreArt?0:rgb24(m.x);
    if(m.y&0x40000000u)sub.x=scale-1-sub.x;
    if(m.y&0x18000000u){
        uint k=sub.y*scale+sub.x;
        uint block=(m.y&0x08000000u)?m.x:(m.y&0xfffffff);
        uint2 packed=recordAt(block+(k>>1),w);
        if(!lights || scoreArt)base=rgb24((k&1)?packed.y:packed.x);
        if(m.y&0x10000000u)return float4(base,1);
    }
    uint token=m.y,page=(token>>20)&3,index=token&0xfffff;
    int col=int(index%384);
    if(token&0x04000000u){
        uint side=(token>>20)&7;
        page=1+side/2;
        col+=side%2?192:-192;
    }
    if(page==0)return float4(base,1);
    int pad=int((inkPages>>(4+8*(page-1)))&255);
    if(col < -pad || col >= 384+pad)return float4(base,1);
    int3 native=int3(col+pad,index/384,0);
    if(inkPages & (1u<<page)){
        float4 ink=page==1?inkA.Load(native):page==2?inkB.Load(native):inkC.Load(native);
        if(ink.a>0)return lights && !(inkPages&0x40000000u)?float4(0,0,0,1):ink;
    }
    int3 at=int3(native.xy*scale+sub,0);
    float4 over=page==1?a.Load(at):page==2?b.Load(at):c.Load(at);
    return float4(over.rgb+base*(1-over.a),1);
}
float4 main(float4 p:SV_Position):SV_Target{
    uint w,h;mapping.GetDimensions(w,h);
    uint2 info=mapping.Load(int3(0,h-1,0));
    uint2 pos=uint2(p.xy),sub=pos%info.x;
    uint2 m=mapping.Load(int3(pos/info.x,0));
    [loop]for(uint depth=0;depth<4 && (m.y&0x20000000u);++depth){
        uint index=m.y&0x1fffffff;
        float4 top=layer(recordAt(index+1,w),sub,info.x,info.y,w);
        if(any(top.rgb>0))return top;
        m=recordAt(index,w);
    }
    return layer(m,sub,info.x,info.y,w);
}
