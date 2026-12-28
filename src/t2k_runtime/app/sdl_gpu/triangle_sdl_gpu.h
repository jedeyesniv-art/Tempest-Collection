#pragma once
// Native T2K's Enhanced / Remaster renderer on SDL GPU (Metal on the Mac; MACOS.md "Enhanced / Remaster on SDL_GPU").
// A port of app/triangle_gpu.h (Direct3D 11, Windows), method for method: the same pages, layers, draws and scan, with
// the same shaders (sdl_gpu/shaders/*.hlsl, compiled offline: tools/build_t2k_gpu_shaders.py). What differs:
// - SDL GPU records work into a command buffer (GpuWork) where Direct3D 11 ran each call at once: the buffer goes to the
//   GPU when a picture is shown, when the game reads a page back, and after each scan; the GPU runs them in order.
// - Multisampled faces are resolved by the render pass (SDL GPU can't read a multisampled texture in a shader); the
//   resolve averages the samples as triangle_gpu.h's copy shader did.
// - Areas are wiped by drawing black into them (triangle_gpu.h's erase_by_drawing) where Direct3D used ClearView.
// The feedback shaders (feedback_sdl_gpu.h) and the CRT (crt_sdl_gpu.h) share this file's work queue.
#ifndef _WIN32
#include "photon_field.h"
#include "render_profile.h"
#include "object_scanout.h"
#include "gpu_timer.h"
#include "vlm_layer.h"         // (collection) T2.5K: the light synth in place of the stars
#include "shaders/shaders.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace t2k_desktop {
// The shaders built by tools/build_t2k_gpu_shaders.py, by name ("scan.frag", "crt.vert", "fb_menu.comp").
inline const t2k_gpu_shaders::Code& gpu_code(const char* name){
    for(const auto& code:t2k_gpu_shaders::kAll)if(std::strcmp(code.name,name)==0)return code;
    throw std::logic_error(std::string("no shader ")+name);
}
inline SDL_GPUShader* create_gpu_shader(SDL_GPUDevice* device,const char* name){
    const auto& code=gpu_code(name);
    SDL_GPUShaderCreateInfo info{};
    info.code=code.msl;info.code_size=code.msl_size;info.entrypoint="main0";
    info.format=SDL_GPU_SHADERFORMAT_MSL;
    info.stage=code.fragment?SDL_GPU_SHADERSTAGE_FRAGMENT:SDL_GPU_SHADERSTAGE_VERTEX;
    info.num_samplers=code.samplers;info.num_uniform_buffers=code.uniforms;
    auto* made=SDL_CreateGPUShader(device,&info);
    if(!made)throw std::runtime_error(std::string("shader ")+name+": "+SDL_GetError());
    return made;
}
// A compute program: its inputs as sampler slots, its result as a read-write storage texture (8 x 8 threads).
inline SDL_GPUComputePipeline* create_gpu_compute(SDL_GPUDevice* device,const char* name){
    const auto& code=gpu_code(name);
    SDL_GPUComputePipelineCreateInfo info{};
    info.code=code.msl;info.code_size=code.msl_size;info.entrypoint="main0";info.format=SDL_GPU_SHADERFORMAT_MSL;
    info.num_samplers=code.samplers;info.num_readwrite_storage_textures=code.storage;info.num_uniform_buffers=code.uniforms;
    info.threadcount_x=info.threadcount_y=8;info.threadcount_z=1;
    auto* made=SDL_CreateGPUComputePipeline(device,&info);
    if(!made)throw std::runtime_error(std::string("compute ")+name+": "+SDL_GetError());
    return made;
}
// The command buffer being recorded, and its open pass.
class GpuWork {
public:
    SDL_GPUDevice* device=nullptr;
    SDL_GPUCommandBuffer* command(){
        if(!cmd_ && !(cmd_=SDL_AcquireGPUCommandBuffer(device)))throw std::runtime_error(SDL_GetError());
        return cmd_;
    }
    void end_render(){if(render_){SDL_EndGPURenderPass(render_);render_=nullptr;target_=nullptr;}}
    void end_copy(){if(copy_){SDL_EndGPUCopyPass(copy_);copy_=nullptr;}}
    SDL_GPUCopyPass* copy_pass(){
        end_render();
        if(!copy_)copy_=SDL_BeginGPUCopyPass(command());
        return copy_;
    }
    // A render pass into `target` (kept open for the next draw into the same target); clear = start it black.
    SDL_GPURenderPass* pass(SDL_GPUTexture* target,bool clear=false){
        if(render_ && target_==target && !clear)return render_;
        end_render();end_copy();
        SDL_GPUColorTargetInfo info{};
        info.texture=target;info.load_op=clear?SDL_GPU_LOADOP_CLEAR:SDL_GPU_LOADOP_LOAD;info.store_op=SDL_GPU_STOREOP_STORE;
        render_=SDL_BeginGPURenderPass(command(),&info,1,nullptr);target_=target;
        return render_;
    }
    // A multisampled pass resolved into `resolve` at its end (single-sampled `target`: an ordinary cleared pass).
    SDL_GPURenderPass* resolving_pass(SDL_GPUTexture* target,SDL_GPUTexture* resolve){
        end_render();end_copy();
        SDL_GPUColorTargetInfo info{};
        info.texture=target;info.load_op=SDL_GPU_LOADOP_CLEAR;
        info.store_op=resolve?SDL_GPU_STOREOP_RESOLVE:SDL_GPU_STOREOP_STORE;info.resolve_texture=resolve;
        render_=SDL_BeginGPURenderPass(command(),&info,1,nullptr);target_=nullptr;   // (never reused)
        return render_;
    }
    void end(){end_render();end_copy();}
    // A compute pass writing `target` (kept as it is: the program may read it too); the caller ends it.
    SDL_GPUComputePass* compute(SDL_GPUTexture* target){
        end();
        SDL_GPUStorageTextureReadWriteBinding binding{};binding.texture=target;
        auto* pass=SDL_BeginGPUComputePass(command(),&binding,1,nullptr,0);
        if(!pass)throw std::runtime_error(SDL_GetError());
        return pass;
    }
    // Out to the GPU (the screen's own work, submitted after, runs after it).
    void submit(){
        end();
        if(cmd_){SDL_SubmitGPUCommandBuffer(cmd_);cmd_=nullptr;}
    }
    // Out to the GPU, and wait for it (a read-back).
    void finish(){
        end();
        if(!cmd_)return;
        SDL_GPUFence* fence=SDL_SubmitGPUCommandBufferAndAcquireFence(cmd_);cmd_=nullptr;
        if(!fence)throw std::runtime_error(SDL_GetError());
        SDL_WaitForGPUFences(device,true,&fence,1);SDL_ReleaseGPUFence(device,fence);
    }
    // Bytes up through a transfer buffer (mapped with cycling: what's still queued keeps its own copy).
    SDL_GPUTransferBuffer* stage(const void* data,size_t bytes){
        if(bytes>upload_size_){
            if(upload_)SDL_ReleaseGPUTransferBuffer(device,upload_);
            upload_size_=std::bit_ceil(std::max<size_t>(bytes,65536));
            SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,Uint32(upload_size_),0};
            if(!(upload_=SDL_CreateGPUTransferBuffer(device,&info)))throw std::runtime_error(SDL_GetError());
        }
        void* at=SDL_MapGPUTransferBuffer(device,upload_,true);
        if(!at)throw std::runtime_error(SDL_GetError());
        std::memcpy(at,data,bytes);SDL_UnmapGPUTransferBuffer(device,upload_);
        return upload_;
    }
    // Pixels into a texture region (rows of `width` texels of `texel` bytes).
    void upload(SDL_GPUTexture* texture,const void* data,unsigned texel,unsigned x,unsigned y,unsigned w,unsigned h){
        if(!w || !h)return;
        auto* buffer=stage(data,size_t(w)*h*texel);
        SDL_GPUTextureTransferInfo from{buffer,0,w,h};
        SDL_GPUTextureRegion to{};to.texture=texture;to.x=x;to.y=y;to.w=w;to.h=h;to.d=1;
        SDL_UploadToGPUTexture(copy_pass(),&from,&to,false);
    }
    // Bytes into a buffer that grows as needed (cycled: draws already recorded keep what they had).
    void upload(SDL_GPUBuffer*& buffer,unsigned& capacity,const void* data,size_t bytes){
        if(!bytes)return;
        if(bytes>capacity){
            if(buffer)SDL_ReleaseGPUBuffer(device,buffer);
            capacity=unsigned(std::bit_ceil(std::max<size_t>(bytes,4096)));
            SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_VERTEX,capacity,0};
            if(!(buffer=SDL_CreateGPUBuffer(device,&info)))throw std::runtime_error(SDL_GetError());
        }
        auto* staged=stage(data,bytes);
        SDL_GPUTransferBufferLocation from{staged,0};SDL_GPUBufferRegion to{buffer,0,Uint32(bytes)};
        SDL_UploadToGPUBuffer(copy_pass(),&from,&to,true);
    }
    void copy(SDL_GPUTexture* from,unsigned fx,unsigned fy,SDL_GPUTexture* to,unsigned tx,unsigned ty,unsigned w,unsigned h){
        if(!w || !h)return;
        SDL_GPUTextureLocation a{};a.texture=from;a.x=fx;a.y=fy;
        SDL_GPUTextureLocation b{};b.texture=to;b.x=tx;b.y=ty;
        SDL_CopyGPUTextureToTexture(copy_pass(),&a,&b,w,h,1,false);
    }
    // A texture region read back (waits for the GPU): rows of w texels, 4 bytes each, packed.
    template<class F> void download(SDL_GPUTexture* texture,unsigned w,unsigned h,F&& consume){
        const size_t bytes=size_t(w)*h*4;
        if(bytes>download_size_){
            if(download_)SDL_ReleaseGPUTransferBuffer(device,download_);
            download_size_=std::bit_ceil(bytes);
            SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,Uint32(download_size_),0};
            if(!(download_=SDL_CreateGPUTransferBuffer(device,&info)))throw std::runtime_error(SDL_GetError());
        }
        SDL_GPUTextureRegion from{};from.texture=texture;from.w=w;from.h=h;from.d=1;
        SDL_GPUTextureTransferInfo to{download_,0,w,h};
        SDL_DownloadFromGPUTexture(copy_pass(),&from,&to);
        finish();
        const auto* pixels=static_cast<const uint32_t*>(SDL_MapGPUTransferBuffer(device,download_,false));
        if(!pixels)throw std::runtime_error(SDL_GetError());
        try{consume(pixels);}catch(...){SDL_UnmapGPUTransferBuffer(device,download_);throw;}
        SDL_UnmapGPUTransferBuffer(device,download_);
    }
    void release(){
        submit();
        if(upload_)SDL_ReleaseGPUTransferBuffer(device,upload_);
        if(download_)SDL_ReleaseGPUTransferBuffer(device,download_);
        upload_=download_=nullptr;upload_size_=download_size_=0;
    }
