#pragma once
// Native T2K's CRT on SDL GPU (MACOS.md): collection_crt.cpp's passes (CRT+, CRT++ trails, Enhanced's layered CRT++),
// the same programs (app/collection/shaders + its inline ones, built by tools/build_t2k_gpu_shaders.py) on the
// renderer's device and work queue (triangle_sdl_gpu.h). Its picture is handed to the window's renderer as an
// SDL_Texture on our texture, and the work submitted before the renderer's.
#ifndef _WIN32
#include "triangle_sdl_gpu.h"
#include "crt_menu.h"
#include "settings.h"
#include <unordered_map>

namespace t2k_desktop {
class CrtSdlGpu {
public:
    using Image=GpuImage;
    float zoom=1;      // the picture's height / the presentation's (CollectionCrt::zoom)
    float spill=1;     // the picture's width / the presentation's
    float fraction=1;  // Render resolution: the CRT's output at this fraction of the window's size
    ~CrtSdlGpu(){close();}
    // The pictures let go: the next one starts the trails afresh (a graphics change), as CollectionCrt::reset.
    void reset(){drop_surfaces();}
    // mode 0 = none, 1 = CRT+, 2 = CRT++ (trails); light_layer / layered as CollectionCrt::filter.
    SDL_Texture* filter(SDL_Renderer* renderer,const std::shared_ptr<GpuWork>& work,Image source,Image lights,int mode,int cols,int rows,
                        bool light_layer,bool layered,Image raster_image,Image web_image,Image star_image){
        if(!mode || !source.texture){last_mode=0;return nullptr;}
        if(!open(work))return nullptr;
        return draw(renderer,source,lights,mode,cols,rows,light_layer,layered,raster_image,web_image,star_image);
    }
private:
    static constexpr SDL_GPUTextureFormat kLight=SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,kOut=SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    struct Surface {GpuTexture t;unsigned width=0,height=0;Image image()const{return {t.texture,width,height};}};
    std::shared_ptr<GpuWork> work_;
    SDL_GPUDevice* device_=nullptr;
    SDL_GPUShader* vertex_=nullptr;
    std::map<std::string,SDL_GPUShader*> fragments_;
    std::map<std::pair<std::string,SDL_GPUTextureFormat>,SDL_GPUGraphicsPipeline*> pipelines_;
    SDL_GPUSampler *linear_=nullptr,*nearest_=nullptr;
    GpuTexture blank_;
    Surface previous,current,mixed,output,mid,screen;
    std::array<Surface,6> levels;
    Surface emission,raster_output,web_history,web_next,star_history,star_next,raster_mix,screen_raster;
    Surface rows_,halo;
    SDL_Texture* view=nullptr;
    Uint64 last=0;
    int last_mode=0;
    bool open(const std::shared_ptr<GpuWork>& work){
        if(device_)return true;
        work_=work;device_=work->device;
        try{
            vertex_=create_gpu_shader(device_,"crt.vert");
            SDL_GPUSamplerCreateInfo s{};
            s.min_filter=s.mag_filter=SDL_GPU_FILTER_LINEAR;s.mipmap_mode=SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            s.address_mode_u=s.address_mode_v=s.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            if(!(linear_=SDL_CreateGPUSampler(device_,&s)))throw std::runtime_error(SDL_GetError());
            s.min_filter=s.mag_filter=SDL_GPU_FILTER_NEAREST;
            if(!(nearest_=SDL_CreateGPUSampler(device_,&s)))throw std::runtime_error(SDL_GetError());
            if(!blank_.create(work_,1,1,kOut,SDL_GPU_TEXTUREUSAGE_SAMPLER))throw std::runtime_error(SDL_GetError());
            const uint32_t zero=0;work_->upload(blank_.texture,&zero,4,0,0,1,1);
            // every pipeline made now (Metal compiles each in ~0.1-0.5 s): one wait when the CRT first shows, not one
            // at each mode's first picture
            for(const char* f:{"crt_blit.frag","crt_down.frag","crt_glow.frag","crt_extract.frag","crt_feed.frag","psy_trail.frag",
                               "psy_mix.frag","crt_rows.frag","crt_halo.frag","crt.frag","crt_fast.frag"})pipeline(f,kLight);
            for(const char* f:{"crt.frag","crt_fast.frag","crt_compose.frag"})pipeline(f,kOut);
        }catch(const std::exception& e){
            SDL_Log("CRT unavailable (%s)",e.what());close();return false;
        }
        return true;
    }
    void drop_surfaces(){
        if(view)SDL_DestroyTexture(view);
        view=nullptr;
        for(auto* s:{&previous,&current,&mixed,&output,&mid,&screen,&emission,&raster_output,&web_history,&web_next,
                     &star_history,&star_next,&raster_mix,&screen_raster,&rows_,&halo})*s=Surface{};
        for(auto& l:levels)l=Surface{};
        last_mode=0;last=0;
    }
    void close(){
        drop_surfaces();
        blank_.reset();
        if(device_){
            for(auto& [key,p]:pipelines_)SDL_ReleaseGPUGraphicsPipeline(device_,p);
            for(auto& [name,f]:fragments_)SDL_ReleaseGPUShader(device_,f);
            if(vertex_)SDL_ReleaseGPUShader(device_,vertex_);
            for(auto* s:{linear_,nearest_})if(s)SDL_ReleaseGPUSampler(device_,s);
        }
        pipelines_.clear();fragments_.clear();vertex_=nullptr;linear_=nearest_=nullptr;device_=nullptr;
        last_mode=0;last=0;
    }
    SDL_GPUGraphicsPipeline* pipeline(const char* fragment,SDL_GPUTextureFormat format){
        const auto key=std::make_pair(std::string(fragment),format);
        if(auto found=pipelines_.find(key);found!=pipelines_.end())return found->second;
        auto& shader=fragments_[fragment];
        if(!shader)shader=create_gpu_shader(device_,fragment);
        SDL_GPUColorTargetDescription target{};target.format=format;
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader=vertex_;info.fragment_shader=shader;
        info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.fill_mode=SDL_GPU_FILLMODE_FILL;info.rasterizer_state.cull_mode=SDL_GPU_CULLMODE_NONE;
        info.multisample_state.sample_count=SDL_GPU_SAMPLECOUNT_1;
        info.target_info.color_target_descriptions=&target;info.target_info.num_color_targets=1;
        auto* made=SDL_CreateGPUGraphicsPipeline(device_,&info);
        if(!made)throw std::runtime_error(std::string("CRT pipeline ")+fragment+": "+SDL_GetError());
        return pipelines_[key]=made;
    }
    // (collection_crt.cpp size) a target, cleared black when made or resized
    void size(Surface& target,unsigned w,unsigned h,SDL_GPUTextureFormat format=kLight){
        if(target.width==w && target.height==h && target.t)return;
        if(!target.t.create(work_,w,h,format,SDL_GPU_TEXTUREUSAGE_COLOR_TARGET|SDL_GPU_TEXTUREUSAGE_SAMPLER))
            throw std::runtime_error(SDL_GetError());
        target.width=w;target.height=h;
        clear(target);
    }
    void clear(Surface& target){work_->pass(target.t.texture,true);work_->end_render();}
    using Params=std::array<float,24>;
    void pass(Surface& dst,const char* fragment,std::initializer_list<Image> inputs,const Params& p={},SDL_GPUSampler* first=nullptr){
        const auto& code=gpu_code(fragment);
        auto* rp=work_->pass(dst.t.texture,true);
        const SDL_GPUViewport vp{0,0,float(dst.width),float(dst.height),0,1};SDL_SetGPUViewport(rp,&vp);
        const SDL_Rect all{0,0,int(dst.width),int(dst.height)};SDL_SetGPUScissor(rp,&all);
        SDL_BindGPUGraphicsPipeline(rp,pipeline(fragment,dst.t.texture==output.t.texture?kOut:kLight));
        std::array<SDL_GPUTextureSamplerBinding,8> slots{};
        unsigned i=0;
        for(const auto& in:inputs){if(i>=slots.size())break;slots[i]={in.texture?in.texture:blank_.texture,i==0 && first?first:linear_};++i;}
        for(;i<code.samplers;++i)slots[i]={blank_.texture,linear_};
        if(code.samplers)SDL_BindGPUFragmentSamplers(rp,0,slots.data(),code.samplers);
        if(code.uniforms)SDL_PushGPUFragmentUniformData(work_->command(),0,p.data(),sizeof(float)*p.size());
        SDL_DrawGPUPrimitives(rp,3,1,0,0);
        work_->end_render();
    }
    SDL_Texture* draw(SDL_Renderer* renderer,Image source,Image lights,int mode,int cols,int rows,bool light_layer,bool layered,
                      Image raster_image,Image web_image,Image star_image){
        // (collection_crt.cpp) T2K defaults; each key read again only after a settings change (settings::Generation)
        auto num=[](const char* k,double d){
            static std::unordered_map<const char*,std::pair<unsigned,float>> kept;
            auto& e=kept[k];
            if(e.first!=settings::Generation())e={settings::Generation(),float(settings::Num(k,crt_menu::Default(k,d)))};
            return e.second;
        };
        Image picture=source;
        unsigned tdw=source.width,tdh=source.height;
        Image raster,web,stars;
        if(layered){
            stars=star_image;web=web_image;raster=raster_image;
            Image base=raster.texture?raster:picture;
            // (collection) the supersampled pictures shrunk to the trails' 1280 x 800 first
            if(mode==2 && tdw>1280){
                size(screen,1280,800);pass(screen,"crt_blit.frag",{picture});picture=screen.image();
                if(raster.texture){size(screen_raster,1280,800);pass(screen_raster,"crt_blit.frag",{base});base=screen_raster.image();}
                else base=picture;
                tdw=1280;tdh=800;
            }
            size(emission,tdw,tdh);
            pass(emission,"crt_extract.frag",{picture,base});
            picture=base;
        }
        if(mode==2){
            if(!layered){
                size(screen,1280,800);
                pass(screen,"crt_blit.frag",{picture},{},tdw<1280?nearest_:nullptr);
                picture=screen.image();
            }
            size(previous,1280,800);size(current,1280,800);size(mixed,1280,800);
            if(last_mode!=2){clear(previous);last=0;}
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
            Image feed=light_layer?lights:picture;
            if(layered){
                size(web_history,1280,800);size(web_next,1280,800);
                size(star_history,1280,800);size(star_next,1280,800);
                if(last_mode!=2){clear(web_history);clear(star_history);}
                pass(mixed,"crt_feed.frag",{emission.image(),lights,web,stars},{1});
                auto web_params=p;
                web_params[2]*=web_params[2]; // Half the half-life at any presentation interval.
                pass(web_next,"psy_trail.frag",{web_history.image(),mixed.image()},web_params);
                std::swap(web_history,web_next);
                pass(mixed,"crt_feed.frag",{emission.image(),lights,web,stars},{2});
                auto star_params=p;
                star_params[2]=length>0?std::exp2(-dt/(2.5f*length)):0;
                pass(star_next,"psy_trail.frag",{star_history.image(),mixed.image()},star_params);
                std::swap(star_history,star_next);
                pass(mixed,"crt_feed.frag",{emission.image(),lights,web,stars});feed=mixed.image();
            }
            pass(current,"psy_trail.frag",{previous.image(),feed},p);
            if(layered)size(raster_mix,tdw,tdh);
            pass(layered?raster_mix:mixed,"psy_mix.frag",{current.image(),picture},
                 {layered?0.f:num("crt_psy_trails",.9),num("crt_psy_bleed",.5)*10/1280,num("crt_psy_keep",1)});
            std::swap(previous,current);
            picture=layered?raster_mix.image():mixed.image();
        }
        last_mode=mode;
        SDL_FRect rect{};SDL_GetRenderLogicalPresentationRect(renderer,&rect);
        const unsigned w=std::max(1,int(std::lround(rect.w*spill*fraction))),h=std::max(1,int(std::lround(rect.h*zoom*fraction)));
        if(w!=output.width || h!=output.height || !view){
            if(view)SDL_DestroyTexture(view);
            view=nullptr;
            output=Surface{};size(output,w,h,kOut);
            const auto props=SDL_CreateProperties();
            SDL_SetPointerProperty(props,SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER,output.t.texture);
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,SDL_PIXELFORMAT_ARGB8888);
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,w);SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,h);
            view=SDL_CreateTextureWithProperties(renderer,props);SDL_DestroyProperties(props);
            if(!view)throw std::runtime_error(SDL_GetError());
            SDL_SetTextureBlendMode(view,SDL_BLENDMODE_NONE);
        }
        constexpr unsigned widths[]={320,160,80,40,20,10},heights[]={200,100,50,25,13,7};
        const float halation=num("crt_halation",.04)*(layered?.75f:1.f)*(mode==2?num("crt_psy_glow",4):1);
        if(halation>0){
            Image input=picture;
            if(mode==2 || tdw>=1280){size(mid,640,400);pass(mid,"crt_blit.frag",{input});input=mid.image();}
            for(unsigned i=0;i<6;++i){
                size(levels[i],widths[i],heights[i]);
                pass(levels[i],i?"crt_down.frag":"crt_glow.frag",{input},{.5f/widths[i],.5f/heights[i]});
                input=levels[i].image();
            }
        }
        Params p{float(cols),float(rows),1.f/cols,1.f/rows,float(w),float(h),0,0,
            num("crt_scanlines",.45),num("crt_beam_min",.35),num("crt_beam_max",1),num("crt_blur",.4),
            num("crt_mask",.35),num("crt_mask_bleed",.5),halation,num("crt_halation_size",.98),
            num("crt_curvature",.02),0,num("crt_overflow",.85),num("crt_brightness",.01),
            num("crt_saturation",.95)*(mode==2?num("crt_psy_saturation",1.3):1),num("crt_contrast",.35),num("crt_temperature",.3),
            float(mode==2 || tdw!=unsigned(cols) || tdh!=unsigned(rows))};
        if(layered)size(raster_output,w,h);
        Surface& crt_target=layered?raster_output:output;
        const auto L=[&](unsigned i){return levels[i].image();};
        if(p[23]>0 && !SDL_getenv("T2KN_CRT_SLOW")){   // (collection) supersampled: the pre-passes
            size(rows_,picture.width,unsigned(rows));
            pass(rows_,"crt_rows.frag",{picture},p);
            Image halo_view;
            if(halation>0){
                size(halo,640,400);
                pass(halo,"crt_halo.frag",{picture,L(1),L(2),L(3),L(4),L(5)},p);
                halo_view=halo.image();
            }
            pass(crt_target,"crt_fast.frag",{picture,L(1),L(2),L(3),L(4),L(5),rows_.image(),halo_view},p);
        }else pass(crt_target,"crt.frag",{picture,L(1),L(2),L(3),L(4),L(5)},p);
        if(layered)pass(output,"crt_compose.frag",{raster_output.image(),emission.image(),previous.image(),lights,web_history.image(),star_history.image()},
                        {.4f*num("crt_psy_trails",.9),num("crt_curvature",.02)});
        work_->submit();   // before the window's renderer draws `view`
        return view;
    }
};
}
#endif
