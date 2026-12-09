#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "collection_crt.h"
#include "settings.h"
#ifdef _WIN32
#include "crt_programs.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <source_location>

namespace {
template<class T>using Ptr=Microsoft::WRL::ComPtr<T>;
void check(HRESULT result,std::source_location at=std::source_location::current()){if(FAILED(result))throw std::runtime_error("CRT graphics operation failed at line "+std::to_string(at.line())+" ("+std::to_string(result)+")");}
Ptr<ID3DBlob> compile(const char* source,const char* profile){
    Ptr<ID3DBlob> shader,error;
    auto hr=D3DCompile(source,strlen(source),nullptr,nullptr,nullptr,"main",profile,0,0,&shader,&error);
    if(FAILED(hr) && error)throw std::runtime_error(static_cast<const char*>(error->GetBufferPointer()));
    check(hr);return shader;
}
struct Surface{
    Ptr<ID3D11Texture2D> texture;
    Ptr<ID3D11ShaderResourceView> read;
    Ptr<ID3D11RenderTargetView> write;
    unsigned width=0,height=0;
};
struct Restore{
    ID3D11DeviceContext1* context;
    Ptr<ID3DDeviceContextState> previous;
    ~Restore(){context->SwapDeviceContextState(previous.Get(),nullptr);}
};
}
struct CollectionCrt::State{
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext1> ctx;
    Ptr<ID3DDeviceContextState> pipeline;
    Ptr<ID3D11VertexShader> vertex;
    Ptr<ID3D11PixelShader> crt,linear,trail,mix,downsample,remaster_halo,blit;
    Ptr<ID3D11Buffer> constants;
    Ptr<ID3D11SamplerState> sampler,nearest;
    Surface previous,current,mixed,output,mid,screen;
    std::array<Surface,6> levels;
    Surface resolved_picture,resolved_raster;
    Surface emission,raster_output,web_history,web_next,star_history,star_next,raster_mix;
    Ptr<ID3D11PixelShader> extract,compose,trail_feed;
    SDL_Texture* view=nullptr;
    Uint64 last=0;
    int last_mode=0;
    explicit State(ID3D11Device* display):device(display){
        Ptr<ID3D11Device1> d;check(device.As(&d));
        d->GetImmediateContext1(&ctx);
        const D3D_FEATURE_LEVEL fl=device->GetFeatureLevel();
        check(d->CreateDeviceContextState(device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED,&fl,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&pipeline));
        auto vs=compile(R"(struct P{float4 p:SV_Position;float4 c:TEXCOORD0;float2 uv:TEXCOORD1;};
            P main(uint i:SV_VertexID){P v;v.uv=float2((i<<1)&2,i&2);v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);v.c=1;return v;})","vs_5_0");
        check(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex));
        auto pixel=[&](const char* s,auto& out){auto b=compile(s,"ps_5_0");check(device->CreatePixelShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,&out));};
        pixel(crt_program,crt);pixel(glow_program,linear);pixel(psy_trail_program,trail);pixel(psy_mix_program,mix);
        pixel(R"(Texture2D src;SamplerState s;float4 main(float4 pos:SV_Position,float4 colour:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{return src.Sample(s,uv);})",blit);
        pixel(R"(Texture2D src;SamplerState s;cbuffer Size{float2 halfpixel;};
            float4 main(float4 pos:SV_Position,float4 colour:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{float2 h=halfpixel;
            return .25*(src.Sample(s,uv+h)+src.Sample(s,uv-h)+src.Sample(s,uv+h*float2(1,-1))+src.Sample(s,uv+h*float2(-1,1)));})",downsample);
        pixel(R"(Texture2D src;SamplerState s;cbuffer Size{float2 halfpixel;};
            float4 main(float4 pos:SV_Position,float4 colour:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
                return .25*src.Sample(s,uv-halfpixel);})",remaster_halo);
        pixel(R"(Texture2D full:register(t0),base:register(t1);SamplerState s;
            float4 main(float4 p:SV_Position,float4 c:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
            return float4(max(0,full.Sample(s,uv).rgb-base.Sample(s,uv).rgb),1);})",extract);
        pixel(R"(Texture2D photons:register(t0),ink:register(t1),web:register(t2),stars:register(t3);SamplerState s;cbuffer Channel{float channel;};
            float4 main(float4 p:SV_Position,float4 c:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
            float4 all=photons.Sample(s,uv),w=min(all,web.Sample(s,uv));float4 star=min(all-w,stars.Sample(s,uv));
            return channel==1?w:channel==2?star:max(all-w-star,ink.Sample(s,uv));})",trail_feed);
        pixel(R"(Texture2D tube:register(t0),light:register(t1),history:register(t2),ink:register(t3),webHistory:register(t4),starHistory:register(t5);SamplerState s;
            cbuffer Control{float gain,curvature;};
            float4 main(float4 p:SV_Position,float4 c:TEXCOORD0,float2 uv:TEXCOORD1):SV_Target{
            float3 raster=tube.Sample(s,uv).rgb;
            float2 d=uv-.5;uv=.5+d*(1+curvature*2*(dot(d,d)-.25));
            if(any(uv<0)||any(uv>1))return float4(raster,1);
            float3 fresh=light.Sample(s,uv).rgb;
            float3 residual=max(0,(history.Sample(s,uv).rgb+webHistory.Sample(s,uv).rgb+starHistory.Sample(s,uv).rgb)-max(fresh,ink.Sample(s,uv).rgb));
            float3 photons=fresh+gain*residual;
            // Scale channels together when bright light exceeds the display range.
            photons/=max(1,max(photons.r,max(photons.g,photons.b)));
            return float4(raster+photons*(1-raster),1);})",compose);
        D3D11_BUFFER_DESC b{};b.ByteWidth=96;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&b,nullptr,&constants));
        D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD=D3D11_FLOAT32_MAX;s.ComparisonFunc=D3D11_COMPARISON_NEVER;s.MaxAnisotropy=1;check(device->CreateSamplerState(&s,&sampler));
        s.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;check(device->CreateSamplerState(&s,&nearest));
    }
    ~State(){SDL_DestroyTexture(view);}
    void size(Surface& target,unsigned w,unsigned h,DXGI_FORMAT format=DXGI_FORMAT_R16G16B16A16_FLOAT){
        if(target.width==w && target.height==h)return;
        Surface next;D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=format;
        d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&d,nullptr,&next.texture));check(device->CreateShaderResourceView(next.texture.Get(),nullptr,&next.read));
        check(device->CreateRenderTargetView(next.texture.Get(),nullptr,&next.write));next.width=w;next.height=h;
        const float black[4]{};ctx->ClearRenderTargetView(next.write.Get(),black);target=std::move(next);
    }
    using Params=std::array<float,24>;
    void pass(Surface& dst,ID3D11PixelShader* shader,std::initializer_list<ID3D11ShaderResourceView*> inputs,const Params& p={}){
        D3D11_VIEWPORT vp{0,0,float(dst.width),float(dst.height),0,1};ctx->RSSetViewports(1,&vp);
        ctx->UpdateSubresource(constants.Get(),0,nullptr,p.data(),0,0);
        ctx->OMSetRenderTargets(1,dst.write.GetAddressOf(),nullptr);ctx->PSSetShader(shader,nullptr,0);
        ctx->PSSetShaderResources(0,UINT(inputs.size()),inputs.begin());ctx->Draw(3,0);
        ID3D11ShaderResourceView* none[6]{};ctx->PSSetShaderResources(0,6,none);ctx->OMSetRenderTargets(0,nullptr,nullptr);
    }
    SDL_Texture* draw(SDL_Renderer* renderer,ID3D11Texture2D* texture,ID3D11Texture2D* lights,int mode,int cols,int rows,bool light_layer,bool layered,ID3D11Texture2D* raster_texture,ID3D11Texture2D* web_texture,ID3D11Texture2D* star_texture,bool remaster){
        Restore restore{ctx.Get()};ctx->SwapDeviceContextState(pipeline.Get(),&restore.previous);
        Ptr<ID3D11ShaderResourceView> source,light;check(device->CreateShaderResourceView(texture,nullptr,&source));
        if(lights)check(device->CreateShaderResourceView(lights,nullptr,&light));
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->VSSetShader(vertex.Get(),nullptr,0);
        ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());ID3D11SamplerState* samplers[6];std::fill_n(samplers,6,sampler.Get());ctx->PSSetSamplers(0,6,samplers);
        auto num=[](const char* k,double d){return float(settings::Num(k,d));};
        auto* picture=source.Get();D3D11_TEXTURE2D_DESC td;texture->GetDesc(&td);
        SDL_FRect rect{};SDL_GetRenderLogicalPresentationRect(renderer,&rect);
        unsigned w=std::max(1,int(std::lround(rect.w))),h=std::max(1,int(std::lround(rect.h)));
        auto display_input=[&](ID3D11ShaderResourceView* input,ID3D11Texture2D* resource,Surface& target){
            D3D11_TEXTURE2D_DESC desc{};
            resource->GetDesc(&desc);
            if(mode!=2 || (desc.Width<=w && desc.Height<=h))return input;
            size(target,std::min(w,desc.Width),std::min(h,desc.Height));
            const float dx=desc.Width>target.width?.25f/target.width:0.f;
            const float dy=desc.Height>target.height?.25f/target.height:0.f;
            pass(target,downsample.Get(),{input},{dx,dy});
            return target.read.Get();
        };
        picture=display_input(picture,texture,resolved_picture);
        Ptr<ID3D11ShaderResourceView> raster,web,stars;
        if(layered){
            if(star_texture)check(device->CreateShaderResourceView(star_texture,nullptr,&stars));
            if(web_texture)check(device->CreateShaderResourceView(web_texture,nullptr,&web));
            if(raster_texture)check(device->CreateShaderResourceView(raster_texture,nullptr,&raster));
            auto* base=raster?display_input(raster.Get(),raster_texture,resolved_raster):picture;
            size(emission,std::min(w,td.Width),std::min(h,td.Height));
            pass(emission,extract.Get(),{picture,base});
            picture=base;
        }
        if(mode==2){
            if(!layered){
            size(screen,1280,800);
            if(td.Width<1280)ctx->PSSetSamplers(0,1,nearest.GetAddressOf());
            pass(screen,blit.Get(),{picture});
            ctx->PSSetSamplers(0,1,sampler.GetAddressOf());
            picture=screen.read.Get();
            }
            size(previous,1280,800);size(current,1280,800);size(mixed,1280,800);
            if(last_mode!=2){const float zero[4]{};ctx->ClearRenderTargetView(previous.write.Get(),zero);last=0;}
            auto now=SDL_GetTicksNS();float dt=last?float(std::min(.1,double(now-last)*1e-9)):.02f;last=now;
            float length=num("crt_psy_length",.4)*(layered?.25f:1.f),hue=num("crt_psy_hue",.66),turn=6.2831853f*num("crt_psy_cycle",0)*dt;
            Params p{std::exp(-num("crt_psy_zoom",.25)*dt),num("crt_psy_twist",0)*dt,length>0?std::exp2(-dt/length):0,num("crt_psy_threshold",.1)};
            auto chan=[](float h,float offset){return std::clamp(std::abs(std::fmod(h*6+offset,6.f)-3)-1,0.f,1.f);};
            p[4]=chan(hue,0);p[5]=chan(hue,4);p[6]=chan(hue,2);p[7]=1-std::pow(1-std::clamp(num("crt_psy_tint",.3)*(layered?.2f:1.f),0.f,.999f),50*dt);
            p[8]=std::cos(turn);p[9]=std::sin(turn);p[10]=1280.f/800*.92f;p[11]=num("crt_psy_gain",1);
            const float weights[]={.3f,.59f,.11f};float sum=p[4]+p[5]+p[6],squares=0,lum=0;
            for(int i=0;i<3;++i){squares+=p[4+i]*p[4+i];lum+=weights[i]*p[4+i];}
            const float ref=.3f*chan(.66f,0)+.59f*chan(.66f,4)+.11f*chan(.66f,2),spread=squares-sum*sum/3;
            for(int i=0;i<3;++i)p[12+i]=weights[i]+(spread>.0001f?(ref-lum)/spread:0)*(p[4+i]-sum/3);
            auto* feed=light_layer?light.Get():picture;
            if(layered){
                size(web_history,1280,800);size(web_next,1280,800);
                size(star_history,1280,800);size(star_next,1280,800);
                if(last_mode!=2){const float black[4]{};ctx->ClearRenderTargetView(web_history.write.Get(),black);ctx->ClearRenderTargetView(star_history.write.Get(),black);}
                pass(mixed,trail_feed.Get(),{emission.read.Get(),light.Get(),web.Get(),stars.Get()},{1});
                auto web_params=p;
                web_params[2]*=web_params[2]; // Half the half-life at any presentation interval.
                pass(web_next,trail.Get(),{web_history.read.Get(),mixed.read.Get()},web_params);
                std::swap(web_history,web_next);
                pass(mixed,trail_feed.Get(),{emission.read.Get(),light.Get(),web.Get(),stars.Get()},{2});
                auto star_params=p;
                star_params[2]=length>0?std::exp2(-dt/(2.5f*length)):0;
                pass(star_next,trail.Get(),{star_history.read.Get(),mixed.read.Get()},star_params);
                std::swap(star_history,star_next);
                pass(mixed,trail_feed.Get(),{emission.read.Get(),light.Get(),web.Get(),stars.Get()});feed=mixed.read.Get();
            }
            pass(current,trail.Get(),{previous.read.Get(),feed},p);
            if(layered)size(raster_mix,emission.width,emission.height);
            pass(layered?raster_mix:mixed,mix.Get(),{current.read.Get(),picture},{layered?0.f:num("crt_psy_trails",.9),num("crt_psy_bleed",.5)*10/1280,num("crt_psy_keep",1)});
            std::swap(previous,current);
            picture=layered?raster_mix.read.Get():mixed.read.Get();
        }
        last_mode=mode;
        if(w!=output.width || h!=output.height){
            SDL_DestroyTexture(view);view=nullptr;size(output,w,h,DXGI_FORMAT_B8G8R8A8_UNORM);
            auto props=SDL_CreateProperties();SDL_SetPointerProperty(props,SDL_PROP_TEXTURE_CREATE_D3D11_TEXTURE_POINTER,output.texture.Get());
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,SDL_PIXELFORMAT_ARGB8888);
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,w);SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,h);
            view=SDL_CreateTextureWithProperties(renderer,props);SDL_DestroyProperties(props);
            if(!view)throw std::runtime_error(SDL_GetError());SDL_SetTextureBlendMode(view,SDL_BLENDMODE_NONE);
        }
        constexpr unsigned widths[]={320,160,80,40,20,10},heights[]={200,100,50,25,13,7};
        float halation=num("crt_halation",.04)*(layered?.75f:1.f)*(mode==2?num("crt_psy_glow",4):1);
        if(halation>0){
            auto* input=picture;
            if(mode==2 || td.Width>=1280){size(mid,640,400);pass(mid,blit.Get(),{input});input=mid.read.Get();}
            auto* halo_filter=remaster?remaster_halo.Get():downsample.Get();
            for(unsigned i=0;i<6;++i){size(levels[i],widths[i],heights[i]);pass(levels[i],i?halo_filter:linear.Get(),{input},{.5f/widths[i],.5f/heights[i]});input=levels[i].read.Get();}
        }
        Params p{float(cols),float(rows),1.f/cols,1.f/rows,float(w),float(h),0,0,
            num("crt_scanlines",.45),num("crt_beam_min",.35),num("crt_beam_max",1),num("crt_blur",.4),
            num("crt_mask",.35),num("crt_mask_bleed",.5),halation,num("crt_halation_size",.98),
            num("crt_curvature",.02),0,num("crt_overflow",.85),num("crt_brightness",.01),
            num("crt_saturation",.95)*(mode==2?num("crt_psy_saturation",1.3):1),num("crt_contrast",.35),num("crt_temperature",.3),
            float(mode==2 || td.Width!=unsigned(cols) || td.Height!=unsigned(rows))};
        if(layered)size(raster_output,w,h);
        pass(layered?raster_output:output,crt.Get(),{picture,levels[1].read.Get(),levels[2].read.Get(),levels[3].read.Get(),levels[4].read.Get(),levels[5].read.Get()},p);
        if(layered)pass(output,compose.Get(),{raster_output.read.Get(),emission.read.Get(),previous.read.Get(),light.Get(),web_history.read.Get(),star_history.read.Get()},
                        {.4f*num("crt_psy_trails",.9),num("crt_curvature",.02)});
        return view;
    }
};
#else
struct CollectionCrt::State{};
#endif
CollectionCrt::CollectionCrt()=default;
CollectionCrt::~CollectionCrt()=default;
void CollectionCrt::reset(){state.reset();}
SDL_Texture* CollectionCrt::filter(SDL_Renderer* renderer,SDL_Texture* image,ID3D11Texture2D* lights,int mode,int columns,int rows,bool light_layer,bool layered,ID3D11Texture2D* raster_texture,ID3D11Texture2D* web_texture,ID3D11Texture2D* star_texture,bool remaster){
#ifdef _WIN32
    if(!mode){if(state)state->last_mode=0;return image;}
    auto* texture=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(SDL_GetTextureProperties(image),SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
    if(texture){
        if(!SDL_FlushRenderer(renderer))throw std::runtime_error(SDL_GetError());
        if(!state){Ptr<ID3D11Device> device;texture->GetDevice(&device);state=std::make_unique<State>(device.Get());}
        return state->draw(renderer,texture,lights,mode,columns,rows,light_layer,layered,raster_texture,web_texture,star_texture,remaster);
    }
#endif
    return image;
}