private:
    SDL_GPUCommandBuffer* cmd_=nullptr;
    SDL_GPURenderPass* render_=nullptr;
    SDL_GPUTexture* target_=nullptr;
    SDL_GPUCopyPass* copy_=nullptr;
    SDL_GPUTransferBuffer *upload_=nullptr,*download_=nullptr;
    size_t upload_size_=0,download_size_=0;
};

// A texture of ours, released with its owner (SDL keeps it alive while queued work still uses it). It holds the work
// queue, not the device: the game can keep pictures past the window's close(), after which nothing is released here.
struct GpuTexture {
    std::shared_ptr<GpuWork> work;
    SDL_GPUTexture* texture=nullptr;
    unsigned width=0,height=0;
    GpuTexture()=default;
    GpuTexture(const GpuTexture&)=delete;
    GpuTexture& operator=(const GpuTexture&)=delete;
    GpuTexture(GpuTexture&& o)noexcept{*this=std::move(o);}
    GpuTexture& operator=(GpuTexture&& o)noexcept{
        if(this!=&o){reset();work=o.work;texture=o.texture;width=o.width;height=o.height;o.texture=nullptr;o.width=o.height=0;}
        return *this;
    }
    ~GpuTexture(){reset();}
    void reset(){if(texture && work && work->device)SDL_ReleaseGPUTexture(work->device,texture);texture=nullptr;width=height=0;}
    explicit operator bool()const{return texture!=nullptr;}
    bool create(const std::shared_ptr<GpuWork>& w_,unsigned w,unsigned h,SDL_GPUTextureFormat format,SDL_GPUTextureUsageFlags usage,
                unsigned levels=1,SDL_GPUSampleCount samples=SDL_GPU_SAMPLECOUNT_1){
        reset();work=w_;
        SDL_GPUTextureCreateInfo info{};
        info.type=SDL_GPU_TEXTURETYPE_2D;info.format=format;info.usage=usage;info.width=w;info.height=h;
        info.layer_count_or_depth=1;info.num_levels=levels;info.sample_count=samples;
        texture=SDL_CreateGPUTexture(work->device,&info);
        if(!texture)return false;
        width=w;height=h;return true;
    }
};

// A texture and its size, as the CRT reads it (crt_sdl_gpu.h, desktop_window.h gpu_source).
struct GpuImage {SDL_GPUTexture* texture=nullptr;unsigned width=0,height=0;};

// A finished picture (scan_pages): shown by the window without a copy (desktop_window.h), read back for the CPU paths.
struct SdlGpuPicture final:tempest2000::RasterPicture {
    std::shared_ptr<GpuWork> work;
    GpuTexture texture,vlm_under;
    unsigned width=0,height=0;
    bool packed=false;   // a feedback result: R32_UINT 0x00RRGGBB (store_page), not a picture to show
    // (the CRT's feeds, triangle_gpu.h's D3dPicture) the light pages' picture at their scale; Enhanced's layered CRT++:
    // the raster, web and star layers
    GpuTexture light,raster,web,star;
    unsigned light_width=0,light_height=0;
    bool has_light_feed=false,has_raster=false;
    SDL_Texture* view=nullptr;   // the window's renderer's texture on `texture` (desktop_window.h display_view)
    void drop_view(){if(view)SDL_DestroyTexture(view);view=nullptr;}
    void download(std::vector<uint32_t>& rgb)const override{
        ++tempest2000::profile::gpu_downloads;
        rgb.resize(size_t(width)*height);
        work->download(texture.texture,width,height,[&](const uint32_t* pixels){
            for(size_t i=0;i<rgb.size();++i)rgb[i]=pixels[i]&0xffffff;
        });
    }
};

class TriangleSdlGpu final:public tempest2000::TriangleRasterizer {
public:
    struct Materials {
        bool enhanced_crt=false,remaster=false,bolt_glow=true,light_trails=false;
        float particle=1.4f,spawn=2.5f,bolt=2.f,shot_glow=.5f,shot_size=.5f,power_floor=.7f,power_glow=1.f,line=1.5f;
        unsigned polygon_width=0,polygon_height=0,polygon_samples=4;
        float vlm=0;   // (collection) T2.5K: the light synth's brightness in place of the Remaster stars (0 = stars)
        float web_clear=0;   // (collection) T2.5K: the web's fill this much darker, so more light synth shows through
    } materials;
private:
    static constexpr SDL_GPUTextureFormat kPageFormat=SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    static constexpr SDL_GPUTextureUsageFlags kTargetUsage=SDL_GPU_TEXTUREUSAGE_COLOR_TARGET|SDL_GPU_TEXTUREUSAGE_SAMPLER;
    std::shared_ptr<GpuWork> work_=std::make_shared<GpuWork>();
    SDL_GPUDevice* device_=nullptr;
    bool ready_=false;
    unsigned samples_=4;

    // ---- shaders and pipelines ----
    std::map<std::string,SDL_GPUShader*> shaders_;
    SDL_GPUShader* shader(const char* name){
        if(auto found=shaders_.find(name);found!=shaders_.end())return found->second;
        return shaders_[name]=create_gpu_shader(device_,name);
    }
    enum class Blend {none,additive,emissive};
    enum class Layout {none,triangle,glow,photon};
    using PipelineKey=std::tuple<std::string,std::string,Blend,Layout,SDL_GPUPrimitiveType,SDL_GPUSampleCount>;
    std::map<PipelineKey,SDL_GPUGraphicsPipeline*> pipelines_;
    SDL_GPUGraphicsPipeline* pipeline(const char* vs,const char* fs,Blend blend,Layout layout=Layout::none,
                                      SDL_GPUPrimitiveType topology=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
                                      SDL_GPUSampleCount samples=SDL_GPU_SAMPLECOUNT_1){
        const PipelineKey key{vs,fs,blend,layout,topology,samples};
        if(auto found=pipelines_.find(key);found!=pipelines_.end())return found->second;
        SDL_GPUColorTargetDescription target{};target.format=kPageFormat;
        auto& b=target.blend_state;
        if(blend!=Blend::none){
            b.enable_blend=true;
            b.src_color_blendfactor=b.src_alpha_blendfactor=SDL_GPU_BLENDFACTOR_ONE;
            b.dst_color_blendfactor=b.dst_alpha_blendfactor=blend==Blend::additive?SDL_GPU_BLENDFACTOR_ONE:SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            b.color_blend_op=b.alpha_blend_op=SDL_GPU_BLENDOP_ADD;
        }
        SDL_GPUVertexBufferDescription buffer{};
        std::vector<SDL_GPUVertexAttribute> attributes;
        const auto attribute=[&](SDL_GPUVertexElementFormat format,unsigned offset){
            attributes.push_back({unsigned(attributes.size()),0,format,offset});
        };
        switch(layout){
        case Layout::triangle:
            buffer.pitch=sizeof(Vertex);
            attribute(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,0);attribute(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3,8);break;
        case Layout::glow:
            buffer.pitch=sizeof(GlowVertex);
            attribute(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,0);attribute(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,8);
            attribute(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,16);break;
        case Layout::photon:
            buffer.pitch=sizeof(PhotonInstance);buffer.input_rate=SDL_GPU_VERTEXINPUTRATE_INSTANCE;
            attribute(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,0);attribute(SDL_GPU_VERTEXELEMENTFORMAT_FLOAT,8);
            attribute(SDL_GPU_VERTEXELEMENTFORMAT_UINT,12);break;
        case Layout::none:break;
        }
        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader=shader(vs);info.fragment_shader=shader(fs);
        if(layout!=Layout::none){
            info.vertex_input_state.vertex_buffer_descriptions=&buffer;info.vertex_input_state.num_vertex_buffers=1;
            info.vertex_input_state.vertex_attributes=attributes.data();info.vertex_input_state.num_vertex_attributes=unsigned(attributes.size());
        }
        info.primitive_type=topology;
        info.rasterizer_state.fill_mode=SDL_GPU_FILLMODE_FILL;info.rasterizer_state.cull_mode=SDL_GPU_CULLMODE_NONE;
        info.multisample_state.sample_count=samples;
        info.target_info.color_target_descriptions=&target;info.target_info.num_color_targets=1;
        auto* made=SDL_CreateGPUGraphicsPipeline(device_,&info);
        if(!made)throw std::runtime_error(std::string("pipeline ")+vs+" / "+fs+": "+SDL_GetError());
        return pipelines_[key]=made;
    }
    SDL_GPUSampler *point_=nullptr,*beam_sampler_=nullptr,*shot_sampler_=nullptr;
    SDL_GPUSampler* sampler(SDL_GPUFilter filter,SDL_GPUSamplerMipmapMode mips,bool mip_range){
        SDL_GPUSamplerCreateInfo info{};
        info.min_filter=info.mag_filter=filter;info.mipmap_mode=mips;
        info.address_mode_u=info.address_mode_v=info.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        info.max_lod=mip_range?1000.f:0.f;
        auto* made=SDL_CreateGPUSampler(device_,&info);
        if(!made)throw std::runtime_error(SDL_GetError());
        return made;
    }
    GpuTexture blank_;   // (a 1 x 1 texture for the scan's unused slots: every slot must hold one)
    // Viewport (and the scissor that keeps a full-screen triangle inside it) on a render pass.
    void view(SDL_GPURenderPass* pass,float x,float y,float w,float h,unsigned target_w,unsigned target_h){
        const SDL_GPUViewport v{x,y,w,h,0,1};SDL_SetGPUViewport(pass,&v);
        const int left=std::clamp(int(std::floor(x)),0,int(target_w)),top=std::clamp(int(std::floor(y)),0,int(target_h));
        const int right=std::clamp(int(std::ceil(x+w)),0,int(target_w)),bottom=std::clamp(int(std::ceil(y+h)),0,int(target_h));
        const SDL_Rect scissor{left,top,std::max(0,right-left),std::max(0,bottom-top)};SDL_SetGPUScissor(pass,&scissor);
    }
    void bind(SDL_GPURenderPass* pass,std::initializer_list<SDL_GPUTexture*> textures,SDL_GPUSampler* with=nullptr){
        std::array<SDL_GPUTextureSamplerBinding,8> slots{};
        unsigned n=0;
        for(auto* t:textures)slots[n++]={t?t:blank_.texture,with?with:point_};
        SDL_BindGPUFragmentSamplers(pass,0,slots.data(),n);
    }

