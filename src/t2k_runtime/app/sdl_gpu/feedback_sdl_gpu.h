#pragma once
// Native T2K's feedback shaders on SDL GPU (MACOS.md): app/feedback_gpu.h's three compute programs - the title /
// Melt-O-Vision history warp, the menu's warp, the logo laid over a history picture - on the renderer's device and
// work queue (triangle_sdl_gpu.h). Results are packed R32_UINT pictures (0x00RRGGBB) that the renderer's store_page
// writes into the game's pages without a read-back, as on Windows.
#ifndef _WIN32
#include "triangle_sdl_gpu.h"
#include "feedback_pass.h"
#include <optional>

namespace t2k_desktop {
class FeedbackSdlGpu final:public tempest2000::FeedbackShader {
    std::shared_ptr<GpuWork> work_;
    SDL_GPUDevice* device_=nullptr;
    SDL_GPUSampler* point_=nullptr;
    SDL_GPUComputePipeline *history_=nullptr,*menu_=nullptr,*logo_program_=nullptr;
    // begin(): the two history pictures (the game's own GPU pictures, or CPU pictures uploaded here)
    GpuTexture uploaded_[2];
    std::shared_ptr<const tempest2000::RasterPicture> held_[2];
    SDL_GPUTexture* inputs_[2]{};
    // the menu's art (loaded once) and its per-line table
    GpuTexture menu_art_,menu_lines_;
    unsigned menu_lines_height_=0;
    bool menu_art_loaded_=false;
    GpuTexture logo_;
    unsigned logo_width_=0,logo_height_=0;
    std::vector<std::shared_ptr<SdlGpuPicture>> results_;
    unsigned width_=0,height_=0;
    std::optional<uint64_t> interval_;
    static constexpr SDL_GPUTextureUsageFlags kResultUsage=SDL_GPU_TEXTUREUSAGE_SAMPLER|SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE|
                                                           SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
public:
    // On the renderer's device and queue; false = no feedback shaders (the game draws them as the Jaguar did).
    bool open(const std::shared_ptr<GpuWork>& work){
        work_=work;device_=work->device;
        if(!SDL_GPUTextureSupportsFormat(device_,SDL_GPU_TEXTUREFORMAT_R32_UINT,SDL_GPU_TEXTURETYPE_2D,kResultUsage)){
            SDL_Log("feedback shaders unavailable: no read-write R32_UINT textures");device_=nullptr;return false;
        }
        try{
            SDL_GPUSamplerCreateInfo s{};
            s.min_filter=s.mag_filter=SDL_GPU_FILTER_NEAREST;s.mipmap_mode=SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            s.address_mode_u=s.address_mode_v=s.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            if(!(point_=SDL_CreateGPUSampler(device_,&s)))throw std::runtime_error(SDL_GetError());
            history_=create_gpu_compute(device_,"fb_history.comp");
            menu_=create_gpu_compute(device_,"fb_menu.comp");
            logo_program_=create_gpu_compute(device_,"fb_logo.comp");
        }catch(const std::exception& e){
            SDL_Log("feedback shaders unavailable (%s)",e.what());close();return false;
        }
        return true;
    }
    explicit operator bool()const{return device_!=nullptr;}
    void close(){
        results_.clear();
        for(auto* t:{&uploaded_[0],&uploaded_[1],&menu_art_,&menu_lines_,&logo_})t->reset();
        held_[0].reset();held_[1].reset();
        if(device_){
            for(auto* p:{history_,menu_,logo_program_})if(p)SDL_ReleaseGPUComputePipeline(device_,p);
            if(point_)SDL_ReleaseGPUSampler(device_,point_);
        }
        history_=menu_=logo_program_=nullptr;point_=nullptr;device_=nullptr;
    }
    bool begin_interval(const tempest2000::FrameImage& source,const tempest2000::FrameImage& prior,uint64_t interval)override{
        if(interval_==interval)return true;
        if(!begin(source,prior))return false;
        interval_=interval;
        return true;
    }
    bool begin(const tempest2000::FrameImage& source,const tempest2000::FrameImage& prior)override{
        interval_.reset();
        if(!device_)return false;
        width_=source.width;height_=source.height;
        if(prior.width!=width_ || prior.height!=height_)return false;
        const tempest2000::FrameImage* images[]={&source,&prior};
        for(int i=0;i<2;++i){
            const auto& frame=*images[i];
            held_[i].reset();
            if(frame.gpu){
                auto* picture=dynamic_cast<const SdlGpuPicture*>(frame.gpu.get());
                if(!picture || picture->packed)return false;
                held_[i]=frame.gpu;inputs_[i]=picture->texture.texture;
            }else{
                auto& t=uploaded_[i];
                if(t.width!=frame.width || t.height!=frame.height){
                    if(!t.create(work_,frame.width,frame.height,SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
                }
                work_->upload(t.texture,frame.rgb.data(),4,0,0,frame.width,frame.height);
                inputs_[i]=t.texture;
            }
        }
        return true;
    }
    bool evaluate(tempest2000::FeedbackMap m,unsigned scale,tempest2000::FrameImage& image)override{
        GPU_TIME(feedback);struct Params {float a,b,x,y;unsigned w,h;float fade;unsigned cellScale;int origin[2],column[2],row[2];float phase,pad;};
        // Title history uses one attenuation per published pass. Previewing a
        // fractional orbit must keep the strength of that history fixed.
        const double fade=m.cartridge_cells?m.fade*m.phase:m.fade;
        const Params params{float(m.real),float(m.imag),float(m.x*scale),float(m.y*scale),width_,height_,float(fade),m.cartridge_cells?scale:0,
            {int(m.x*65536),int(m.y*65536)},{int(m.real*65536),int(m.imag*65536)},{m.row_x,m.row_y},float(m.phase),0};
        if(!device_ || !inputs_[0])return false;
        return dispatch(history_,&params,sizeof(params),inputs_[0],inputs_[1],image);
    }
    bool paint_logo(tempest2000::FrameImage& image,std::span<const uint32_t> logo,unsigned w,unsigned h,
                    double left,double top,double dx,double dy)override{
        auto* dst=dynamic_cast<SdlGpuPicture*>(image.gpu.get());
        if(!device_ || !dst || !dst->packed || dx<=0 || dy<=0)return false;
        if(!logo_ || w!=logo_width_ || h!=logo_height_){
            if(!logo_.create(work_,w,h,SDL_GPU_TEXTUREFORMAT_R32_UINT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
            work_->upload(logo_.texture,logo.data(),4,0,0,w,h);
            logo_width_=w;logo_height_=h;
        }
        struct Params {int x,y,right,bottom;float left,top,dx,dy;unsigned w,h,pad[6];};
        const Params p{std::max(0,int(std::floor(left))),std::max(0,int(std::floor(top))),
            std::min(int(image.width),int(std::ceil(left+w*dx))),std::min(int(image.height),int(std::ceil(top+h*dy))),
            float(left),float(top),float(dx),float(dy),w,h,{}};
        if(p.x>=p.right || p.y>=p.bottom)return true;
        auto* pass=work_->compute(dst->texture.texture);
        SDL_BindGPUComputePipeline(pass,logo_program_);
        const SDL_GPUTextureSamplerBinding art{logo_.texture,point_};
        SDL_BindGPUComputeSamplers(pass,0,&art,1);
        SDL_PushGPUComputeUniformData(work_->command(),0,&p,sizeof(p));
        SDL_DispatchGPUCompute(pass,unsigned(p.right-p.x+7)/8,unsigned(p.bottom-p.y+7)/8,1);
        SDL_EndGPUComputePass(pass);
        return true;
    }
    bool menu_warp(const tempest2000::FrameImage& texture,const tempest2000::FrameImage& lines,unsigned scale,tempest2000::FrameImage& image,int origin=0)override{
        return draw_menu(texture,lines,scale,image,origin,384);
    }
    bool viewport_menu_warp(const tempest2000::FrameImage& texture,const tempest2000::FrameImage& lines,unsigned scale,unsigned margin,tempest2000::FrameImage& image)override{
        return draw_menu(texture,lines,scale,image,-int(margin),384+2*margin);
    }
    bool wide_menu_warp(const tempest2000::FrameImage& texture,const tempest2000::FrameImage& lines,unsigned scale,tempest2000::FrameImage& image)override{
        return draw_menu(texture,lines,scale,image,-192,768);
    }
private:
    bool draw_menu(const tempest2000::FrameImage& texture,const tempest2000::FrameImage& lines,unsigned scale,tempest2000::FrameImage& image,int origin,unsigned columns){
        interval_.reset();
        if(!device_)return false;
        width_=columns*scale;height_=lines.height;
        if(!menu_art_){
            if(!menu_art_.create(work_,texture.width,texture.height,SDL_GPU_TEXTUREFORMAT_R32_UINT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
            menu_art_loaded_=false;
        }
        if(menu_lines_height_!=lines.height){
            if(!menu_lines_.create(work_,lines.width,lines.height,SDL_GPU_TEXTUREFORMAT_R32_UINT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
            menu_lines_height_=lines.height;
        }
        if(!menu_art_loaded_){
            work_->upload(menu_art_.texture,texture.rgb.data(),4,0,0,texture.width,texture.height);
            menu_art_loaded_=true;
        }
        work_->upload(menu_lines_.texture,lines.rgb.data(),4,0,0,lines.width,lines.height);
        const unsigned params[16]={width_,height_,scale,240,unsigned(origin)};
        return dispatch(menu_,params,sizeof(params),menu_art_.texture,menu_lines_.texture,image);
    }
    bool dispatch(SDL_GPUComputePipeline* program,const void* params,size_t bytes,SDL_GPUTexture* a,SDL_GPUTexture* b,
                  tempest2000::FrameImage& image){
        auto slot=std::find_if(results_.begin(),results_.end(),[](const auto& r){return r.use_count()==1;});
        if(slot==results_.end()){results_.push_back(std::make_shared<SdlGpuPicture>());slot=std::prev(results_.end());}
        auto result=*slot;
        if(result->width!=width_ || result->height!=height_){
            if(!result->texture.create(work_,width_,height_,SDL_GPU_TEXTUREFORMAT_R32_UINT,kResultUsage))return false;
            result->work=work_;result->packed=true;result->width=width_;result->height=height_;
        }
        auto* pass=work_->compute(result->texture.texture);
        SDL_BindGPUComputePipeline(pass,program);
        const SDL_GPUTextureSamplerBinding inputs[2]={{a,point_},{b,point_}};
        SDL_BindGPUComputeSamplers(pass,0,inputs,2);
        SDL_PushGPUComputeUniformData(work_->command(),0,params,Uint32(bytes));
        SDL_DispatchGPUCompute(pass,(width_+7)/8,(height_+7)/8,1);
        SDL_EndGPUComputePass(pass);
        image.width=width_;image.height=height_;image.rgb.clear();image.gpu=std::move(result);return true;
    }
};
}
#endif
