#pragma once
#include "cartridge_runtime.h"
#include "feedback_gpu.h"
#include "triangle_gpu.h"
#include "file_eeprom.h"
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
#ifdef _WIN32
    TriangleGpu triangles;
    bool shared_renderer=false;
    bool gpu_frames() const override{return shared_renderer;}
    TriangleRasterizer* triangle_renderer() override{return &triangles;}
    FeedbackGpu feedback;
    FeedbackShader* feedback_shader() override{return &feedback;}
    FeedbackShader* menu_shader() override{return &feedback;}
#endif
    SDL_Window* window=nullptr;
    SDL_Renderer* renderer=nullptr;
    // (collection) set before open(): make the renderer with this instead of Direct3D 11 (null = not made).
    SDL_Renderer* (*make_renderer)(SDL_Window*)=nullptr;
    bool made_renderer=false;   // make_renderer made it
    SDL_Texture* texture=nullptr;
    SDL_Texture* native_texture=nullptr;
    bool showing_native=false;
    unsigned mix_rate=HostAudioMixer::preferred_rate;
    unsigned host_mix_rate() const override{return mix_rate;}
    unsigned viewport_width(unsigned original) const override{
        int w=0,h=0;
        if(!renderer || !SDL_GetRenderOutputSize(renderer,&w,&h) || h<=0)return original;
        // Each added pair preserves the center column and the retail pixel aspect.
        const double ratio=double(w)*3/(double(h)*4);
        const int margin=std::clamp(int(std::lround((ratio-1)*original*.5)),0,int((JaguarLine{}.size()-original)/2));
        return original+2*margin;
    }
    unsigned framebuffer_scale() const override{
        int w=0,h=0;
        if(!renderer || !SDL_GetRenderOutputSize(renderer,&w,&h))return 1;
        return std::max(1,int(std::ceil(std::min(w/320.,h/240.))));
    }
    void begin_frame_upload(){
#ifdef _WIN32
        // The game and SDL share the immediate context. Invalidate SDL's
        // cached bindings at every handoff, including enhanced-to-raw frames.
        if(shared_renderer)require(SDL_FlushRenderer(renderer));
#endif
    }
    unsigned picture_columns=0,raw_columns=0;
    void display_frame(const FrameImage& frame) override{
        picture_columns=frame.width/(std::max(1u,frame.height/(pal?280u:240u)));
        begin_frame_upload();
        float w=0,h=0;
        if(native_texture)SDL_GetTextureSize(native_texture,&w,&h);
        if(w!=frame.width || h!=frame.height){
            SDL_DestroyTexture(native_texture);
            native_texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,frame.width,frame.height);
            require(native_texture!=nullptr);
            require(SDL_SetTextureBlendMode(native_texture,SDL_BLENDMODE_NONE));
            require(SDL_SetTextureScaleMode(native_texture,SDL_SCALEMODE_LINEAR));
        }
#ifdef _WIN32
        if(frame.gpu){
            auto* dst=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(SDL_GetTextureProperties(native_texture),SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
            if(!triangles.copy_picture(*frame.gpu,dst)){
                std::vector<uint32_t> rgb;frame.gpu->download(rgb);
                require(SDL_UpdateTexture(native_texture,nullptr,rgb.data(),int(frame.width*4)));
            }
        }else
#endif
        require(SDL_UpdateTexture(native_texture,nullptr,frame.rgb.data(),int(frame.width*4)));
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
        require(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO|SDL_INIT_GAMEPAD));
        window=SDL_CreateWindow("Tempest 2000",960,720,SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY);
        require(window!=nullptr);
        if(make_renderer)renderer=make_renderer(window);
        made_renderer=renderer!=nullptr;
#ifdef _WIN32
        if(!renderer)renderer=SDL_CreateRenderer(window,"direct3d11");
        if(renderer && !made_renderer){
            auto* device=static_cast<ID3D11Device*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),SDL_PROP_RENDERER_D3D11_DEVICE_POINTER,nullptr));
            shared_renderer=triangles.use_display_device(device);
            if(shared_renderer)feedback.use_display_device(device);
        }
#endif
        if(!renderer)renderer=SDL_CreateRenderer(window,nullptr);
        require(renderer!=nullptr);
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
        SDL_AudioSpec spec{SDL_AUDIO_S16,2,int(mix_rate)};
        stream=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,nullptr,nullptr);
        require(stream!=nullptr);require(SDL_ResumeAudioStreamDevice(stream));
        start=Clock::now();
    }
    ~Window(){
        SDL_DestroyTexture(native_texture);SDL_DestroyAudioStream(stream);SDL_DestroyTexture(texture);
        SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);SDL_Quit();
    }
    void audio(StereoSample sample) override{samples.push_back(sample);}
    virtual void queue_audio(){require(SDL_PutAudioStreamData(stream,samples.data(),int(samples.size()*sizeof(StereoSample))));}
    virtual void overlay(){}
    void present(){
        const int logical_width=int(std::lround(960.*picture_columns/width));
        require(SDL_SetRenderLogicalPresentation(renderer,logical_width,720,SDL_LOGICAL_PRESENTATION_LETTERBOX));
        require(SDL_SetRenderDrawColor(renderer,0,0,0,255));require(SDL_RenderClear(renderer));
        require(SDL_RenderTexture(renderer,showing_native?native_texture:texture,nullptr,nullptr));
        const SDL_Rect overlay_area{(logical_width-960)/2,0,960,720};
        require(SDL_SetRenderViewport(renderer,&overlay_area));
        overlay();
        require(SDL_SetRenderViewport(renderer,nullptr));
        require(SDL_RenderPresent(renderer));
    }
    void flush_audio(){
        if(!samples.empty()){
            queue_audio();
            samples.clear();
        }
    }
    void display_picture(std::span<const uint16_t> cry) override{
        begin_frame_upload();showing_native=false;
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
        require(SDL_UpdateTexture(texture,nullptr,pixels.data(),int(picture_columns*4)));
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
