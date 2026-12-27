// (collection) T2.5K: the light synth under the scanned picture (triangle_gpu.h draw_vlm)
Texture2D vlm:register(t0,space2);SamplerState s:register(s0,space2);
Texture2D game:register(t1,space2);
cbuffer Params:register(b0,space3){float4 k;float4 v;};
float4 main(float4 pos:SV_Position):SV_Target{
    float4 g=game.Load(int3(pos.xy,0));
    float light=max(g.r,max(g.g,g.b));
    float under=saturate(1-light*4);under*=under;
    float2 uv=pos.xy/k.yz;
    float p=k.w;   // eased on the CPU; < 0 = bulging out (the slam back)
    float2 d=uv-.5;
    float r=2*max(abs(d.x),abs(d.y));
    float3 c=vlm.Sample(s,uv).rgb;
    if(p!=0 && r>0){
        d*=pow(r,-.5*p);
        uv=.5+d;
        uint w,h;vlm.GetDimensions(w,h);
        float3 grain=vlm.Load(int3(clamp(int2(uv*float2(w,h)),0,int2(w,h)-1),0)).rgb;
        c=lerp(vlm.Sample(s,uv).rgb,grain,saturate(abs(p)*2));
    }
    return float4(g.rgb+c*k.x*under,g.a);
}
