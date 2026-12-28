// (MACOS.md) collection_crt.cpp: the layered CRT++ picture, the trails' light over the tube's raster
Texture2D tube:register(t0);Texture2D light:register(t1);Texture2D history:register(t2);Texture2D ink:register(t3);
Texture2D webHistory:register(t4);Texture2D starHistory:register(t5);SamplerState s:register(s0);
cbuffer Control:register(b0){float gain,curvature;};
float4 main(float4 p:SV_Position,float4 c:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
    float3 raster=tube.Sample(s,uv).rgb;
    float2 d=uv-.5;uv=.5+d*(1+curvature*2*(dot(d,d)-.25));
    if(any(uv<0)||any(uv>1))return float4(raster,1);
    float3 fresh=light.Sample(s,uv).rgb;
    float3 residual=max(0,(history.Sample(s,uv).rgb+webHistory.Sample(s,uv).rgb+starHistory.Sample(s,uv).rgb)-max(fresh,ink.Sample(s,uv).rgb));
    float3 photons=fresh+gain*residual;
    // Scale channels together when bright light exceeds the display range.
    photons/=max(1,max(photons.r,max(photons.g,photons.b)));
    return float4(raster+photons*(1-raster),1);}
