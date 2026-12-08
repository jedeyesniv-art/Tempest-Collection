#pragma once
#include "t2kn_sampler.h"
#include "desktop_window.h"
#include "bonus_course.h"
#include "collection_input.h"
#include "controls.h"
#include "menu.h"
#include "pads.h"
#include "t2k_menu.h"
#include "volume.h"
#include "crt.h"
#include "remaster.h"
#include "t2kn_remaster.h"
#include "t2kn_view.h"
#include "t2kn_gpu.h"

namespace fs=std::filesystem;
using namespace t2k_desktop;
using namespace t2k_collection;
namespace t2k_collection {
using B=JaguarButton;
constexpr B actions[]={B::B,B::A,B::C,B::Option,B::Pause};
constexpr B arrows[]={B::Left,B::Right,B::Up,B::Down};
constexpr SDL_GamepadButton directions[]={SDL_GAMEPAD_BUTTON_DPAD_LEFT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
    SDL_GAMEPAD_BUTTON_DPAD_UP,SDL_GAMEPAD_BUTTON_DPAD_DOWN};
constexpr B keypad[]={B::Zero,B::One,B::Two,B::Three,B::Four,B::Five,B::Six,B::Seven,B::Eight,B::Nine,B::Star,B::Hash};
constexpr SDL_Scancode digits[]={SDL_SCANCODE_KP_0,SDL_SCANCODE_KP_1,SDL_SCANCODE_KP_2,SDL_SCANCODE_KP_3,
    SDL_SCANCODE_KP_4,SDL_SCANCODE_KP_5,SDL_SCANCODE_KP_6,SDL_SCANCODE_KP_7,SDL_SCANCODE_KP_8,SDL_SCANCODE_KP_9,
    SDL_SCANCODE_KP_MULTIPLY,SDL_SCANCODE_KP_DIVIDE};

inline Stick read_pad(JaguarPad& port,SDL_Gamepad* pad,uint32_t held,bool keyboard,bool stick_buttons=true){
    port={};
    for(unsigned i=0;i<std::size(actions);++i)port.press(actions[i],controls::FnHeld(held,int(i)+1));
    Stick stick;
    if(pad){
        stick.lx=std::max(-1.,SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTX)/32767.);
        stick.ly=std::max(-1.,SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTY)/32767.);
    }
    const double axes[]={-stick.lx,stick.lx,-stick.ly,stick.ly};
    for(int i=0;i<4;++i){
        const bool digital=(pad && SDL_GetGamepadButton(pad,directions[i])) || (keyboard && controls::DirHeld(i));
        if(i<2 && digital)stick.digital=true;
        port.press(arrows[i],digital || (stick_buttons && axes[i]>16000./32767.));
    }
    if(keyboard)for(unsigned i=0;i<std::size(digits);++i)port.press(keypad[i],controls::KeyDown(digits[i]));
    return stick;
}

