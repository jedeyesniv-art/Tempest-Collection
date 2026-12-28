#pragma once
#include "render_profile.h"
#include "cartridge_runtime.h"
#ifdef _WIN32
#include "feedback_gpu.h"
#include "triangle_gpu.h"
#else
#include "sdl_gpu/triangle_sdl_gpu.h"   // (MACOS.md) Enhanced / Remaster on SDL GPU
#include "sdl_gpu/feedback_sdl_gpu.h"
#endif
#include "gpu_timer.h"   // (GPU_TIME: nothing outside Windows)
#include "file_eeprom.h"
#include "window_start.h"   // (winstart::Prepare before SDL_Init)
#include "audio_pace.h"   // (collection) src/audio_pace.h: a steady cushion, the device opened in its own format
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#include <algorithm>
#include <cmath>
#include <stdexcept>

using namespace tempest2000;
namespace t2k_desktop {
inline void require(bool ok){if(!ok)throw std::runtime_error(SDL_GetError());}
struct Window : CartridgeOutput {
    using Clock=std::chrono::steady_clock;
    // Enhanced / Remaster only with a GPU renderer (Direct3D 11 on Windows, SDL GPU elsewhere); otherwise Original
    bool enhanced_graphics() const override{return gpu_frames();}
#ifdef _WIN32
    TriangleGpu triangles;
    bool shared_renderer=false;
    std::unique_ptr<TriangleGpu> private_renderer;
    void open_windows_renderer(ID3D11Device* display){
        gpu_timer::Init(display);   // (collection) T2KN_GPU_TIMES
        t2k_shaders::Prepare(display);   // (collection) every shader ready before the first picture (shader_compiler.h)
        shared_renderer=triangles.use_display_device(display);
        if(shared_renderer){feedback.use_display_device(display);return;}
        // A display backend can present frames without lending us its D3D context.
        for(auto driver:{D3D_DRIVER_TYPE_HARDWARE,D3D_DRIVER_TYPE_WARP}){
            auto candidate=std::make_unique<TriangleGpu>();
            if(auto* device=candidate->open_private_device(driver)){
                feedback.use_display_device(device);
                private_renderer=std::move(candidate);
                return;
            }
        }
        SDL_Log("Direct3D 11 hardware and software rendering unavailable. Using Original graphics.");
    }
    struct DisplayTexture {ID3D11Texture2D* source=nullptr;SDL_Texture* view=nullptr;};
    std::array<DisplayTexture,3> display_textures{};
    unsigned next_texture=0;
    SDL_Texture* displayed_view=nullptr;
    std::shared_ptr<const RasterPicture> displayed_frame;
    SDL_Texture* display_view(const FrameImage& frame){
        const auto* picture=dynamic_cast<const D3dPicture*>(frame.gpu.get());
        if(!shared_renderer || !picture || picture->format!=DXGI_FORMAT_B8G8R8A8_UNORM)return nullptr;
        for(auto& entry:display_textures)if(entry.source==picture->texture.Get())return entry.view;
        const auto props=SDL_CreateProperties();
        if(!props)return nullptr;
        const bool configured=SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,SDL_PIXELFORMAT_ARGB8888) &&
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,frame.width) &&
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,frame.height) &&
            SDL_SetPointerProperty(props,SDL_PROP_TEXTURE_CREATE_D3D11_TEXTURE_POINTER,picture->texture.Get());
        auto* view=configured?SDL_CreateTextureWithProperties(renderer,props):nullptr;
        SDL_DestroyProperties(props);
        if(!view)return nullptr;
        if(!SDL_SetTextureBlendMode(view,SDL_BLENDMODE_NONE) || !SDL_SetTextureScaleMode(view,SDL_SCALEMODE_LINEAR)){
            SDL_DestroyTexture(view);return nullptr;
        }
        auto& slot=display_textures[next_texture++%display_textures.size()];
        SDL_DestroyTexture(slot.view);slot={picture->texture.Get(),view};
        return view;
    }
    bool gpu_frames() const override{return shared_renderer || bool(private_renderer);}
    TriangleRasterizer* triangle_renderer() override{return private_renderer?private_renderer.get():&triangles;}
    FeedbackGpu feedback;
    FeedbackShader* feedback_shader() override{return gpu_frames()?&feedback:nullptr;}
    FeedbackShader* menu_shader() override{return gpu_frames()?&feedback:nullptr;}