    struct Vertex {float x,y,r,g,b;};
    struct GlowVertex {float x,y,u,v,shade,r,g,b;};
    struct PhotonInstance {float x,y,weight;uint32_t tint;};
    static_assert(sizeof(PhotonInstance)==16);
    std::vector<PhotonInstance> photons_;
    std::vector<Vertex> vertices_;
    std::vector<GlowVertex> glow_vertices_;
    SDL_GPUBuffer *photon_buffer_=nullptr,*buffer_=nullptr,*glow_buffer_=nullptr;
    unsigned photon_capacity_=0,capacity_=0,glow_capacity_=0;
    GpuTexture glow_texture_,disc_texture_;
    std::array<GpuTexture,4> shot_textures_;

    struct Target {
        GpuTexture texture;
        unsigned width=0,height=0;
    };
    bool allocate(Target& t,unsigned w,unsigned h){
        if(w<=t.width && h<=t.height)return true;
        const unsigned width=std::max(t.width,(w+31)&~31u),height=std::max(t.height,(h+31)&~31u);
        if(!t.texture.create(work_,width,height,kPageFormat,kTargetUsage))return false;
        t.width=width;t.height=height;return true;
    }
    GpuTexture erase_texture_;
    std::vector<uint8_t> erase_mask_;
    // (collection) unit = the areas' pixels per cell, scale = the target's (a half-scale light page differs).
    bool erase_many(Target& target,unsigned unit,unsigned scale,unsigned padding,std::span<const tempest2000::PageRect> areas){
        if(!erase_texture_ && !erase_texture_.create(work_,384,281,SDL_GPU_TEXTUREFORMAT_R8_UINT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
        erase_mask_.assign(384*281,0);
        tempest2000::PageRect bounds{384,280,0,0};
        for(auto r:areas){
            const unsigned l=r.left/unit,t=r.top/unit,h=std::min(r.bottom/unit,280u),w=std::min(r.right/unit,384u)-std::min(l,384u);
            if(l>=384 || t>=h)continue;
            for(unsigned y=t;y<h;++y)std::fill_n(erase_mask_.data()+384*y+l,w,uint8_t(1));
            bounds.left=std::min(bounds.left,l);bounds.top=std::min(bounds.top,t);
            bounds.right=std::max(bounds.right,l+w);bounds.bottom=std::max(bounds.bottom,h);
        }
        if(bounds.right<=bounds.left || bounds.bottom<=bounds.top)return true;
        erase_mask_[384*280]=uint8_t(scale);erase_mask_[384*280+1]=uint8_t(padding);
        work_->upload(erase_texture_.texture,erase_mask_.data(),1,0,0,384,281);
        auto* pass=work_->pass(target.texture.texture);
        view(pass,float((bounds.left+padding)*scale),float(bounds.top*scale),
             float((bounds.right-bounds.left)*scale),float((bounds.bottom-bounds.top)*scale),target.width,target.height);
        SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","erase.frag",Blend::none));
        bind(pass,{erase_texture_.texture});
        SDL_DrawGPUPrimitives(pass,3,1,0,0);
        return true;
    }
    struct Rect {int left,top,right,bottom;};
    // (triangle_gpu.h) erasing a few rectangles by drawing black into them
    void erase_by_drawing(Target& target,std::span<const Rect> rects){
        auto* pass=work_->pass(target.texture.texture);
        SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","black.frag",Blend::none));
        for(const auto& r:rects){
            const int right=std::min(r.right,int(target.width)),bottom=std::min(r.bottom,int(target.height));
            if(right<=r.left || bottom<=r.top)continue;
            view(pass,float(r.left),float(r.top),float(right-r.left),float(bottom-r.top),target.width,target.height);
            SDL_DrawGPUPrimitives(pass,3,1,0,0);
        }
    }
    struct TextTexture {
        GpuTexture texture;
        unsigned width=0,height=0;
    };
    // The game writes text pixels on the CPU (Direct3D 11 mapped the texture): here into memory, uploaded at finish_text.
    struct MappedText final:tempest2000::RasterText {
        std::shared_ptr<TextTexture> target;
        std::vector<uint32_t> memory;
    };
    std::vector<std::shared_ptr<TextTexture>> text_pool_;
    std::shared_ptr<MappedText> map_text(unsigned w,unsigned h){
        auto free=std::find_if(text_pool_.begin(),text_pool_.end(),[&](const auto& t){
            return t.use_count()==1 && t->width==w && t->height==h;
        });
        if(free==text_pool_.end()){
            auto t=std::make_shared<TextTexture>();t->width=w;t->height=h;
            if(!t->texture.create(work_,w,h+1,kPageFormat,SDL_GPU_TEXTUREUSAGE_SAMPLER))return {};
            text_pool_.push_back(std::move(t));free=std::prev(text_pool_.end());
        }
        auto mapped=std::make_shared<MappedText>();
        mapped->target=*free;mapped->memory.assign(size_t(w)*(h+1),0);
        mapped->pixels=mapped->memory.data();mapped->pitch=w;mapped->bounds={w,h,0,0};
        return mapped;
    }
    struct Page final:tempest2000::RasterPage {
        TriangleSdlGpu& owner;
        std::shared_ptr<Target> storage;
        Target& target;
        std::shared_ptr<Page> lights,raster,web,starfield;
        std::shared_ptr<TextTexture> ink;
        tempest2000::PageRect ink_bounds{};
        unsigned scale,bottom=0,padding=0;
        // (collection) unit = the scale the game's rectangles (PageRect) come in: the page's own, but for a light page
        // drawn smaller (light_scale) its parent's. own() = such a rectangle in this page's pixels, rounded outwards.
        unsigned unit=0;
        tempest2000::PageRect own(tempest2000::PageRect r)const{
            if(unit==scale)return r;
            return {r.left*scale/unit,r.top*scale/unit,(r.right*scale+unit-1)/unit,(r.bottom*scale+unit-1)/unit,r.viewport_width};
        }
        unsigned margin()const override{return padding;}
        bool wide_ink=false;   // (collection) drawn into the margin since the last whole clear (margin_used)
        bool margin_used()const override{return padding && wide_ink;}
        void mark(float left,float right){if(padding && (left<0 || right>384))wide_ink=true;}   // cells, 0 = the 4:3 edge
        unsigned columns()const{return 384+2*padding;}
        void flatten_text(){
            if(ink){
                owner.draw_text(*this,*ink,ink_bounds);
                if(owner.materials.enhanced_crt){
                    if(raster)owner.draw_text(*raster,*ink,ink_bounds);
                    if(!lights)lights=owner.new_light_page(*this);
                    owner.draw_text(*lights,*ink,ink_bounds);
                }
                ink.reset();
            }
        }
        unsigned drawn_rows()const override{return bottom;}

        Page(TriangleSdlGpu& o,unsigned s,std::shared_ptr<Target> t):owner(o),storage(std::move(t)),target(*storage),scale(s),unit(s){}
        std::shared_ptr<RasterPage> reframe(unsigned margin)override{
            flatten_text();
            auto result=owner.new_page(scale,nullptr,nullptr,margin);result->unit=unit;
            const unsigned overlap=std::min(padding,margin);
            const unsigned left=(padding-overlap)*scale;
            owner.work_->copy(target.texture.texture,left,0,result->target.texture.texture,(margin-overlap)*scale,0,
                              (384+2*overlap)*scale,280*scale);
            auto resize_layer=[&](const std::shared_ptr<Page>& layer){
                return layer?std::static_pointer_cast<Page>(layer->reframe(margin)):nullptr;
            };
            result->web=resize_layer(web);result->starfield=resize_layer(starfield);
            result->lights=resize_layer(lights);result->raster=resize_layer(raster);
            result->bottom=bottom;result->wide_ink=wide_ink && margin;
            return result;
        }
        std::shared_ptr<RasterPage> clone()override{
            auto copy=owner.new_page(scale,&target,nullptr,padding);copy->unit=unit;
            if(web)copy->web=std::static_pointer_cast<Page>(web->clone());
            if(starfield)copy->starfield=std::static_pointer_cast<Page>(starfield->clone());
            if(raster)copy->raster=std::static_pointer_cast<Page>(raster->clone());
            if(lights)copy->lights=std::static_pointer_cast<Page>(lights->clone());
            copy->bottom=bottom;copy->ink=ink;copy->ink_bounds=ink_bounds;copy->wide_ink=wide_ink;return copy;
        }
        std::shared_ptr<RasterPage> clone_clearing_rows(tempest2000::PageRect band)override{
            if(ink || (padding && !band.viewport_width) || band.left!=0 || band.right!=384*unit || band.top>=band.bottom || band.bottom>280*unit)
                return RasterPage::clone_clearing_rows(band);
            const auto mine=own(band);   // (collection) a smaller light page: the rows the band only partly covers too
            auto copy=owner.new_page(scale,&target,&mine,padding);copy->unit=unit;
            auto clone_layer=[&](const std::shared_ptr<Page>& layer){
                return layer?std::static_pointer_cast<Page>(layer->clone_clearing_rows(band)):nullptr;
            };
            copy->web=clone_layer(web);copy->starfield=clone_layer(starfield);
            copy->raster=clone_layer(raster);copy->lights=clone_layer(lights);
            copy->bottom=bottom;copy->wide_ink=wide_ink;
            return copy;
        }
        std::shared_ptr<tempest2000::RasterText> begin_text(unsigned w,unsigned h)override{
            return owner.map_text(w,h);
        }
        void finish_text(tempest2000::RasterText& text)override{
            auto& layer=static_cast<MappedText&>(text);
            if(!layer.pixels)return;
            layer.pixels[layer.target->height*layer.pitch]=scale<<24;
            owner.work_->upload(layer.target->texture.texture,layer.memory.data(),4,0,0,layer.target->width,layer.target->height+1);
            layer.pixels=nullptr;
            if(layer.bounds.right<=layer.bounds.left)return;
            flatten_text();
            ink=layer.target;ink_bounds=layer.bounds;
            bottom=std::max(bottom,ink_bounds.bottom*scale);
            mark(float(ink_bounds.left)-float(padding),float(ink_bounds.right)-float(padding));
        }
        void erase(std::span<const tempest2000::PageRect> areas)override{
            flatten_text();
            for(const auto& r:areas)if(r.viewport_width && r.top==0 && r.bottom>=280*unit)wide_ink=false;
            if(web)web->erase(areas);
            if(starfield)starfield->erase(areas);
            if(lights)lights->erase(areas);
            if(raster)raster->erase(areas);
            GPU_TIME(erase);
            if(areas.size()>8 && std::none_of(areas.begin(),areas.end(),[](auto r){return r.viewport_width;}) &&
               owner.erase_many(target,unit,scale,padding,areas))return;
            std::vector<Rect> rects;
            rects.reserve(areas.size());
            for(auto area:areas)if(const auto r=own(area);true)
                rects.push_back({int(r.viewport_width?0:r.left+padding*scale),int(r.top),int(r.viewport_width?columns()*scale:r.right+padding*scale),int(r.bottom)});
            owner.erase_by_drawing(target,rects);
        }
        void read(const std::function<void(const uint32_t*,size_t)>& consume)override{
            flatten_text();
            ++tempest2000::profile::gpu_reads;
            owner.work_->download(target.texture.texture,target.width,target.height,[&](const uint32_t* pixels){
                consume(pixels+padding*scale,target.width);
            });
        }
    };

    std::vector<std::shared_ptr<Target>> page_pool_;
    // (research) T2KN_POOL_LOG=1: every 10 s the GPU object pools' sizes (entries, in use, MB) - growth per level?
    void report_pools(){
        static const bool on=std::getenv("T2KN_POOL_LOG")!=nullptr;
        if(!on)return;
        static auto last=std::chrono::steady_clock::now();
        const auto now=std::chrono::steady_clock::now();
        if(now-last<std::chrono::seconds(10))return;
        last=now;
        const auto count=[](const auto& pool,auto bytes){
            size_t used=0;double mb=0;for(const auto& t:pool){if(t.use_count()>1)++used;mb+=bytes(*t)/1048576.;}
            return std::tuple{pool.size(),used,mb};
        };
        const auto [pn,pu,pm]=count(page_pool_,[](const Target& t){return double(t.width)*t.height*4;});
        const auto [tn,tu,tm]=count(text_pool_,[](const TextTexture& t){return double(t.width)*(t.height+1)*4;});
        const auto [cn,cu,cm]=count(picture_pool_,[](const SdlGpuPicture& t){return double(t.width)*t.height*4*2;});
        std::fprintf(stderr,"pools: pages %zu (%zu used, %.0f MB), text %zu (%zu used, %.1f MB), pictures %zu (%zu used, <= %.0f MB)\n",
                     pn,pu,pm,tn,tu,tm,cn,cu,cm);
    }
    void draw_text(Page& page,const TextTexture& ink,const tempest2000::PageRect& r){
        GPU_TIME(text);
        auto* pass=work_->pass(page.target.texture.texture);
        view(pass,float(r.left*page.scale),float(r.top*page.scale),float((r.right-r.left)*page.scale),float((r.bottom-r.top)*page.scale),
             page.target.width,page.target.height);
        SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","text.frag",Blend::none));
        const int where[4]={0,int(page.scale)};
        SDL_PushGPUFragmentUniformData(work_->command(),0,where,sizeof(where));
        bind(pass,{ink.texture.texture});
        SDL_DrawGPUPrimitives(pass,3,1,0,0);
        page.bottom=std::max(page.bottom,r.bottom*page.scale);
    }
    // (collection) light pages only feed the CRT++ trails: in Remaster drawn at about half the page's scale
    // (T2KN_LIGHT_FULL=1: full scale). Enhanced's layered CRT++ keeps them whole.
    unsigned light_scale(unsigned scale)const{
        static const bool full=std::getenv("T2KN_LIGHT_FULL")!=nullptr;
        return full || materials.enhanced_crt?scale:std::max(1u,(scale+1)/2);
    }
    std::shared_ptr<Page> new_light_page(const Page& page){
        auto p=new_page(light_scale(page.scale),nullptr,nullptr,page.padding);p->unit=page.scale;return p;
    }
    std::shared_ptr<Page> new_page(unsigned scale,Target* source=nullptr,const tempest2000::PageRect* band=nullptr,unsigned padding=0){
        const unsigned columns=384+2*padding;
        const unsigned w=(columns*scale+31)&~31u,h=(280*scale+31)&~31u;
        auto free=std::find_if(page_pool_.begin(),page_pool_.end(),[&](const auto& t){
            return t.use_count()==1 && t->width==w && t->height==h;
        });
        // (collection) any spare one only once 64 are kept (triangle_gpu.h)
        if(free==page_pool_.end() && page_pool_.size()>=64)
            free=std::find_if(page_pool_.begin(),page_pool_.end(),[](const auto& t){return t.use_count()==1;});
        if(free==page_pool_.end()){page_pool_.push_back(std::make_shared<Target>());free=std::prev(page_pool_.end());}
        if((*free)->width!=w || (*free)->height!=h)**free=Target{};
        auto p=std::make_shared<Page>(*this,scale,*free);
        p->padding=padding;
        if(!allocate(p->target,columns*scale,280*scale))throw std::runtime_error("GPU framebuffer allocation failed");
        auto* texture=p->target.texture.texture;
        if(band){
            GPU_TIME(clone);
            work_->copy(source->texture.texture,0,0,texture,0,0,w,band->top);
            if(h>band->bottom)work_->copy(source->texture.texture,0,band->bottom,texture,0,band->bottom,w,h-band->bottom);
            const Rect rows{0,int(band->top),int(w),int(band->bottom)};
            erase_by_drawing(p->target,std::span(&rows,1));
        }else if(source){GPU_TIME(clone);work_->copy(source->texture.texture,0,0,texture,0,0,w,h);}
        else {GPU_TIME(clear);work_->pass(texture,true);}
        return p;
    }
    std::vector<std::shared_ptr<SdlGpuPicture>> picture_pool_;
    GpuTexture ground_texture_;
    const uint8_t* ground_source_=nullptr;
    GpuTexture map_texture_;
    unsigned map_w_=0,map_h_=0;
    std::vector<uint32_t> map_rows_;
public:
    // Opens on the window's device (SDL_CreateGPURenderer made the window's renderer on it). False = Original only.
    bool open(SDL_GPUDevice* device){
        device_=device;work_->device=device;
        try{
            for(unsigned s:{4u,2u}){
                if(SDL_GPUTextureSupportsSampleCount(device,kPageFormat,s==4?SDL_GPU_SAMPLECOUNT_4:SDL_GPU_SAMPLECOUNT_2)){samples_=s;break;}
                samples_=1;
            }
            point_=sampler(SDL_GPU_FILTER_NEAREST,SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,false);
            beam_sampler_=sampler(SDL_GPU_FILTER_LINEAR,SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,false);
            shot_sampler_=sampler(SDL_GPU_FILTER_LINEAR,SDL_GPU_SAMPLERMIPMAPMODE_LINEAR,true);
            if(!blank_.create(work_,1,1,kPageFormat,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
            const uint32_t zero=0;work_->upload(blank_.texture,&zero,4,0,0,1,1);
            ready_=init_glow();
            for(const auto& code:t2k_gpu_shaders::kAll)   // every shader of ours ready before the first picture
                if(!code.compute && std::strncmp(code.name,"crt",3)!=0 && std::strncmp(code.name,"psy",3)!=0)shader(code.name);
            work_->submit();
        }catch(const std::exception& e){
            SDL_Log("SDL GPU renderer unavailable (%s). Using Original graphics.",e.what());ready_=false;
        }
        return ready_;
    }
    // Everything released before the device goes (the window's destructor).
    void close(){
        if(!device_)return;
        work_->finish();
        for(auto& p:picture_pool_)p->drop_view();
        page_pool_.clear();text_pool_.clear();picture_pool_.clear();
        for(auto* t:{&glow_texture_,&disc_texture_,&blank_,&erase_texture_,&ground_texture_,&map_texture_,&polygon_texture_,
                     &polygon_resolved_,&vlm_texture_})t->reset();
        for(auto& t:shot_textures_)t.reset();
        for(auto* b:{photon_buffer_,buffer_,glow_buffer_})if(b)SDL_ReleaseGPUBuffer(device_,b);
        photon_buffer_=buffer_=glow_buffer_=nullptr;
        for(auto& [key,p]:pipelines_)SDL_ReleaseGPUGraphicsPipeline(device_,p);
        for(auto& [name,s]:shaders_)SDL_ReleaseGPUShader(device_,s);
        for(auto* s:{point_,beam_sampler_,shot_sampler_})if(s)SDL_ReleaseGPUSampler(device_,s);
        pipelines_.clear();shaders_.clear();point_=beam_sampler_=shot_sampler_=nullptr;
        work_->release();work_->device=nullptr;device_=nullptr;ready_=false;
    }
    // Recorded work out to the GPU before the window's renderer draws with its pictures.
    void submit(){if(device_)work_->submit();}
    const std::shared_ptr<GpuWork>& work()const{return work_;}
    // (store_page) a feedback result (packed 0x00RRGGBB) into a page, as triangle_gpu.h
    bool store_page(tempest2000::RasterPage& raw,const tempest2000::RasterPicture& source,unsigned w,unsigned h,unsigned source_x=0)override{
        GPU_TIME(special);
        const auto* image=dynamic_cast<const SdlGpuPicture*>(&source);
        if(!image || !image->packed)return false;
        auto& page=static_cast<Page&>(raw);page.flatten_text();
        if(materials.enhanced_crt && page.raster && !store_page(*page.raster,source,w,h,source_x))return false;
        const unsigned inset=page.padding*page.scale;
        page.wide_ink=inset && source_x>=inset;
        w+=2*inset;
        {
            auto* pass=work_->pass(page.target.texture.texture);
            view(pass,0,0,float(w),float(h),page.target.width,page.target.height);
            SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","store.frag",Blend::none));
            const int offset[4]={int(source_x)-int(inset)};
            SDL_PushGPUFragmentUniformData(work_->command(),0,offset,sizeof(offset));
            bind(pass,{image->texture.texture});
            SDL_DrawGPUPrimitives(pass,3,1,0,0);
        }
        // Copied framebuffer history replaces these pixels without emitting new light.
        const Rect replaced{0,0,int(w),int(h)};
        if(page.web)erase_by_drawing(page.web->target,std::span(&replaced,1));
        if(page.starfield)erase_by_drawing(page.starfield->target,std::span(&replaced,1));
        if(page.lights){
            const unsigned ls=page.lights->scale,s=page.scale;   // (collection) its own scale
            const Rect light{0,0,int((w*ls+s-1)/s),int((h*ls+s-1)/s)};
            erase_by_drawing(page.lights->target,std::span(&light,1));
        }
        page.bottom=std::max(page.bottom,h);return true;
    }
    std::shared_ptr<tempest2000::RasterPage> create_page(unsigned scale)override{
        return create_viewport_page(scale,0);
    }
    bool wide_pages()const override{return true;}
    std::shared_ptr<tempest2000::RasterPage> create_viewport_page(unsigned scale,unsigned margin)override{
        if(!ready_)return {};
        return new_page(scale,nullptr,nullptr,margin);
    }
    bool groups_adjacent_faces()const override{return true;}
    bool nested_layers()const override{return true;}
    bool layered_crt()const override{return materials.enhanced_crt;}
    bool draw_page(tempest2000::RasterPage& raw,const tempest2000::PhotonField& f,unsigned scale,float horizontal)override{
        auto& page=static_cast<Page&>(raw);page.flatten_text();
        if(materials.enhanced_crt){
            if(!page.raster && (!f.stars.empty() || !f.web.beams.empty()))page.raster=new_page(scale,&page.target,nullptr,page.padding);
        }else page.raster.reset();
        if(materials.light_trails && !page.lights && (!f.stars.empty() || !f.web.beams.empty()))
            page.lights=new_light_page(page);
        return draw(page,f.web.triangles,f.stars,f.web.beams,scale,horizontal);
    }
    std::shared_ptr<tempest2000::RasterPicture> scan_pages(const std::array<tempest2000::RasterPage*,3>& layers,
            std::span<const uint32_t> map,unsigned w,unsigned h,unsigned scale)override{
        report_pools();
        GPU_TIME(scan);
        const unsigned fullRows=unsigned(map.size()/2/w);
        const unsigned tail=unsigned(map.size()/2%w);
        const unsigned needed=fullRows+(tail?1:0)+1;
        if(needed>16384)return {};
        if(map_w_!=w || map_h_<needed){
            if(!map_texture_.create(work_,w,needed,SDL_GPU_TEXTUREFORMAT_R32G32_UINT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return {};
            map_w_=w;map_h_=needed;
        }
        work_->upload(map_texture_.texture,map.data(),8,0,0,w,fullRows);
        if(tail)work_->upload(map_texture_.texture,map.data()+size_t(fullRows)*w*2,8,0,fullRows,tail,1);
        unsigned ink_pages=0;
        for(unsigned i=0;i<3;++i)if(layers[i])ink_pages|=layers[i]->margin()<<(4+8*i);
        for(unsigned i=0;i<3;++i)if(layers[i] && static_cast<Page*>(layers[i])->ink)ink_pages|=2u<<i;
        const unsigned info[2]={scale,ink_pages};
        work_->upload(map_texture_.texture,info,8,0,map_h_-1,1,1);
        auto free=std::find_if(picture_pool_.begin(),picture_pool_.end(),[](const auto& t){return t.use_count()==1;});
        if(free==picture_pool_.end()){picture_pool_.push_back(std::make_shared<SdlGpuPicture>());free=std::prev(picture_pool_.end());}
        auto picture=*free;picture->work=work_;
        const unsigned width=w*scale,height=h*scale;
        if(picture->width!=width || picture->height!=height){
            picture->drop_view();
            if(!picture->texture.create(work_,width,height,kPageFormat,kTargetUsage))return {};
            for(auto* t:{&picture->vlm_under,&picture->light,&picture->raster,&picture->web,&picture->star})t->reset();
            picture->width=width;picture->height=height;
        }
        std::array<SDL_GPUTexture*,7> slots{map_texture_.texture};
        for(unsigned i=0;i<3;++i)if(layers[i]){
            auto* page=static_cast<Page*>(layers[i]);slots[i+1]=page->target.texture.texture;
            if(page->ink)slots[i+4]=page->ink->texture.texture;
        }
        const auto scan_into=[&](SDL_GPUTexture* target,unsigned tw,unsigned th){
            auto* pass=work_->pass(target);
            view(pass,0,0,float(tw),float(th),tw,th);
            SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","scan.frag",Blend::none));
            bind(pass,{slots[0],slots[1],slots[2],slots[3],slots[4],slots[5],slots[6]});
            SDL_DrawGPUPrimitives(pass,3,1,0,0);
        };
        scan_into(picture->texture.texture,width,height);
        if(!draw_vlm(*picture))return {};
        // (triangle_gpu.h) the CRT's feeds: the same scan over the pages' layers
        const auto meta=[&](unsigned a,unsigned b){const unsigned m[2]={a,b};work_->upload(map_texture_.texture,m,8,0,map_h_-1,1,1);};
        picture->has_raster=materials.enhanced_crt;
        if(materials.enhanced_crt){
            if(!picture->raster && !picture->raster.create(work_,width,height,kPageFormat,kTargetUsage))return {};
            for(unsigned i=0;i<3;++i){
                auto* page=static_cast<Page*>(layers[i]);
                if(page && page->raster)slots[i+1]=page->raster->target.texture.texture;
            }
            scan_into(picture->raster.texture,width,height);
        }
        picture->has_light_feed=materials.light_trails || materials.enhanced_crt;
        if(picture->has_light_feed){
            // (collection) the light picture at the light pages' scale (light_scale)
            const unsigned ls=light_scale(scale),lw=w*ls,lh=h*ls;
            if(picture->light_width!=lw || picture->light_height!=lh)picture->light.reset();
            if(!picture->light && !picture->light.create(work_,lw,lh,kPageFormat,kTargetUsage))return {};
            picture->light_width=lw;picture->light_height=lh;
            for(unsigned i=0;i<3;++i){
                auto* page=static_cast<Page*>(layers[i]);
                slots[i+1]=page && page->lights?page->lights->target.texture.texture:nullptr;
            }
            meta(ls,ink_pages|(materials.enhanced_crt?0xc0000000u:0x80000000u));
            scan_into(picture->light.texture,lw,lh);
        }
        if(materials.enhanced_crt){
            const auto scan_feed=[&](std::shared_ptr<Page> Page::*member,GpuTexture& texture){
                if(!texture && !texture.create(work_,width,height,kPageFormat,kTargetUsage))return false;
                for(unsigned i=0;i<3;++i){
                    auto* page=static_cast<Page*>(layers[i]);
                    slots[i+1]=page && (page->*member)?(page->*member)->target.texture.texture:nullptr;
                }
                meta(scale,ink_pages|0x80000000u);
                scan_into(texture.texture,width,height);
                return true;
            };
            if(!scan_feed(&Page::web,picture->web) || !scan_feed(&Page::starfield,picture->star))return {};
        }
        work_->submit();
        return picture;
    }
private:
    bool init_glow(){
        // Texel-space atlas: 256-square star, 512x1024 half-cap and one column for the beam's cross-section. Width is
        // applied in geometry. (triangle_gpu.h init_glow, the same values)
        constexpr unsigned atlas_width=769,atlas_height=1024;
        std::vector<float> data(atlas_width*atlas_height);
        const auto star_profile=[](float x,float y){
            const double r2=int((x*x+y*y)*64)/64.;
            return r2>=16?0.f:float(.87*std::exp2(-4*r2)+.13*std::exp(-.4*r2));
        };
        for(int y=0;y<256;++y)for(int x=0;x<256;++x)
            data[y*atlas_width+x]=std::round(255*star_profile((x-127.5f)/32,(y-127.5f)/32))/255;
        for(int y=0;y<1024;++y){
            const float v=(y-511.5f)/128;
            for(int x=0;x<512;++x){
                const float u=(x+.5f)/128;
                data[y*atlas_width+256+x]=tempest2000::beam_intensity(u*u+v*v);
            }
            data[y*atlas_width+768]=tempest2000::beam_intensity(v*v);
        }
        if(!glow_texture_.create(work_,atlas_width,atlas_height,SDL_GPU_TEXTUREFORMAT_R32_FLOAT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
        work_->upload(glow_texture_.texture,data.data(),4,0,0,atlas_width,atlas_height);
        for(int y=0;y<256;++y)for(int x=0;x<256;++x){
            float dx=(x-127.5f)/32,dy=(y-127.5f)/32;
            data[(y+256)*atlas_width+x]=star_profile(dx,dy);
            data[y*atlas_width+x]=std::clamp(2.f-2*std::hypot(dx,dy),0.f,1.f);
        }
        for(int y=0;y<1024;++y){
            float v=(y-511.5f)/128;
            for(int x=0;x<512;++x)data[y*atlas_width+256+x]=std::clamp(2.f-2*std::hypot((x+.5f)/128,v),0.f,1.f);
            data[y*atlas_width+768]=std::clamp(2.f-2*std::abs(v),0.f,1.f);
        }
        if(!disc_texture_.create(work_,atlas_width,atlas_height,SDL_GPU_TEXTUREFORMAT_R32_FLOAT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
        work_->upload(disc_texture_.texture,data.data(),4,0,0,atlas_width,atlas_height);
        return true;
    }
public:
    bool draw_blade(tempest2000::RasterPage& raw,const tempest2000::HeatedBlade& blade)override{
        GPU_TIME(special);struct Params{float points[6][4],hues[2][4],heat[4];} p{};
        auto& page=static_cast<Page&>(raw);page.flatten_text();
        if(materials.enhanced_crt && page.raster && !draw_blade(*page.raster,blade))return false;

        float left=384,top=280,right=0,bottom=0;
        for(unsigned f=0;f<2;++f){
            const auto& face=blade.faces[f];const auto hue=tempest2000::decode_jaguar_colour(uint16_t(face.chroma*256+255));
            p.hues[f][0]=hue.red/255.f;p.hues[f][1]=hue.green/255.f;p.hues[f][2]=hue.blue/255.f;
            for(unsigned i=0;i<3;++i){
                const auto& v=face.points[i];auto* point=p.points[f*3+i];
                point[0]=v.x+page.padding;point[1]=v.y;point[2]=v.shade/255.f;
                left=std::min(left,point[0]);right=std::max(right,point[0]);top=std::min(top,v.y);bottom=std::max(bottom,v.y);
            }
        }
        p.hues[0][3]=materials.remaster?materials.shot_glow:1.f;
        if(materials.remaster){
            const float cx=(left+right)*.5f,cy=(top+bottom)*.5f;
            for(auto& point:p.points){
                const float dx=point[0]-cx,dy=point[1]-cy,d=std::max(.001f,std::hypot(dx,dy));
                point[0]+=materials.shot_size*dx/d;point[1]+=materials.shot_size*dy/d;
            }
            left-=materials.shot_size;right+=materials.shot_size;top-=materials.shot_size;bottom+=materials.shot_size;
        }
        p.heat[0]=blade.lag_x;p.heat[1]=blade.lag_y;p.heat[2]=blade.radius;p.heat[3]=float(page.scale);
        const float margin=1+3*(blade.radius+std::hypot(blade.lag_x,blade.lag_y));
        left=std::clamp(std::floor(left-margin),0.f,float(page.columns()));right=std::clamp(std::ceil(right+margin),0.f,float(page.columns()));
        top=std::clamp(std::floor(top-margin),0.f,280.f);bottom=std::clamp(std::ceil(bottom+margin),0.f,280.f);
        if(right<=left || bottom<=top)return true;
        page.mark(left-float(page.padding),right-float(page.padding));
        page.flatten_text();
        {
            auto* pass=work_->pass(page.target.texture.texture);
            view(pass,left*page.scale,top*page.scale,(right-left)*page.scale,(bottom-top)*page.scale,page.target.width,page.target.height);
            SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","blade.frag",Blend::emissive));
            SDL_PushGPUFragmentUniformData(work_->command(),0,&p,sizeof(p));
            SDL_DrawGPUPrimitives(pass,3,1,0,0);
        }
        if(materials.light_trails && materials.shot_glow>0){
            if(!page.lights)page.lights=new_light_page(page);
            p.hues[1][3]=1;
            const float ls=float(page.lights->scale);p.heat[3]=ls;   // (collection) the light page's own scale
            auto* pass=work_->pass(page.lights->target.texture.texture);
            view(pass,left*ls,top*ls,(right-left)*ls,(bottom-top)*ls,page.lights->target.width,page.lights->target.height);
            SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","blade.frag",Blend::emissive));
            SDL_PushGPUFragmentUniformData(work_->command(),0,&p,sizeof(p));
            SDL_DrawGPUPrimitives(pass,3,1,0,0);
        }
        page.bottom=std::max(page.bottom,unsigned(bottom)*page.scale);return true;
    }
    bool draw_shot(tempest2000::RasterPage& raw,std::span<const uint8_t> art,unsigned variant,
                   float cx,float cy,float spacing)override{
        GPU_TIME(special);constexpr int side=26,pad=5;
        if(variant>=2)return false;
        auto& texture=shot_textures_[variant+(materials.remaster?2:0)];
        if(!texture){
            std::array<uint32_t,side*side> pixels{};
            std::array<std::array<float,3>,side*side> halo{};
            for(int y=0;y<16;++y)for(int x=0;x<16;++x){
                const auto pos=2*(320*y+x);
                const uint16_t cry=uint16_t(art[pos]*256+art[pos+1]);
                if(!cry)continue;
                const auto c=tempest2000::decode_jaguar_colour(cry);
                pixels[(pad+y)*side+pad+x]=0xff000000u|(c.blue<<16)|(c.green<<8)|c.red;
                if(materials.remaster)continue;
                for(int j=-pad;j<=pad;++j)for(int i=-pad;i<=pad;++i){
                    const float light=.025f*std::exp(-(i*i+j*j)/8.f);
                    auto& glow=halo[(pad+y+j)*side+pad+x+i];
                    glow[0]+=light*c.red;glow[1]+=light*c.green;glow[2]+=light*c.blue;
                }
            }
            for(size_t i=0;i<pixels.size();++i)if(!pixels[i]){
                const auto& c=halo[i];
                const auto r=unsigned(std::lround(c[0])),g=unsigned(std::lround(c[1])),b=unsigned(std::lround(c[2]));
                pixels[i]=r|(g<<8)|(b<<16)|(std::max({r,g,b})<<24);
            }
            // (Direct3D 11's full mip chain for 26 x 26: 5 levels)
            if(!texture.create(work_,side,side,SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,kTargetUsage,5))return false;
            work_->upload(texture.texture,pixels.data(),4,0,0,side,side);
            work_->end();SDL_GenerateMipmapsForGPUTexture(work_->command(),texture.texture);
        }
        auto& page=static_cast<Page&>(raw);page.flatten_text();
        if(materials.enhanced_crt && page.raster && !draw_shot(*page.raster,art,variant,cx,cy,spacing))return false;
        const float size=side*spacing,left=cx+.5f-size/2,top=cy+.5f-size/2;
        page.mark(left,left+size);
        const float bounds[]={2*(left+page.padding)/page.columns()-1,1-top/140,2*size/page.columns(),-size/140};
        auto* pass=work_->pass(page.target.texture.texture);
        view(pass,0,0,float(page.scale*page.columns()),float(page.scale*280),page.target.width,page.target.height);
        SDL_BindGPUGraphicsPipeline(pass,pipeline("shot.vert","shot.frag",Blend::emissive,Layout::none,SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP));
        SDL_PushGPUVertexUniformData(work_->command(),0,bounds,sizeof(bounds));
        bind(pass,{texture.texture},shot_sampler_);
        SDL_DrawGPUPrimitives(pass,4,1,0,0);
        page.bottom=std::max(page.bottom,unsigned(std::clamp(std::ceil(top+size),0.f,280.f))*page.scale);
        return true;
    }
    bool ground_plane(tempest2000::RasterPage& raw,std::span<const uint8_t> art,std::span<const tempest2000::GroundRow> rows,
                      unsigned scale,unsigned height,bool from_top)override{
        GPU_TIME(special);
        if(art.data()!=ground_source_ || !ground_texture_){
            if(!ground_texture_ && !ground_texture_.create(work_,320,128,SDL_GPU_TEXTUREFORMAT_R8G8_UINT,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
            work_->upload(ground_texture_.texture,art.data(),2,0,0,320,128);
            ground_source_=art.data();
        }
        struct Params {std::array<tempest2000::GroundRow,128> rows;unsigned scale,height,top,pad;std::array<unsigned,256> hues;int origin[4];};
        static const auto hues=[]{
            std::array<unsigned,256> result{};
            for(unsigned i=0;i<256;++i){
                const auto c=tempest2000::decode_jaguar_colour(uint16_t(i*256+255));
                result[i]=(c.red<<16)|(c.green<<8)|c.blue;
            }
            return result;
        }();
        Params p{{},scale,height,unsigned(from_top),unsigned(!materials.remaster && scale>1),hues,{}};std::copy(rows.begin(),rows.end(),p.rows.begin());
        auto& page=static_cast<Page&>(raw);
        page.flatten_text();
        if(materials.enhanced_crt && page.raster)page.raster->flatten_text();
        page.wide_ink=page.padding!=0;   // (collection) the plane spans the margin
        p.origin[0]=-int(page.padding);
        auto draw=[&](Page& dest){
            auto* pass=work_->pass(dest.target.texture.texture);
            view(pass,0,float((from_top?0:height-128)*scale),float(page.columns()*scale),float(128*scale),dest.target.width,dest.target.height);
            SDL_BindGPUGraphicsPipeline(pass,pipeline("quad.vert","ground.frag",Blend::none,Layout::none,SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP));
            SDL_PushGPUFragmentUniformData(work_->command(),0,&p,sizeof(p));
            bind(pass,{ground_texture_.texture});
            SDL_DrawGPUPrimitives(pass,4,1,0,0);
            dest.bottom=std::max(dest.bottom,(from_top?128:height)*scale);
        };
        draw(page);
        if(materials.enhanced_crt && page.raster)draw(*page.raster);
        return true;
    }
private:
    // (collection) T2.5K: the light synth's newest picture laid under the scanned picture (triangle_gpu.h draw_vlm).
    GpuTexture vlm_texture_;
    uint64_t vlm_version_=0;int vlm_width_=0;t2k_vlm::Motion vlm_motion_;
    std::vector<uint32_t> vlm_pixels_;
    bool draw_vlm(SdlGpuPicture& picture){
        const unsigned width=picture.width,height=picture.height;
        auto& layer=t2k_vlm::layer();
        vlm_motion_.step(materials.vlm>0);
        const float vlm_fade_=vlm_motion_.fade,vlm_bend_=vlm_motion_.bend;
        if(vlm_fade_<=0)return true;
        {
            std::lock_guard lock(layer.picture_mutex);
            if(layer.version!=vlm_version_ && layer.width>0 && layer.picture.size()>=size_t(layer.width)*240){
                if(layer.width!=vlm_width_){
                    if(!vlm_texture_.create(work_,unsigned(layer.width),240,kPageFormat,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
                    vlm_width_=layer.width;
                }
                // (B8G8R8X8 in Direct3D 11: the light synth leaves the top byte unset)
                vlm_pixels_.resize(size_t(layer.width)*240);
                for(size_t i=0;i<vlm_pixels_.size();++i)vlm_pixels_[i]=layer.picture[i]|0xff000000u;
                vlm_version_=layer.version;
            }else vlm_pixels_.clear();
        }
        if(!vlm_pixels_.empty())work_->upload(vlm_texture_.texture,vlm_pixels_.data(),4,0,0,unsigned(vlm_width_),240);
        if(!vlm_texture_)return true;
        if(!picture.vlm_under && !picture.vlm_under.create(work_,width,height,kPageFormat,SDL_GPU_TEXTUREUSAGE_SAMPLER))return false;
        work_->copy(picture.texture.texture,0,0,picture.vlm_under.texture,0,0,width,height);
        const float params[8]={materials.vlm*vlm_fade_,float(width),float(height),vlm_bend_,0,0,0,0};
        auto* pass=work_->pass(picture.texture.texture);
        view(pass,0,0,float(width),float(height),width,height);
        SDL_BindGPUGraphicsPipeline(pass,pipeline("fullscreen.vert","vlm.frag",Blend::none));
        SDL_PushGPUFragmentUniformData(work_->command(),0,params,sizeof(params));
        std::array<SDL_GPUTextureSamplerBinding,2> both{{{vlm_texture_.texture,shot_sampler_},{picture.vlm_under.texture,point_}}};
        SDL_BindGPUFragmentSamplers(pass,0,both.data(),2);
        SDL_DrawGPUPrimitives(pass,3,1,0,0);
        return true;
    }
    GpuTexture polygon_texture_,polygon_resolved_;
    unsigned polygon_width_=0,polygon_height_=0,polygon_samples_=0;
    bool native_polygon_target(unsigned w,unsigned h,unsigned samples){
        if(polygon_texture_ && w==polygon_width_ && h==polygon_height_ && samples==polygon_samples_)return true;
        polygon_resolved_.reset();
        if(samples>1){
            const auto count=samples>=4?SDL_GPU_SAMPLECOUNT_4:SDL_GPU_SAMPLECOUNT_2;
            if(!polygon_texture_.create(work_,w,h,kPageFormat,SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,1,count) ||
               !polygon_resolved_.create(work_,w,h,kPageFormat,kTargetUsage))return false;
        }else if(!polygon_texture_.create(work_,w,h,kPageFormat,kTargetUsage))return false;
        polygon_width_=w;polygon_height_=h;polygon_samples_=samples;
        return true;
    }
    bool draw(Page& page,std::span<const tempest2000::WebTriangle> triangles,std::span<const tempest2000::Photon> stars,
              std::span<const tempest2000::WebBeam> beams,unsigned scale,float horizontal){
        GPU_TIME(draw);
        // (tests) T2KN_DRAW_LOG=1: what each draw pass holds (faces / particles / lines), 400 passes every 5 s
        if(static const bool log=std::getenv("T2KN_DRAW_LOG")!=nullptr;log){
            static auto since=std::chrono::steady_clock::now();static unsigned left=400;
            if(!left && std::chrono::steady_clock::now()-since>std::chrono::seconds(5)){left=400;since=std::chrono::steady_clock::now();std::fprintf(stderr,"draw log:\n");}
            if(left){--left;std::fprintf(stderr,"  draw page %p: faces %zu particles %zu lines %zu\n",(void*)&page,triangles.size(),stars.size(),beams.size());}
        }
        const float width=float(page.columns()),height=280;
        float bottom=0,left=width,right=0,top=height;
        if(page.padding && !page.wide_ink){   // (collection) margin_used
            for(const auto& t:triangles)for(const auto& q:t.points)page.mark(q.x,q.x+1);
            for(const auto& q:stars){const float r=4*std::abs(q.weight)+4;page.mark(q.x-r,q.x+r);}
            for(const auto& b:beams){const float r=4*b.weight*horizontal+4;
                page.mark(std::min(b.first.x,b.last.x)-r,std::max(b.first.x,b.last.x)+r);}
        }
        vertices_.clear();
        for(const auto& tri:triangles){
            for(unsigned i=0;i<3;++i){
                const auto& p=tri.points[i];
                bottom=std::max(bottom,p.y+.5f);left=std::min(left,p.x+page.padding);right=std::max(right,p.x+page.padding+1);top=std::min(top,p.y);
                const auto chroma=tri.multicolour?tri.vertex_chroma[i]:tri.chroma;
                const auto hue=tempest2000::decode_jaguar_colour((unsigned(chroma)<<8)|255);
                float value=p.shade/(255.f*255.f);
                if(materials.vlm>0 && tri.role==tempest2000::DrawRole::web)value*=1-materials.web_clear;
                vertices_.push_back({2*(p.x+page.padding+.5f)/width-1,1-2*(p.y+.5f)/height,
                                     hue.red*value,hue.green*value,hue.blue*value});
            }
        }
        const float face_bottom=bottom+1;
        glow_vertices_.clear();
        // (collection) Remaster: lines and particles trimmed to the lit part of their texture (triangle_gpu.h).
        // T2KN_FULL_PARTICLES=1 (tests): the full sizes.
        static const bool full_squares=std::getenv("T2KN_FULL_PARTICLES")!=nullptr;
        const float trim=materials.remaster && !full_squares?.3f:1.f;
        const float across=511.9995f*trim,cap=256+511.999f*trim;
        const auto append=[&](tempest2000::WebPoint a,tempest2000::WebPoint b,unsigned chroma,float weight){
            const auto hue=tempest2000::decode_jaguar_colour(uint16_t((chroma<<8)|255));
            const float dx=(b.x-a.x)/horizontal,dy=b.y-a.y,len=std::hypot(dx,dy);
            const float ux=len?dx/len:1,uy=len?dy/len:0,r=4*weight*trim;
            bottom=std::max(bottom,std::max(a.y,b.y)+.5f+r);
            const auto quad=[&](float from,float to,float tex0,float tex1,float top,float bottom,float shade0,float shade1){
                for(int corner:{0,1,2,2,1,3}){
                    const bool end=corner&1,lower=corner&2;
                    const float u=end?to:from,v=lower?r:-r;
                    const float x=a.x+(u*ux-v*uy)*horizontal,y=a.y+u*uy+v*ux;
                    glow_vertices_.push_back({2*(x+page.padding+.5f)/width-1,1-2*(y+.5f)/height,
                        end?tex1:tex0,lower?bottom:top,end?shade1:shade0,float(hue.red),float(hue.green),float(hue.blue)});
                }
            };
            const float top=511.9995f-across,bottom_texel=511.9995f+across;
            quad(-r,0,cap,256,top,bottom_texel,a.shade,a.shade);
            if(len>0)quad(0,len,768.5f,768.5f,top,bottom_texel,a.shade,b.shade);
            const float cap_shade=len?b.shade:a.shade;
            quad(len,len+r,256,cap,top,bottom_texel,cap_shade,cap_shade);
        };
        static const auto palette=[]{
            std::array<uint32_t,256> colours{};
            for(unsigned i=0;i<256;++i){
                const auto hue=tempest2000::decode_jaguar_colour((i<<8)|255);
                colours[i]=(hue.red<<16)|(hue.green<<8)|hue.blue;
            }
            return colours;
        }();
        using tempest2000::DrawRole;
        std::vector<std::pair<unsigned,unsigned>> star_ranges;
        photons_.clear();photons_.reserve(stars.size());
        bool hid_stars=false;
        for(const auto& p:stars){
            float weight=p.weight;
            unsigned shade=p.colour&255;
            const auto colour=palette[p.colour>>8];
            // (collection) T2.5K: the stars hidden, the light synth shown where they were (vlm_layer.h)
            if(materials.remaster && materials.vlm>0 && !t2k_vlm::layer().bonus && (p.role==DrawRole::starfield || p.role==DrawRole::star_plane)){hid_stars=true;continue;}
            if(materials.remaster){
                if(p.role==DrawRole::starfield)weight=-weight;
                else{
                    weight*=materials.particle*.65f;
                    if(p.role==DrawRole::spawn)weight*=materials.spawn*(2.f/3)*std::clamp(shade/255.f,.3f,1.f);
                    if(p.role==DrawRole::power_up){
                        shade=std::max(shade,unsigned(materials.power_floor*255));
                        if(materials.power_glow>0)photons_.push_back({p.x,p.y,-(1.f+materials.power_glow),colour|(unsigned(std::min(255.f,90*materials.power_glow))<<24)});
                    }
                }
            }
            bottom=std::max(bottom,p.y+.5f+4*std::abs(weight));
            if(materials.enhanced_crt && (p.role==DrawRole::starfield || p.role==DrawRole::star_plane)){
                const auto index=unsigned(photons_.size());
                if(!star_ranges.empty() && star_ranges.back().second==index)++star_ranges.back().second;
                else star_ranges.emplace_back(index,index+1);
            }
            photons_.push_back({p.x,p.y,weight,colour|(shade<<24)});
        }
        if(hid_stars)t2k_vlm::layer().last_stars_ns=t2k_vlm::now_ns();
        std::vector<std::pair<unsigned,unsigned>> web_ranges;
        for(const auto& b:beams){
            const unsigned first=unsigned(glow_vertices_.size());
            float weight=b.weight;
            if(materials.remaster){
                weight*=materials.line*.5f;
                if(b.role==DrawRole::bolt){
                    if(materials.bolt>0)weight=materials.bolt*.5f;
                    if(materials.bolt_glow){
                        auto a=b.first,z=b.last;a.shade*=.25f;z.shade*=.25f;
                        append(a,z,b.chroma,weight*2);
                    }
                }
            }
            if(materials.enhanced_crt){
                auto a=b.first,z=b.last;a.shade*=.18f;z.shade*=.18f;
                append(a,z,b.chroma,1.75f*weight);
            }
            append(b.first,b.last,b.chroma,weight);
            if(materials.enhanced_crt && b.role==DrawRole::web){
                const unsigned end=unsigned(glow_vertices_.size());
                if(!web_ranges.empty() && web_ranges.back().second==first)web_ranges.back().second=end;
                else web_ranges.emplace_back(first,end);
            }
        }
        // the vertex data up first (a copy pass), then the passes that draw with it
        work_->upload(photon_buffer_,photon_capacity_,photons_.data(),photons_.size()*sizeof(PhotonInstance));
        work_->upload(buffer_,capacity_,vertices_.data(),vertices_.size()*sizeof(Vertex));
        work_->upload(glow_buffer_,glow_capacity_,glow_vertices_.data(),glow_vertices_.size()*sizeof(GlowVertex));
        auto* main_target=page.target.texture.texture;
        const auto page_view=[&](SDL_GPURenderPass* pass,const Page& p,float s){
            view(pass,0,0,width*s,height*s,p.target.width,p.target.height);
        };
        const auto glow_material=[&](SDL_GPURenderPass* pass){
            bind(pass,{(materials.remaster?disc_texture_:glow_texture_).texture},beam_sampler_);
        };
        const char* glow_fs=materials.remaster?"solid.frag":"glow.frag";
        const Blend glow_blend=materials.remaster?Blend::emissive:Blend::additive;
        if(!photons_.empty()){
            // (collection) the Remaster disc is lit to a quarter of the square: squares of 0.3 of it hold every lit
            // texel (T2KN_FULL_PARTICLES=1, tests: the full squares).
            const float reach=trim;
            const float transform[]={2.f/width,-2.f/height,(1.f+2*page.padding)/width-1,1-1.f/height,horizontal,reach,0,0};
            const SDL_GPUBufferBinding instances{photon_buffer_,0};
            auto* photon_pipeline=pipeline("photon.vert",glow_fs,glow_blend,Layout::photon,SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP);
            const auto draw_photons=[&](Page& target,float s,const std::vector<std::pair<unsigned,unsigned>>* ranges){
                auto* pass=work_->pass(target.target.texture.texture);
                page_view(pass,target,s);
                SDL_BindGPUGraphicsPipeline(pass,photon_pipeline);
                SDL_PushGPUVertexUniformData(work_->command(),0,transform,sizeof(transform));
                glow_material(pass);
                SDL_BindGPUVertexBuffers(pass,0,&instances,1);
                if(ranges)for(auto [first,end]:*ranges)SDL_DrawGPUPrimitives(pass,4,end-first,0,first);
                else SDL_DrawGPUPrimitives(pass,4,unsigned(photons_.size()),0,0);
            };
            draw_photons(page,float(scale),nullptr);
            if(!star_ranges.empty()){
                if(!page.starfield)page.starfield=new_page(scale,nullptr,nullptr,page.padding);
                draw_photons(*page.starfield,float(scale),&star_ranges);
            }
            if(materials.light_trails && page.lights)draw_photons(*page.lights,float(page.lights->scale),nullptr);
            if(tempest2000::profile::active){
                ++tempest2000::profile::counters.instance_draws;
                tempest2000::profile::counters.instance_count+=unsigned(photons_.size());
            }
        }
        if(!vertices_.empty()){
            const Rect box{int(std::clamp(std::floor(left),0.f,width)),int(std::clamp(std::floor(top),0.f,height)),
                           int(std::clamp(std::ceil(right),0.f,width)),int(std::clamp(std::ceil(face_bottom),0.f,height))};
            const unsigned samples=std::min(samples_,materials.polygon_samples);
            const bool separate=materials.enhanced_crt || samples>1;
            const SDL_GPUBufferBinding faces{buffer_,0};
            if(separate){
                const unsigned w=materials.enhanced_crt && materials.polygon_width?unsigned(std::lround(materials.polygon_width*width/384)):unsigned(width)*scale;
                const unsigned h=materials.enhanced_crt && materials.polygon_height?materials.polygon_height:unsigned(height)*scale;
                if(!native_polygon_target(w,h,samples))return false;
                const auto count=samples>=4?SDL_GPU_SAMPLECOUNT_4:samples==2?SDL_GPU_SAMPLECOUNT_2:SDL_GPU_SAMPLECOUNT_1;
                auto* pass=work_->resolving_pass(polygon_texture_.texture,samples>1?polygon_resolved_.texture:nullptr);
                view(pass,0,0,float(polygon_width_),float(polygon_height_),polygon_width_,polygon_height_);
                SDL_BindGPUGraphicsPipeline(pass,pipeline("triangle.vert","triangle.frag",Blend::none,Layout::triangle,
                                                          SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,count));
                SDL_BindGPUVertexBuffers(pass,0,&faces,1);
                SDL_DrawGPUPrimitives(pass,unsigned(vertices_.size()),1,0,0);
                work_->end_render();
                if(box.right>box.left && box.bottom>box.top){
                    auto* resolved=samples>1?polygon_resolved_.texture:polygon_texture_.texture;
                    const float ratio[4]={polygon_width_/(width*scale),polygon_height_/(height*scale)};
                    const auto copy_into=[&](Page& dest){
                        auto* into=work_->pass(dest.target.texture.texture);
                        view(into,float(box.left*scale),float(box.top*scale),float((box.right-box.left)*scale),
                             float((box.bottom-box.top)*scale),dest.target.width,dest.target.height);
                        SDL_BindGPUGraphicsPipeline(into,pipeline("fullscreen.vert","polygon_copy.frag",Blend::emissive));
                        SDL_PushGPUFragmentUniformData(work_->command(),0,ratio,sizeof(ratio));
                        bind(into,{resolved});
                        SDL_DrawGPUPrimitives(into,3,1,0,0);
                    };
                    copy_into(page);
                    if(page.raster)copy_into(*page.raster);
                }
            }else{
                auto* pass=work_->pass(main_target);
                page_view(pass,page,float(scale));
                SDL_BindGPUGraphicsPipeline(pass,pipeline("triangle.vert","triangle.frag",Blend::none,Layout::triangle));
                SDL_BindGPUVertexBuffers(pass,0,&faces,1);
                SDL_DrawGPUPrimitives(pass,unsigned(vertices_.size()),1,0,0);
            }
        }
        if(!glow_vertices_.empty()){
            const SDL_GPUBufferBinding lines{glow_buffer_,0};
            auto* glow_pipeline=pipeline("glow.vert",glow_fs,glow_blend,Layout::glow);
            const auto draw_lines=[&](Page& target,float s,const std::vector<std::pair<unsigned,unsigned>>* ranges){
                auto* pass=work_->pass(target.target.texture.texture);
                page_view(pass,target,s);
                SDL_BindGPUGraphicsPipeline(pass,glow_pipeline);
                glow_material(pass);
                SDL_BindGPUVertexBuffers(pass,0,&lines,1);
                if(ranges)for(auto [first,end]:*ranges)SDL_DrawGPUPrimitives(pass,end-first,1,first,0);
                else SDL_DrawGPUPrimitives(pass,unsigned(glow_vertices_.size()),1,0,0);
            };
            draw_lines(page,float(scale),nullptr);
            if(!web_ranges.empty()){
                if(!page.web)page.web=new_page(scale,nullptr,nullptr,page.padding);
                draw_lines(*page.web,float(scale),&web_ranges);
            }
            if(materials.light_trails && page.lights)draw_lines(*page.lights,float(page.lights->scale),nullptr);
        }
        page.bottom=std::max(page.bottom,unsigned(std::ceil(std::clamp(bottom,0.f,height)*scale)));
        return true;
    }
};
}
#endif