struct Collection : Window {
    Input input,second_input;
    unsigned monitor_millihz=0;
    Clock::time_point last_picture{};
    bool repaint_requested=true;
    void use_monitor_clock(){
        auto* mode=SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
        double hz=60;
        if(mode && mode->refresh_rate_numerator>0 && mode->refresh_rate_denominator>0)
            hz=double(mode->refresh_rate_numerator)/mode->refresh_rate_denominator;
        else if(mode && mode->refresh_rate>0)hz=mode->refresh_rate;
        monitor_millihz=unsigned(std::lround(std::clamp(hz,1.,1000.)*1000));
    }
    // Graphics: 1 Enhanced (his), 0 Original, 2 Remaster (ours: the Original pipeline + our capture and window).
    // The renderer is chosen at start: GPU (ours + CRT) for Remaster, Direct3D 11 (his Enhanced) otherwise;
    // Enhanced chosen on the GPU renderer shows Original until the next start.
    bool gpu_renderer=false;
    bool remaster_graphics()const{return settings::Num("t2k_enhanced",1)==2;}
    // Remaster's new engine (2026-12-08, opt-in while it grows: setting t2k_remaster_engine = 1): his Enhanced
    // pipeline with our pages on SDL's GPU renderer (t2kn_gpu.h) in place of the bridge.
    std::unique_ptr<TriangleRasterizer> sdl_raster;
    // (t2k_remaster_engine = 0: the bridge - hidden, for our comparisons; the new engine is the default)
    bool remaster_engine()const{return sdl_raster && remaster_graphics() && settings::Num("t2k_remaster_engine",1)!=0;}
    // His Enhanced on the same back end in his style (2026-12-08: Direct3D 12 / Vulkan, so Linux too); his Direct3D
    // 11 renderer stays as a hidden choice (t2k_enhanced_d3d11 = 1: chosen at start, as before)
    bool enhanced_engine()const{return sdl_raster && settings::Num("t2k_enhanced",1)==1;}
    bool new_engine()const{return remaster_engine() || enhanced_engine();}
    bool light_trails()const{return remaster_engine() && crt::Mode()==2 && settings::Num("t2k_trail_layers",1)!=0;}
    bool enhanced_graphics()const override{return (settings::Num("t2k_enhanced",1)==1 && !gpu_renderer) || new_engine();}
    bool gpu_frames()const override{return new_engine() || Window::gpu_frames();}
    TriangleRasterizer* triangle_renderer()override{
        if(!new_engine())return Window::triangle_renderer();
        t2kn_gpu::Look look;   // the Remaster menu's fine-tuning
        look.line_width=float(settings::Num("remaster_line_width",1.5));
        look.particle=float(settings::Num("remaster_particle_size",1.4));
        look.spawn=float(settings::Num("remaster_spawn_size",2.5));
        look.bolt_width=float(settings::Num("remaster_bolt_width",2.0));
        look.bolt_glow=settings::Num("remaster_bolt_glow",1)!=0;
        look.shot_glow=float(settings::Num("remaster_shot_glow",0.5));
        look.shot_size=float(settings::Num("remaster_shot_size",0.5));
        look.pup_floor=float(settings::Num("remaster_pup_floor",0.7));
        look.pup_glow=float(settings::Num("remaster_pup_glow",1.0));
        look.light_layer=light_trails();
        // (T2KN_ENGINE_STYLE=frogacuda: his look on this back end, to compare with his Direct3D 11)
        const char* s=SDL_getenv("T2KN_ENGINE_STYLE");
        const bool his=enhanced_engine() || (s && !SDL_strcmp(s,"frogacuda"));
        t2kn_gpu::SetStyle(*sdl_raster,his?t2kn_gpu::Style::frogacuda:t2kn_gpu::Style::remaster,look);
        return sdl_raster.get();
    }
    FrameImage last_frame;   // new engine: the picture shown last (repaints)
    // T2KN_FRAMETIMES=1 (tests): each slow picture logged - the gap since the last one, split into the time
    // outside present_frame (the game's steps, its drawing) and inside it (our scan-out, CRT, present + vsync).
    uint64_t ft_last=0,ft_frames=0,ft_slow=0;
    const bool ft_on=SDL_getenv("T2KN_FRAMETIMES")!=nullptr;
    const uint64_t ft_limit=uint64_t((ft_on && SDL_atof(SDL_getenv("T2KN_FRAMETIMES"))>1?SDL_atof(SDL_getenv("T2KN_FRAMETIMES")):20)*1e6);   // =MS: the threshold (0 / 1: 20 ms)
    void present_frame(){
        const uint64_t ft_in=SDL_GetTicksNS();ft_in_now=ft_in;ft_crt=ft_flip=ft_before=0;ft_path="hi-res";
        struct FtScope{Collection& c;uint64_t in;~FtScope(){c.frame_time(in);}} ft_scope{*this,ft_in};
        SDL_Texture* tex=last_frame.gpu?t2kn_gpu::PictureTexture(*last_frame.gpu):nullptr;
        if(!tex)return;
        require(SDL_SetRenderLogicalPresentation(renderer,0,0,SDL_LOGICAL_PRESENTATION_DISABLED));
        int ww=0,wh=0;SDL_GetRenderOutputSize(renderer,&ww,&wh);
        SDL_SetRenderDrawColor(renderer,0,0,0,255);SDL_RenderClear(renderer);
        const unsigned rows=pal?280:240,scale=std::max(1u,last_frame.height/rows),cells=last_frame.width/scale;
        // the retail pixel: 356 cells x 240 rows fill 4:3
        const float aspect=float(cells)/rows*(240.f/356.f)*(4.f/3.f);
        float h=float(wh),w=h*aspect;
        if(w>ww){w=float(ww);h=w/aspect;}
        const SDL_FRect dst{(ww-w)/2,(wh-h)/2,w,h};
        SDL_SetTextureScaleMode(tex,SDL_SCALEMODE_LINEAR);SDL_SetTextureBlendMode(tex,SDL_BLENDMODE_NONE);
        crt::LoadSettings();
        SDL_Texture* feed=light_trails()?t2kn_gpu::LightTexture(*last_frame.gpu):nullptr;
        // the CRT is Remaster's (owner: his Enhanced is shown plain)
        const uint64_t t0=SDL_GetTicksNS();
        if(remaster_engine() && crt::Mode()>0)crt::DrawPicture(renderer,tex,dst,float(cells),float(rows),feed);
        else SDL_RenderTexture(renderer,tex,nullptr,&dst);
        const uint64_t t1=SDL_GetTicksNS();
        if(menu::Shown())menu::Draw(renderer,ww,wh);
        menu::DrawToast(renderer,ww,wh,SDL_GetTicksNS());
        take_winshot();
        require(SDL_RenderPresent(renderer));
        ft_crt=(t1-t0)/1e6;ft_flip=(SDL_GetTicksNS()-t1)/1e6;ft_before=(t0-ft_in_now)/1e6;
    }
    double ft_crt=0,ft_flip=0,ft_before=0;const char* ft_path="";uint64_t ft_in_now=0;
    void frame_time(uint64_t in){
        t2kn_sampler::Mark();
        if(!ft_on)return;
        const uint64_t out=SDL_GetTicksNS();
        ++ft_frames;
        if(ft_last && out-ft_last>ft_limit){
            ++ft_slow;
            std::fprintf(stderr,"frametime: %.1f ms %s (game %.1f, present %.1f [setup %.1f crt %.1f flip %.1f]) at %.2f s; back end:%s\n",
                         (out-ft_last)/1e6,ft_path,(in-ft_last)/1e6,(out-in)/1e6,ft_before,ft_crt,ft_flip,out/1e9,t2kn_gpu::TakeTimes().c_str());
        }else t2kn_gpu::TakeTimes();
        ft_last=out;
    }
    void display_frame(const FrameImage& frame) override{
        watch_graphics();
        if(new_engine() && frame.gpu && t2kn_gpu::PictureTexture(*frame.gpu)){last_frame=frame;present_frame();return;}
        const uint64_t ft_in=SDL_GetTicksNS();
        Window::display_frame(frame);
        frame_time(ft_in);   // (his Direct3D 11 path: the same slow-picture log)
    }
    bool hud_layer=false;              // this frame's HUD rows left out of the picture (drawn at the corners)
    int hud_rows=48;
    uint64_t scanned_at=0,scan_gap=0;  // when the last vertical blank's scan was (ns), and the gap before it
    std::vector<uint32_t> remaster_argb;
    std::vector<uint16_t> remaster_cry;   // the last picture (repaints)
    int graphics_seen=-1;
    bool graphics_reset=false;   // main.cpp: rebuild the game's enhanced pages after this step
    // Each picture (any Graphics): a Graphics change seen. Enhanced <-> Remaster are both the game's enhanced pages,
    // which it keeps and copies forward (the web, the stars), set up with one look: they are rebuilt in the new look
    // after this step (main.cpp: rebuild_graphics); the Remaster fine-tuning is given again each picture (cheap).
    void watch_graphics(){
        const int graphics=int(settings::Num("t2k_enhanced",1));
        if(graphics_seen>=0 && graphics!=graphics_seen){
            // the renderer is chosen at start: SDL's GPU renderer (all three), or his Direct3D 11 (hidden setting)
            if(graphics==1 && gpu_renderer && !sdl_raster)menu::Toast("Enhanced graphics: restart Tempest 2000 to use them",SDL_GetTicksNS());
            if(graphics==2 && !gpu_renderer)menu::Toast("Remaster: restart Tempest 2000 for the CRT looks",SDL_GetTicksNS());
            if(graphics_seen>=1 && graphics>=1 && sdl_raster)graphics_reset=true;
        }
        graphics_seen=graphics;
        if(new_engine())triangle_renderer();
    }
    void before_scan(GameMemory& m) override{
        watch_graphics();
        // the bridge (hidden: t2k_remaster_engine = 0) only when it draws
        const bool on=remaster_graphics() && !remaster_engine();
        if(on!=t2kn_remaster::Attached()){if(on)t2kn_remaster::Attach(m);else t2kn_remaster::Detach(m);}
        if(!on)return;
        int ow=0,oh=0;SDL_GetRenderOutputSize(renderer,&ow,&oh);
        hud_layer=settings::Num("hud_corners",1)!=0 && t2kn_remaster::HudShown(m) && !t2kn_remaster::Demo(m) &&
                  ow*3!=oh*4;
        hud_rows=t2kn_remaster::HudRows(m);
        t2kn_remaster::BeforeScan(m,hud_layer);
    }
    void after_scan(GameMemory& m) override{
        if(!t2kn_remaster::Attached())return;
        t2kn_remaster::AfterScan(m);
        const uint64_t t=SDL_GetTicksNS();
        scan_gap=scanned_at?std::clamp<uint64_t>(t-scanned_at,8000000,50000000):16683333;
        scanned_at=t;
    }
    // Remaster: the window as the emulated t2k.exe draws it (t2kn_view), the menu at the window's own size.
    bool present_remaster(std::span<const uint16_t> cry){
        if(!t2kn_remaster::Attached() || !remaster_graphics())return false;
        if(cry.data()!=remaster_cry.data())remaster_cry.assign(cry.begin(),cry.end());
        begin_frame_upload();
        const unsigned h=pal?280:240,w=unsigned(cry.size()/h);
        remaster_argb.resize(cry.size());
        for(size_t i=0;i<cry.size();++i){const auto p=colours[cry[i]];remaster_argb[i]=p?(p|0xff000000u):0;}
        require(SDL_SetRenderLogicalPresentation(renderer,0,0,SDL_LOGICAL_PRESENTATION_DISABLED));
        t2kn_view::Frame f;
        f.argb=&remaster_argb;f.width=w;f.height=h;
        f.t=settings::Num("remaster_interpolate",1)!=0 && scan_gap?
            std::clamp(double(SDL_GetTicksNS()-scanned_at)/double(scan_gap),0.,1.):1.;
        f.hud_layer=hud_layer;f.hud_rows=hud_rows;f.paused=menu::IsOpen();
        t2kn_view::Draw(renderer,f);
        int ww=0,wh=0;SDL_GetRenderOutputSize(renderer,&ww,&wh);
        if(menu::Shown())menu::Draw(renderer,ww,wh);
        menu::DrawToast(renderer,ww,wh,SDL_GetTicksNS());
        take_winshot();
        require(SDL_RenderPresent(renderer));
        return true;
    }
    // Original with a CRT look (owner 2026-12-08: off by default; t2k_original_crt): the cartridge picture through
    // the CRT at the window's size (needs the GPU renderer, as all three choices now start on)
    SDL_Texture* original_tex=nullptr;
    std::vector<uint32_t> original_argb;
    unsigned original_w=0;
    bool original_crt()const{
        return gpu_renderer && settings::Num("t2k_enhanced",1)==0 && settings::Num("t2k_original_crt",0)>0;
    }
    bool present_original(std::span<const uint16_t> cry){
        if(!original_crt())return false;
        const unsigned rows=pal?280:240,cells=unsigned(cry.size()/rows);
        if(!cells)return false;
        if(cry.data()!=remaster_cry.data())remaster_cry.assign(cry.begin(),cry.end());
        begin_frame_upload();
        if(!original_tex || original_w!=cells){
            if(original_tex)SDL_DestroyTexture(original_tex);
            original_tex=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,int(cells),int(rows));
            if(!original_tex)return false;
            SDL_SetTextureScaleMode(original_tex,SDL_SCALEMODE_NEAREST);SDL_SetTextureBlendMode(original_tex,SDL_BLENDMODE_NONE);
            original_w=cells;
        }
        original_argb.resize(cry.size());
        for(size_t i=0;i<cry.size();++i)original_argb[i]=0xff000000u|colours[cry[i]];
        SDL_UpdateTexture(original_tex,nullptr,original_argb.data(),int(cells*4));
        require(SDL_SetRenderLogicalPresentation(renderer,0,0,SDL_LOGICAL_PRESENTATION_DISABLED));
        int ww=0,wh=0;SDL_GetRenderOutputSize(renderer,&ww,&wh);
        SDL_SetRenderDrawColor(renderer,0,0,0,255);SDL_RenderClear(renderer);
        // the window's own picture shape (Window::present: 960 x 720 for the visible width)
        const float aspect=float(960.*cells/width)/720.f;        float h=float(wh),w=h*aspect;
        if(w>ww){w=float(ww);h=w/aspect;}
        const SDL_FRect dst{(ww-w)/2,(wh-h)/2,w,h};
        crt::LoadSettings("t2k_original_crt",0);
        if(crt::Mode()>0)crt::DrawPicture(renderer,original_tex,dst,float(cells),float(rows));
        else SDL_RenderTexture(renderer,original_tex,nullptr,&dst);
        if(menu::Shown())menu::Draw(renderer,ww,wh);
        menu::DrawToast(renderer,ww,wh,SDL_GetTicksNS());
        take_winshot();
        require(SDL_RenderPresent(renderer));
        return true;
    }
    void display_picture(std::span<const uint16_t> cry) override{
        const uint64_t ft_in=SDL_GetTicksNS();
        if(!present_remaster(cry) && !present_original(cry))Window::display_picture(cry);
        if(enhanced_graphics()){ft_crt=ft_flip=ft_before=0;ft_path="plain";frame_time(ft_in);}   // the plain picture his engine shows when no hi-res page is on screen
    }
    // T2KN_WINSHOT=N:file.bmp,... (tests): the window as presented after N vertical blanks (any Graphics).
    std::vector<std::pair<uint64_t,std::string>> winshots;
    void take_winshot(){
        if(winshots.empty() || refreshes<winshots.front().first)return;
        SDL_SetRenderViewport(renderer,nullptr);
        if(SDL_Surface* s=SDL_RenderReadPixels(renderer,nullptr)){
            SDL_SaveBMP(s,winshots.front().second.c_str());SDL_DestroySurface(s);
            std::fprintf(stderr,"winshot %llu: %s\n",(unsigned long long)refreshes,winshots.front().second.c_str());
        }
        winshots.erase(winshots.begin());
    }
    void repaint(){
        if(new_engine() && last_frame.gpu){present_frame();return;}
        if(remaster_cry.empty() || (!present_remaster(remaster_cry) && !present_original(remaster_cry)))present();
    }
    unsigned viewport_width(unsigned base)const override{return enhanced_graphics()?Window::viewport_width(base):base;}
    FeedbackShader* menu_shader() override{
        if(new_engine())return t2kn_gpu::Feedback(*sdl_raster);
        return enhanced_graphics()?Window::menu_shader():nullptr;
    }
    FeedbackShader* feedback_shader() override{
        if(enhanced_engine())return settings::Num("t2k_bicubic_feedback",1)!=0?t2kn_gpu::Feedback(*sdl_raster):nullptr;
        if(new_engine())return t2kn_gpu::Feedback(*sdl_raster);   // the title's history on the GPU, at the pages' resolution
        return enhanced_graphics() && settings::Num("t2k_bicubic_feedback",1)!=0?Window::feedback_shader():nullptr;
    }
    bool enhanced_models() const override{return remaster_engine() || (enhanced_graphics() && settings::Num("t2k_solid_models",1)!=0);}
    bool enhanced_web() const override{return remaster_engine() || (enhanced_graphics() && settings::Num("t2k_vector_web",1)!=0);}
    bool enhanced_stars() const override{return remaster_engine() || (enhanced_graphics() && settings::Num("t2k_photon_stars",1)!=0);}
    unsigned display_rate() const override{const auto cap=settings::Num("t2k_frame_cap",0);
        return cap==30 || cap==60 || cap==120 ? std::min(monitor_millihz,unsigned(cap*1000)) : monitor_millihz;}
    Clock::time_point wall_deadline(uint64_t cycle,unsigned hz) const{
        return start+std::chrono::seconds(cycle/hz)+std::chrono::nanoseconds((cycle%hz)*1000000000/hz);
    }
    // Save states: the menu's request, done by main() between foreground steps.
    menu::Action state_request=menu::kNone;
    unsigned clock_hz=0;   // the game's master clock (logic_refresh's hz)
    // After a load: the game's clock is now at `cycle`; pace from here (wall_deadline counts from start), with no
    // old sound queued and no stick motion carried over.
    void loaded_state(uint64_t cycle){
        if(clock_hz)start=Clock::now()-std::chrono::seconds(cycle/clock_hz)-
                              std::chrono::nanoseconds((cycle%clock_hz)*1000000000/clock_hz);
        samples.clear();SDL_ClearAudioStream(stream);
        input.reset_motion();second_input.reset_motion();
        repaint_requested=true;
    }
    void logic_refresh(uint64_t cycle,unsigned hz) override{
        clock_hz=hz;
        flush_audio();++refreshes;
        std::this_thread::sleep_until(wall_deadline(cycle,hz));
    }
    bool present_at(uint64_t cycle,unsigned hz) override{
        auto deadline=wall_deadline(cycle,hz);
        const auto now=Clock::now();
        const auto period=std::chrono::nanoseconds(1000000000000ull/display_rate());
        // Don't accumulate a backlog of obsolete display deadlines after the
        // window was suspended. Short stalls may drop frames, never indefinitely.
        if(now-deadline>std::chrono::milliseconds(100)){
            start+=now-deadline;deadline=now;
        }
        if(!repaint_requested && now>deadline+period && now-last_picture<std::chrono::milliseconds(50))return false;
        std::this_thread::sleep_until(deadline);
        repaint_requested=false;last_picture=Clock::now();return true;
    }
    std::vector<int16_t> interleaved;
    uint32_t previous=0,blocked=0,blocked_mouse=0;
    SDL_JoystickID multiplayer_primary=0;
    bool last_back=false,last_bksp=false,confirm=false;
    uint64_t last_menu_frame=~uint64_t(0);
    void queue_audio() override {
        interleaved.clear();
        interleaved.reserve(samples.size()*2);
        for(const auto sample:samples){
            interleaved.push_back(sample.left);
            interleaved.push_back(sample.right);
        }
        volume::Put(stream,interleaved.data(),interleaved.size());
    }
    void overlay() override {
        if(menu::Shown())menu::Draw(renderer,960,720);
        menu::DrawToast(renderer,960,720,SDL_GetTicksNS());
        take_winshot();
    }
    void fullscreen(){
        const bool on=!(SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN);
        require(SDL_SetWindowFullscreen(window,on));
        settings::Save("fullscreen",on?"1":"0");
    }
    void pump(){
        SDL_Event e;
        while(SDL_PollEvent(&e)){
            pads::HandleEvent(e);
            if(e.type==SDL_EVENT_WINDOW_EXPOSED || e.type==SDL_EVENT_WINDOW_RESTORED ||
               e.type==SDL_EVENT_WINDOW_FOCUS_GAINED || e.type==SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                repaint_requested=true;
            if(monitor_millihz && (e.type==SDL_EVENT_WINDOW_DISPLAY_CHANGED ||
               e.type==SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED || e.type==SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED))
                use_monitor_clock();
            if(e.type==SDL_EVENT_QUIT)quit=true;
            if(menu::IsOpen() && menu::HandleEvent(e))continue;
            if(e.type!=SDL_EVENT_KEY_DOWN || e.key.repeat)continue;
            if(e.key.scancode==SDL_SCANCODE_ESCAPE && !menu::IsOpen())menu::Open();
            if(e.key.scancode==SDL_SCANCODE_F11)fullscreen();
            if(e.key.scancode==SDL_SCANCODE_F5)settings::Reload();
            if(e.key.scancode==SDL_SCANCODE_F2){
                const auto mode=settings::Str("stick_mode","lr");
                settings::Save("stick_mode",mode=="lr"?"direct":mode=="direct"?"aim":"lr");
            }
        }
    }
    void pause_menu(GameMemory& memory){
        const auto paused=Clock::now();
        const auto controller=settings::Str("controller","auto");
        require(SDL_PauseAudioStreamDevice(stream));
        SDL_SetWindowRelativeMouseMode(window,false);
        input.reset_motion();second_input.reset_motion();
        while(!quit && menu::IsOpen()){
            auto* pad=pads::Current();
            auto nav=menu::ReadNav(pad,SDL_GetKeyboardState(nullptr));
            const auto held=controls::Held(pad);
            const auto pressed=held&~previous;
            previous=held;
            for(int i=0;i<controls::kButtonCount;++i)if(pressed&(1u<<i)){nav.new_button=i;break;}
            switch(const int action=menu::Update(nav,SDL_GetTicksNS())){
            case menu::kQuit:quit=true;break;
            case menu::kReturnToTitle:memory.write_word(0xe9b0,1);memory.write_word(0xe9b6,0);break;
            case menu::kToggleFullscreen:fullscreen();break;
            case menu::kSaveState:case menu::kLoadState:state_request=menu::Action(action);break;
            }
            repaint();
            if(!quit && menu::IsOpen()){SDL_Delay(8);pump();}
        }
        auto* pad=pads::Current();
        if(controller!=settings::Str("controller","auto"))multiplayer_primary=0;
        previous=blocked=controls::Held(pad);
        last_back=pad && SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_BACK);
        last_bksp=controls::KeyDown(SDL_SCANCODE_BACKSPACE);
        blocked_mouse=SDL_GetMouseState(nullptr,nullptr);
        start+=Clock::now()-paused;
        require(SDL_ResumeAudioStreamDevice(stream));
    }
    void sample_input(GameMemory& memory,ControllerMatrix& ports) override {
        pump();
        if(t2kn_remaster::Attached() && !remaster_graphics())t2kn_remaster::Detach(memory);   // (Enhanced: no scan hooks)
        auto* pad=pads::Current();
        const bool back=pad && SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_BACK);
        if(back && !last_back && !menu::IsOpen())menu::Open();
        last_back=back;
        if(menu::IsOpen()){pause_menu(memory);pad=pads::Current();}
        if(quit)return;
        memory.effects.spatial=settings::Num("t2k_spatial_audio",1)!=0;
        memory.effects.limit_effects(settings::Num("t2k_two_effects",0)!=0);
        const bool duel=memory.read_word(0xe99e)!=0;
        if(memory.read_word(0xe384)==2 || duel){
            auto* locked=multiplayer_primary?SDL_GetGamepadFromID(multiplayer_primary):nullptr;
            if(locked)pad=locked;
            else multiplayer_primary=pad?SDL_GetGamepadID(pad):0;
        }else multiplayer_primary=0;
        const auto raw=controls::Held(pad);
        blocked&=raw;
        const auto held=raw&~blocked;
        const auto pressed=held&~previous;
        previous=held;
        const bool bksp=controls::KeyDown(SDL_SCANCODE_BACKSPACE);
        const bool in_menu=input.MenuScreen(memory);
        if(in_menu && ((pressed&2) || (bksp && !last_bksp)))input.MenuBack(memory);
        last_bksp=bksp;
        if(memory.read_word(0xe854) && controls::FnHeld(pressed,t2k_menu::kOption)){
            memory.write_word(0xe9b0,1);
            memory.write_word(0xe9b6,0);
        }
        if(controls::FnHeld(pressed,t2k_menu::kCamera)){
            const int next=(std::clamp(int(settings::Num("camera_view",0)),0,2)+1)%3;
            settings::Save("camera_view",std::to_string(next));
            menu::Toast(std::array{"Camera: standard","Camera: whole web","Camera: close-up"}[next],SDL_GetTicksNS());
        }
        const bool bonus=bonus_motion_picture(memory) && !memory.read_word(0xe9b6);
        input.stick=read_pad(ports.pads[0],pad,in_menu?held&~2u:held,true,!bonus);
        auto* other=pads::Other(pad);
        second_input.stick=read_pad(ports.pads[1],other,other?controls::Held(other)&0xffff:0,false);
        if(duel)second_input.stick.lx=-second_input.stick.lx;
        if(!duel || !other)second_input.reset_motion();
        if(last_menu_frame!=refreshes){
            last_menu_frame=refreshes;
            confirm=input.MenuTick(memory);
        }
        if(confirm)ports.pads[0].press(B::B,true);
        const bool gameplay=memory.read_long(0xe374)==0x80f05e && !memory.read_word(0xe9b6);
        const bool mouse=settings::Num("t2k_mouse",1)>0 && SDL_GetKeyboardFocus()==window;
        if(SDL_GetWindowRelativeMouseMode(window)!=(mouse && (gameplay || bonus)))
            SDL_SetWindowRelativeMouseMode(window,mouse && gameplay);
        float dx=0;
        auto buttons=SDL_GetRelativeMouseState(&dx,nullptr);
        blocked_mouse&=buttons;buttons&=~blocked_mouse;
        if(mouse){
            if(buttons&SDL_BUTTON_LMASK)ports.pads[0].press(B::B,true);
            if(buttons&SDL_BUTTON_RMASK)ports.pads[0].press(B::A,true);
            if(buttons&SDL_BUTTON_MMASK)ports.pads[0].press(B::C,true);
        }
        if(gameplay || (bonus && !memory.read_word(0xe854) && !memory.read_word(0xe382)))input.mouse(mouse?dx:0);
        else input.reset_motion();
        if(gameplay){
            memory.write_word(0xe350,uint16_t(std::clamp(int(settings::Num("camera_view",0)),0,2)));
        }
    }
};

}