#else
    // (MACOS.md) The window's renderer runs on our SDL GPU device, so a finished picture is shown without a copy.
    // T2KN_NO_GPU=1: SDL's default renderer and Original graphics only (as before the port).
    TriangleSdlGpu triangles;
    FeedbackSdlGpu feedback;
    SDL_GPUDevice* gpu_device=nullptr;
    bool gpu_ready=false;
    SDL_Texture* displayed_view=nullptr;
    std::shared_ptr<const RasterPicture> displayed_frame;
    SDL_Texture* display_view(const FrameImage& frame){
        auto* picture=dynamic_cast<SdlGpuPicture*>(frame.gpu.get());
        if(!gpu_ready || !picture || picture->packed)return nullptr;
        if(picture->view)return picture->view;
        const auto props=SDL_CreateProperties();
        if(!props)return nullptr;
        const bool configured=SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,SDL_PIXELFORMAT_ARGB8888) &&
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,picture->width) &&
            SDL_SetNumberProperty(props,SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,picture->height) &&
            SDL_SetPointerProperty(props,SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER,picture->texture.texture);
        auto* view=configured?SDL_CreateTextureWithProperties(renderer,props):nullptr;
        SDL_DestroyProperties(props);
        if(!view)return nullptr;
        if(!SDL_SetTextureBlendMode(view,SDL_BLENDMODE_NONE) || !SDL_SetTextureScaleMode(view,SDL_SCALEMODE_LINEAR)){
            SDL_DestroyTexture(view);return nullptr;
        }
        return picture->view=view;
    }
    bool gpu_frames() const override{return gpu_ready;}
    TriangleRasterizer* triangle_renderer() override{return gpu_ready?&triangles:nullptr;}
    FeedbackShader* feedback_shader() override{return gpu_ready && feedback?&feedback:nullptr;}
    FeedbackShader* menu_shader() override{return gpu_ready && feedback?&feedback:nullptr;}
    // (the CRT, crt_sdl_gpu.h) the picture being shown as a texture of ours. SDL's renderer runs its own uploads only
    // when it presents, after our work: the Original pictures it would upload are uploaded here instead.
    GpuTexture raw_gpu,native_gpu;
    std::vector<uint32_t> native_pixels;
    bool raw_stale=true,native_stale=true;
    GpuImage gpu_source(SDL_Texture* shown){
        if(!gpu_ready || !shown)return {};
        const auto own=[&](GpuTexture& t,bool& stale,const uint32_t* data,unsigned w,unsigned h)->GpuImage{
            if(t.width!=w || t.height!=h){
                if(!t.create(triangles.work(),w,h,SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM,SDL_GPU_TEXTUREUSAGE_SAMPLER))return {};
                stale=true;
            }
            if(stale){triangles.work()->upload(t.texture,data,4,0,0,w,h);stale=false;}
            return {t.texture,w,h};
        };
        if(shown==displayed_view && displayed_frame){
            auto* p=dynamic_cast<const SdlGpuPicture*>(displayed_frame.get());
            return p?GpuImage{p->texture.texture,p->width,p->height}:GpuImage{};
        }
        if(shown==texture && raw_columns && pixels.size()==size_t(raw_columns)*(pal?280:240))
            return own(raw_gpu,raw_stale,pixels.data(),raw_columns,pal?280:240);
        if(shown==native_texture && !native_pixels.empty()){
            float w=0,h=0;SDL_GetTextureSize(native_texture,&w,&h);
            if(native_pixels.size()==size_t(w)*size_t(h))return own(native_gpu,native_stale,native_pixels.data(),unsigned(w),unsigned(h));
        }
        return {};
    }
#endif
    SDL_Window* window=nullptr;
    SDL_Renderer* renderer=nullptr;
    SDL_Texture* texture=nullptr;
    SDL_Texture* native_texture=nullptr;
    bool showing_native=false;
    unsigned mix_rate=HostAudioMixer::preferred_rate;
    unsigned host_mix_rate() const override{return mix_rate;}
    unsigned viewport_width(unsigned original) const override{
        int w=0,h=0;
        if(!renderer || !SDL_GetRenderOutputSize(renderer,&w,&h) || h<=0)return original;
        // Each added pair preserves the center column and the retail pixel aspect.
        // (collection) for the lines shown (shown_rows: the window's height holds those)
        const double ratio=double(w)*3/(double(h)*4)*shown_rows()/(pal?280.:240.);
        const int margin=std::clamp(int(std::lround((ratio-1)*original*.5)),0,int((JaguarLine{}.size()-original)/2));
        return original+2*margin;
    }
    // (collection) Render resolution: the pictures (and the CRT) are made for at most this many output lines, then
    // scaled up to the window (0 = the window's own). Set by the collection from its setting.
    int render_cap=0;
    double render_fraction(int h) const{return render_cap>0 && h>render_cap?double(render_cap)/h:1.;}
    unsigned framebuffer_scale() const override{
        int w=0,h=0;
        if(!renderer || !SDL_GetRenderOutputSize(renderer,&w,&h))return 1;
        const double f=render_fraction(h);
        // (collection) the nearest scale, not the next one up: the Steam Deck's 1280x800 needs 3.33 - 4 drew pages
        // 1.8x the pixels the screen shows, then shrank them (its GPU time, 2026-12-08)
        return std::max(1,int(std::lround(std::min(w*f/320.,h*f/240.))));
    }
    void begin_frame_upload(){
#ifdef _WIN32
        // The game and SDL share the immediate context. Invalidate SDL's
        // cached bindings at every handoff, including enhanced-to-raw frames.
        if(shared_renderer)require(SDL_FlushRenderer(renderer));
#else
        if(gpu_ready)triangles.submit();   // our pictures' work goes to the GPU before the renderer's, which shows them
#endif
    }
    unsigned picture_columns=0,raw_columns=0;
    void display_frame(const FrameImage& frame) override{
        picture_columns=frame.width/(std::max(1u,frame.height/(pal?280u:240u)));
        begin_frame_upload();
        displayed_view=display_view(frame);
        displayed_frame=displayed_view?frame.gpu:nullptr;
        if(displayed_view){showing_native=true;present();return;}
        float w=0,h=0;
        if(native_texture)SDL_GetTextureSize(native_texture,&w,&h);
        if(w!=frame.width || h!=frame.height){
            SDL_DestroyTexture(native_texture);
            native_texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,frame.width,frame.height);
            require(native_texture!=nullptr);
            require(SDL_SetTextureBlendMode(native_texture,SDL_BLENDMODE_NONE));
            require(SDL_SetTextureScaleMode(native_texture,SDL_SCALEMODE_LINEAR));
        }
        if(frame.gpu){
#ifdef _WIN32
            auto* dst=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(SDL_GetTextureProperties(native_texture),SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
            if(!shared_renderer || !triangles.copy_picture(*frame.gpu,dst))
#endif
            {
                std::vector<uint32_t> rgb;frame.gpu->download(rgb);
                for(auto& pixel:rgb)pixel|=0xff000000u;
                require(SDL_UpdateTexture(native_texture,nullptr,rgb.data(),int(frame.width*4)));
#ifndef _WIN32
                native_pixels=std::move(rgb);native_stale=true;
#endif
            }
        }else
        {profile::Timer timer(profile::upload);require(SDL_UpdateTexture(native_texture,nullptr,frame.rgb.data(),int(frame.width*4)));
#ifndef _WIN32
            if(gpu_ready){native_pixels=frame.rgb;native_stale=true;}
#endif
        }
        showing_native=true;present();
    }
    SDL_AudioStream* stream=nullptr;
    std::array<uint32_t,65536> colours{};
    std::vector<uint32_t> pixels;
    std::vector<StereoSample> samples;
    Clock::time_point start;
    uint64_t refreshes=0;
    unsigned width=0;
    bool pal=false,quit=false;
    void open(VideoRegion region){
        pal=region==VideoRegion::Pal;
        width=cartridge_visible_width(pal);
        winstart::Prepare();   // (window_start.h: the Mac's fullscreen without a Space)
        require(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO|SDL_INIT_GAMEPAD));
        window=SDL_CreateWindow("Tempest 2000",960,720,SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY);
        require(window!=nullptr);
#ifdef _WIN32
        renderer=SDL_CreateRenderer(window,"direct3d11");
#else
        if(!SDL_getenv("T2KN_NO_GPU") && (gpu_device=SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL,false,nullptr))){
            renderer=SDL_CreateGPURenderer(gpu_device,window);
            if(renderer)gpu_ready=triangles.open(gpu_device);
            if(gpu_ready)feedback.open(triangles.work());
            else{SDL_DestroyGPUDevice(gpu_device);gpu_device=nullptr;}
            if(!gpu_ready)SDL_Log("SDL GPU unavailable: Original graphics only.");
        }
#endif
#ifdef __ANDROID__
        renderer=SDL_CreateRenderer(window,"gpu");
#endif
        if(!renderer)renderer=SDL_CreateRenderer(window,nullptr);
        require(renderer!=nullptr);
#ifdef _WIN32
        open_windows_renderer(static_cast<ID3D11Device*>(SDL_GetPointerProperty(
            SDL_GetRendererProperties(renderer),SDL_PROP_RENDERER_D3D11_DEVICE_POINTER,nullptr)));
#endif
        require(SDL_SetRenderLogicalPresentation(renderer,960,720,SDL_LOGICAL_PRESENTATION_LETTERBOX));
        raw_columns=width;picture_columns=width;
        texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,int(width),pal?280:240);
        require(texture!=nullptr);require(SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND));require(SDL_SetTextureScaleMode(texture,SDL_SCALEMODE_NEAREST));
        for(unsigned i=0;i<colours.size();++i){
            auto rgb=decode_jaguar_colour(uint16_t(i));
            colours[i]=(uint32_t(rgb.red)<<16)|(uint32_t(rgb.green)<<8)|rgb.blue;
        }
        pixels.resize(width*(pal?280:240));
        SDL_AudioSpec device_spec{};
        if(SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&device_spec,nullptr) && device_spec.freq==44100)
            mix_rate=44100;
        stream=audio_pace::Open(mix_rate);   // (collection) primes and plays once a cushion is queued
        require(stream!=nullptr);
        start=Clock::now();
    }
    ~Window(){
#ifdef _WIN32
        for(auto& entry:display_textures)SDL_DestroyTexture(entry.view);
#else
        raw_gpu.reset();native_gpu.reset();
        feedback.close();triangles.close();   // (its pictures' views first, then everything on the device)
#endif
        SDL_DestroyTexture(native_texture);audio_pace::Close();SDL_DestroyTexture(texture);
        SDL_DestroyRenderer(renderer);
#ifndef _WIN32
        if(gpu_device)SDL_DestroyGPUDevice(gpu_device);
#endif
        SDL_DestroyWindow(window);SDL_Quit();
    }
    void audio(StereoSample sample) override{samples.push_back(sample);}
    virtual void queue_audio(){require(SDL_PutAudioStreamData(stream,samples.data(),int(samples.size()*sizeof(StereoSample))));}
    virtual void overlay(){}
    // (collection) Original graphics: the picture (0xAARRGGBB, columns x rows) before it goes up (TEMPEST 2500's light synth)
    virtual void touch_up_picture(uint32_t*,unsigned,unsigned){}
    virtual SDL_Texture* filter_picture(SDL_Texture* picture){return picture;}
    // (collection) The retail pictures start 9 lines below the window's first line (NTSC: half-line 45 of 27..507),
    // so those 9 lines are always empty - a black band a TV's overscan hid. The window shows the 231 lines that
    // hold pictures: the full 240 are drawn 240/231 tall with the empty ones above the window, the shape kept (wide
    // views get their columns for 231 lines; a 4:3 window loses about 2% at each side, as a TV did - by hand: SDL's
    // overscan presentation loses the Direct3D 11 device shared with the game's renderer).
    unsigned top_rows()const{return pal?0:9;}
    unsigned shown_rows()const{return pal?280:231;}
    double picture_zoom()const{return (pal?280.:240.)/shown_rows();}   // the full picture's height / the window's
    double picture_spill=1;   // the picture's width / the presentation's (a 4:3 window: its sides cut)
    void present(SDL_Texture* picture=nullptr){
        const int picture_width=int(std::lround(960.*picture_columns/width*picture_zoom()));
        int ww=0,wh=0;SDL_GetRenderOutputSize(renderer,&ww,&wh);
        const int window_width=ww>0 && wh>0?int(std::lround(720.*ww/wh)):picture_width;
        const int logical_width=std::max(960,std::min(picture_width,window_width));
        picture_spill=double(picture_width)/logical_width;
        require(SDL_SetRenderLogicalPresentation(renderer,logical_width,720,SDL_LOGICAL_PRESENTATION_LETTERBOX));
        require(SDL_SetRenderDrawColor(renderer,0,0,0,255));require(SDL_RenderClear(renderer));
        if(!picture && showing_native)picture=displayed_view;
        const float row=720.f/shown_rows();
        const SDL_FRect dst{(logical_width-picture_width)/2.f,-row*top_rows(),float(picture_width),row*(pal?280:240)};
        SDL_Texture* filtered;{GPU_TIME(crt);filtered=filter_picture(picture?picture:(showing_native?native_texture:texture));}
        require(SDL_RenderTexture(renderer,filtered,nullptr,&dst));
        const SDL_Rect overlay_area{(logical_width-960)/2,0,960,720};
        require(SDL_SetRenderViewport(renderer,&overlay_area));
        overlay();
        require(SDL_SetRenderViewport(renderer,nullptr));
        {profile::Timer timer(profile::present);GPU_TIME(present);profile::Waiting wait;
            const auto before=Clock::now();
            require(SDL_RenderPresent(renderer));
            // (collection) the rate watch's "presenting" ms
            const double ms=std::chrono::duration<double,std::milli>(Clock::now()-before).count();
            ++presents_made;present_ms_sum+=ms;present_ms_worst=std::max(present_ms_worst,ms);}
#ifdef _WIN32
        gpu_timer::EndFrame();
#endif
        did_present();
    }
    virtual void did_present(){}
    unsigned presents_made=0;double present_ms_sum=0,present_ms_worst=0;   // (collection)
    void flush_audio(){
        if(!samples.empty()){
            queue_audio();
            samples.clear();
        }
    }
    void display_picture(std::span<const uint16_t> cry) override{
        begin_frame_upload();showing_native=false;
        displayed_frame.reset();displayed_view=nullptr;
        picture_columns=unsigned(cry.size()/(pal?280:240));
        if(raw_columns!=picture_columns){
            SDL_DestroyTexture(texture);
            texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,int(picture_columns),pal?280:240);
            require(texture!=nullptr);
            require(SDL_SetTextureScaleMode(texture,SDL_SCALEMODE_NEAREST));
            raw_columns=picture_columns;
        }
        pixels.resize(cry.size());
        for(size_t i=0;i<cry.size();++i)pixels[i]=0xff000000|colours[cry[i]];
        touch_up_picture(pixels.data(),picture_columns,pal?280:240);
        {profile::Timer timer(profile::upload);require(SDL_UpdateTexture(texture,nullptr,pixels.data(),int(picture_columns*4)));}
#ifndef _WIN32
        raw_stale=true;
#endif
        present();
    }
    void video(std::span<const uint16_t> cry,ControllerMatrix&) override{
        flush_audio();display_picture(cry);
        ++refreshes;
        const auto ns=pal?refreshes*20000000:refreshes*1001000000/60;
        std::this_thread::sleep_until(start+std::chrono::nanoseconds(ns));
    }
};
}
