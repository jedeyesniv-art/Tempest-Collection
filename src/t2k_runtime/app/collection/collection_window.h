#pragma once
#include "desktop_window.h"
#include "collection_crt.h"
#ifndef _WIN32
#include "sdl_gpu/crt_sdl_gpu.h"   // (MACOS.md) the CRT on SDL GPU
#endif
#include "vlm_layer.h"   // (Windows: also through triangle_gpu.h)
#include "watchdog.h"
#include "window_start.h"   // (the Mac: fullscreen retried at the first focus)
#include "bonus_course.h"
#include "collection_input.h"
#include "frame_interrupt.h"
#include "controls.h"
#include "menu.h"
#include "pads.h"
#include "t2k_menu.h"
#include "volume.h"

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
    bool remaster()const{return settings::NumOften("t2k_enhanced",2)==2;}
    bool wide_title()const override{return remaster();}   // (collection) owner: Remaster's title wide, as ours was
    // (collection) T2.5K: the light synth shown this refresh - by the Remaster renderer or under Original's picture
    bool vlm_remaster=false,vlm_original=false;
    static float vlm_brightness(){return float(std::clamp(settings::Num("t2k_vlm_bright",1.),.05,1.));}
    t2k_vlm::Motion vlm_motion;
    std::vector<uint32_t> vlm_picture;uint64_t vlm_version=0;int vlm_width=0;
    void touch_up_picture(uint32_t* pixels,unsigned columns,unsigned rows) override{
        vlm_motion.step(vlm_original);
        if(vlm_motion.fade<=0)return;
        auto& layer=t2k_vlm::layer();
        {
            std::lock_guard lock(layer.picture_mutex);
            if(layer.version!=vlm_version && layer.width>0 && layer.picture.size()>=size_t(layer.width)*240){
                vlm_picture.assign(layer.picture.begin(),layer.picture.begin()+ptrdiff_t(layer.width)*240);
                vlm_width=layer.width;vlm_version=layer.version;
            }
        }
        if(vlm_width>0)t2k_vlm::blend(pixels,columns,rows,vlm_picture.data(),vlm_width,vlm_brightness()*vlm_motion.fade,vlm_motion.bend);
    }
    void update_materials(){
        // (collection) TEMPEST 2500: the light synth with its own Graphics choice (t2k_vlm_graphics: Remaster, or
        // Original for a player who asked, 2026-12-13), held in memory only (the settings file keeps the player's native
        // T2K choices); plain native: never the light synth. Again every refresh: Reset all saves.
        if(t2k_vlm::tempest2500){
            const char* graphics=settings::Num("t2k_vlm_graphics",2)==0?"0":"2";
            if(settings::Str("t2k_enhanced","")!=graphics)settings::Set("t2k_enhanced",graphics);
            if(settings::Str("t2k_vlm","")!="1")settings::Set("t2k_vlm","1");
        }else if(settings::Str("t2k_vlm","")!="0")settings::Set("t2k_vlm","0");
        // (collection) T2.5K: the light synth (vlm_layer.h), started on first use - in place of the Remaster stars, or
        // under Original's own picture (touch_up_picture; also where there is no GPU renderer)
        vlm_remaster=vlm_original=false;
        if(settings::NumOften("t2k_vlm",0)!=0 && (!enhanced_graphics() || remaster())){
            auto& vlm=t2k_vlm::layer();
            if(!vlm.tried){   // (the smoke test reads these lines)
                if(vlm.start())std::fprintf(stderr,"light synth: started (%s)\n",t2k_vlm::effect_name(t2k_vlm::effects()[size_t(vlm.chosen.load())]).c_str());
                else{
                    std::fprintf(stderr,"light synth: not started: %s\n",vlm.error.c_str());
                    menu::Toast(vlm.error.empty()?"Light synth failed to start":vlm.error.c_str(),SDL_GetTicksNS());
                }
            }
            if(vlm.running){
                (enhanced_graphics()?vlm_remaster:vlm_original)=true;
                int ww=0,wh=0;
                // Original's picture is 4:3 (bars at the sides of a wider window): the light synth's own 4:3
                if(vlm_original)vlm.side=0;
                else if(SDL_GetWindowSizeInPixels(window,&ww,&wh) && wh>0)vlm.side=t2k_vlm::side_for(float(ww)/float(wh));
            }
        }
#ifdef _WIN32
        auto& m=(private_renderer?*private_renderer:triangles).materials;
#else
        auto& m=triangles.materials;   // (MACOS.md) SDL GPU
#endif
        m.remaster=remaster();
        m.enhanced_crt=settings::Num("t2k_enhanced",2)==1 && settings::Num("t2k_enhanced_crt",0)==2;
        m.light_trails=m.remaster && settings::Num("crt",2)==2 && settings::Num("t2k_trail_layers",1)!=0;
        // (collection, Frogacuda 2026-12-09) Polygon antialiasing, live: off under a CRT (it brings the picture down to
        // the old lines, so the AA can't be seen). T2KN_MSAA=4/2/1 overrides (tests).
        {
            const bool crt_on=m.remaster?settings::Num("crt",2)!=0:m.enhanced_crt;
            const int n=SDL_getenv("T2KN_MSAA")?SDL_atoi(SDL_getenv("T2KN_MSAA")):crt_on?1:int(settings::Num("t2k_antialias",4));
            m.polygon_samples=n>=4?4u:n>=2?2u:1u;
        }
        if(m.enhanced_crt){
            SDL_FRect view{};
            if(SDL_GetRenderLogicalPresentationRect(renderer,&view) && view.w>0 && view.h>0 && picture_columns){
                m.polygon_width=std::max(1,int(std::lround(384.*view.w*picture_spill/picture_columns)));   // (collection) the picture's width
                m.polygon_height=std::max(1,int(std::lround(280.*view.h/shown_rows())));   // (collection) the rows shown
            }
        }
        // (collection) T2.5K: the light synth in place of the Remaster stars
        m.vlm=0;
        if(vlm_remaster){
            m.vlm=vlm_brightness();
            m.web_clear=float(std::clamp(settings::Num("t2k_web_clear",30.),0.,90.)/100);
        }
        if(!m.remaster)return;
        auto read=[](const char* key,double value,double lo,double hi){return float(std::clamp(settings::Num(key,value),lo,hi));};
        m.particle=read("remaster_particle_size",1.4,.5,3);
        m.spawn=read("remaster_spawn_size",2.5,.5,3);
        m.bolt=read("remaster_bolt_width",2,0,5);
        m.bolt_glow=settings::Num("remaster_bolt_glow",1)!=0;
        m.shot_glow=read("remaster_shot_glow",.5,0,3);
        m.shot_size=read("remaster_shot_size",.5,0,2);
        m.power_floor=read("remaster_pup_floor",.7,0,1);
        m.power_glow=read("remaster_pup_glow",1,0,3);
        m.line=read("remaster_line_width",1.5,.5,5);
    }
    void use_monitor_clock(){
        update_materials();
        auto* mode=SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
        double hz=60;
        if(mode && mode->refresh_rate_numerator>0 && mode->refresh_rate_denominator>0)
            hz=double(mode->refresh_rate_numerator)/mode->refresh_rate_denominator;
        else if(mode && mode->refresh_rate>0)hz=mode->refresh_rate;
        monitor_millihz=unsigned(std::lround(std::clamp(hz,1.,1000.)*1000));
    }
    bool enhanced_graphics()const override{return Window::enhanced_graphics() && settings::NumOften("t2k_enhanced",2)!=0;}
    unsigned viewport_width(unsigned base)const override{return enhanced_graphics()?Window::viewport_width(base):base;}
    FeedbackShader* menu_shader() override{return enhanced_graphics()?Window::menu_shader():nullptr;}
    FeedbackShader* feedback_shader() override{
        return enhanced_graphics() && (remaster() || settings::NumOften("t2k_bicubic_feedback",1)!=0)?Window::feedback_shader():nullptr;
    }
    bool enhanced_models() const override{return enhanced_graphics() && (remaster() || settings::NumOften("t2k_solid_models",1)!=0);}
    bool enhanced_web() const override{return enhanced_graphics() && (remaster() || settings::NumOften("t2k_vector_web",1)!=0);}
    bool enhanced_stars() const override{return enhanced_graphics() && (remaster() || settings::NumOften("t2k_photon_stars",1)!=0);}
    unsigned display_rate() const override{const auto cap=settings::NumOften("t2k_frame_cap",0);
        return cap==30 || cap==60 || cap==120 ? std::min(monitor_millihz,unsigned(cap*1000)) : monitor_millihz;}
    Clock::time_point wall_deadline(uint64_t cycle,unsigned hz) const{
        return start+std::chrono::seconds(cycle/hz)+std::chrono::nanoseconds((cycle%hz)*1000000000/hz);
    }
    menu::Action state_request=menu::kNone;
    unsigned clock_hz=0;
    void loaded_state(uint64_t cycle){
        if(clock_hz)start=Clock::now()-std::chrono::seconds(cycle/clock_hz)-
                              std::chrono::nanoseconds((cycle%clock_hz)*1000000000/clock_hz);
        crt.reset();
        samples.clear();SDL_ClearAudioStream(stream);
        input.reset_motion();second_input.reset_motion();
        repaint_requested=true;
    }
    void logic_refresh(uint64_t cycle,unsigned hz) override{
        update_materials();
        clock_hz=hz;
        flush_audio();++refreshes;
        // (tests) T2KN_TEST_STEP_MS=X: X ms of busy work every game step (a Deck-like step); T2KN_TEST_STALL=N: one
        // 400 ms stall at game step N (a slow screen) - for the "stuck at 60 after a dip" check
        if(static const double busy=SDL_getenv("T2KN_TEST_STEP_MS")?SDL_atof(SDL_getenv("T2KN_TEST_STEP_MS")):0;busy>0){
            const auto until=Clock::now()+std::chrono::microseconds(int64_t(busy*1000));while(Clock::now()<until){}
        }
        if(static const uint64_t stall=SDL_getenv("T2KN_TEST_STALL")?uint64_t(SDL_atoi(SDL_getenv("T2KN_TEST_STALL"))):0;stall && refreshes==stall)
            std::this_thread::sleep_for(std::chrono::milliseconds(SDL_getenv("T2KN_TEST_STALL_MS")?SDL_atoi(SDL_getenv("T2KN_TEST_STALL_MS")):400));
        const auto before=Clock::now();
        std::this_thread::sleep_until(wall_deadline(cycle,hz));
        logic_waited+=std::chrono::duration<double,std::milli>(Clock::now()-before).count();
    }
    // (collection) the picture schedule (CartridgeRuntime::service_presentation). T2KN_OLD_SCHEDULE=1 (tests): 2.0.3's.
    static bool old_schedule(){static const bool old=std::getenv("T2KN_OLD_SCHEDULE")!=nullptr;return old;}
    uint64_t wall_cycle(unsigned hz) override{
        if(old_schedule())return 0;
        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
        return ns<=0?0:uint64_t(ns/1000000000)*hz+uint64_t(ns%1000000000)*hz/1000000000;
    }
    // 34 ms = a picture for every two game steps at least: when the game step itself is what is slow, skipping
    // pictures can't catch up (19 ms test step: 13 pictures a second at 81% speed with 50 ms here)
    bool picture_due() override{return repaint_requested || Clock::now()-last_picture>std::chrono::milliseconds(34);}
    double logic_waited=0,held_back=0;
    double logic_wait_ms() override{return logic_waited;}
    Pacing take_pacing() override{
        Pacing p{presents_made,present_ms_sum,present_ms_worst,held_back};
        presents_made=0;present_ms_sum=present_ms_worst=held_back=0;
#ifdef _WIN32
        // (collection) the main thread's time on a CPU (kernel + user): well under its busy wall time = it waits
        FILETIME made,gone,kernel,user;
        if(GetThreadTimes(GetCurrentThread(),&made,&gone,&kernel,&user)){
            const auto ticks=[](const FILETIME& f){return (uint64_t(f.dwHighDateTime)<<32)|f.dwLowDateTime;};
            const double ms=double(ticks(kernel)+ticks(user))/10000.;
            p.thread_cpu_ms=ms-thread_cpu_seen;thread_cpu_seen=ms;
        }
#else
        // (MACOS.md) the same from the thread's CPU clock
        if(timespec t{};clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)==0){
            const double ms=double(t.tv_sec)*1000.+double(t.tv_nsec)/1e6;
            p.thread_cpu_ms=ms-thread_cpu_seen;thread_cpu_seen=ms;
        }
#endif
        return p;
    }
    double thread_cpu_seen=0;
    double lateness_sum=0;unsigned lateness_count=0;   // (collection) the rate watch's "ms behind"
    double take_lateness() override{const double v=lateness_count?lateness_sum/lateness_count:0;lateness_sum=0;lateness_count=0;return v;}
    bool present_at(uint64_t cycle,unsigned hz) override{
        auto deadline=wall_deadline(cycle,hz);
        const auto now=Clock::now();
        const auto period=std::chrono::nanoseconds(1000000000000ull/display_rate());
        // Don't accumulate a backlog of obsolete display deadlines after the
        // window was suspended. Short stalls may drop frames, never indefinitely.
        // (collection) Nor fall more than a display period behind: where presenting waits for the screen (the Steam
        // Deck) pictures can't come faster than the screen to catch up, so after one slow moment the schedule stayed
        // 16-20 ms behind and 13-17 pictures a second were dropped for minutes, until a state save's stall reset it
        // (owner, 2026-12-12). 2.0.3 restarted the whole schedule from a picture more than a period late - the game
        // lost that moment each time, which in a heavy scene (the bonus tunnel on the Deck) ran it 15-25% slow and
        // broke the music up (owner, 2026-12-15). Now CartridgeRuntime::service_presentation skips the late pictures
        // instead and re-times the next from the wall clock; the game clock moves only after a stall over 100 ms.
        if(now-deadline>(old_schedule()?period:std::chrono::nanoseconds(std::chrono::milliseconds(100)))){
            held_back+=std::chrono::duration<double,std::milli>(now-deadline).count();
            start+=now-deadline;deadline=now;
        }
        lateness_sum+=std::max(0.,std::chrono::duration<double,std::milli>(now-deadline).count());++lateness_count;
        // (collection) A late picture is dropped only when the last one went out less than 3/4 of a display period ago
        // (two in one refresh). It was "within 50 ms": on the Steam Deck, where presenting waits for the screen,
        // once the pictures were late (a slow screen: a failed bonus round) they stayed late and about every other one
        // was dropped for good - 46-55 a second of 90 (owner, 2026-12-12; the "pictures:" log line). T2KN_OLD_DROP=1
        // (tests): the old rule.
        static const bool old_drop=std::getenv("T2KN_OLD_DROP")!=nullptr;
        const auto spacing=old_drop?std::chrono::nanoseconds(std::chrono::milliseconds(50)):period*3/4;
        if(!repaint_requested && now>deadline+period && now-last_picture<spacing)return false;
        flush_audio();   // (collection) the sound up to this picture goes out before its present can wait for the screen
        {profile::Waiting wait;std::this_thread::sleep_until(deadline);}   // (collection) T2KN_SAMPLE
        // (tests) T2KN_TEST_PICTURE_MS=X: X ms of busy work for every picture shown (a screen the GPU can't keep up with)
        if(static const double busy=SDL_getenv("T2KN_TEST_PICTURE_MS")?SDL_atof(SDL_getenv("T2KN_TEST_PICTURE_MS")):0;busy>0){
            const auto until=Clock::now()+std::chrono::microseconds(int64_t(busy*1000));while(Clock::now()<until){}
        }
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
        audio_pace::Put(interleaved.data(),interleaved.size());   // (through volume::Put)
        audio_pace::Tick();
        t2k_vlm::layer().push(interleaved.data(),samples.size(),mix_rate);   // (collection) T2.5K: the light synth hears T2K
    }
    CollectionCrt crt;
    int crt_graphics=-1;
#ifndef _WIN32
    CrtSdlGpu gpu_crt;   // (MACOS.md) the CRT on SDL GPU
    int crt_graphics_gpu=-1;
#endif
    SDL_Texture* filter_picture(SDL_Texture* picture)override{
        int graphics=int(settings::NumOften("t2k_enhanced",2));
        if(crt_graphics!=graphics){crt.reset();crt_graphics=graphics;}
        int mode=graphics==2?int(settings::NumOften("crt",2)):graphics==0?int(settings::NumOften("t2k_original_crt",0)):0;
        const bool layered=graphics==1 && settings::NumOften("t2k_enhanced_crt",0)==2;
        if(layered)mode=2;
        const bool light_layer=graphics==2 && mode==2 && settings::NumOften("t2k_trail_layers",1)!=0;
#ifdef _WIN32
        ID3D11Texture2D* lights=nullptr;
        ID3D11Texture2D *raster=nullptr,*web=nullptr,*stars=nullptr;
        if(layered || light_layer){
            auto* frame=dynamic_cast<const D3dPicture*>(displayed_frame.get());
            if(layered && frame && frame->has_raster){raster=frame->raster_texture.Get();web=frame->web_texture.Get();stars=frame->star_texture.Get();}
            if(frame && frame->has_light_feed)lights=frame->light_texture.Get();
        }
        crt.zoom=float(picture_zoom());crt.spill=float(picture_spill);   // (collection) the picture is drawn larger than the presentation (present)
        {int ow=0,oh=0;SDL_GetRenderOutputSize(renderer,&ow,&oh);crt.fraction=float(render_fraction(oh));}   // (collection) Render resolution
        return crt.filter(renderer,picture,lights,mode,picture_columns,pal?280:240,light_layer || layered,layered,raster,web,stars);
#else
        // (MACOS.md) crt_sdl_gpu.h: the same passes on SDL GPU, fed with textures of ours (gpu_source)
        if(crt_graphics_gpu!=graphics){gpu_crt.reset();crt_graphics_gpu=graphics;}
        if(!mode)return picture;
        GpuImage lights,raster,web,stars;
        if(layered || light_layer){
            auto* frame=dynamic_cast<const SdlGpuPicture*>(displayed_frame.get());
            if(layered && frame && frame->has_raster){
                raster={frame->raster.texture,frame->width,frame->height};
                web={frame->web.texture,frame->width,frame->height};
                stars={frame->star.texture,frame->width,frame->height};
            }
            if(frame && frame->has_light_feed)lights={frame->light.texture,frame->light_width,frame->light_height};
        }
        gpu_crt.zoom=float(picture_zoom());gpu_crt.spill=float(picture_spill);
        {int ow=0,oh=0;SDL_GetRenderOutputSize(renderer,&ow,&oh);gpu_crt.fraction=float(render_fraction(oh));}
        auto* filtered=gpu_crt.filter(renderer,triangles.work(),gpu_source(picture),lights,mode,int(picture_columns),pal?280:240,
                                      light_layer || layered,layered,raster,web,stars);
        return filtered?filtered:picture;
#endif
    }
    void overlay() override {
        if(menu::Shown())menu::Draw(renderer,960,720);
        menu::DrawToast(renderer,960,720,SDL_GetTicksNS());
        take_winshot();
    }
    // (collection) T2KN_WINSHOT=N:file.bmp,... (tests): the window as presented after N vertical blanks.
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
    // (collection) T2KN_FRAMETIMES[=MS] (tests): each gap between presented pictures over MS (default 20) logged,
    // with a count at exit.
    uint64_t ft_last=0,ft_frames=0,ft_slow=0;
    const bool ft_on=SDL_getenv("T2KN_FRAMETIMES")!=nullptr;
    const uint64_t ft_limit=uint64_t((ft_on && SDL_atof(SDL_getenv("T2KN_FRAMETIMES"))>1?SDL_atof(SDL_getenv("T2KN_FRAMETIMES")):20)*1e6);
    void did_present() override{
        watchdog::Alive();   // (collection) watchdog.h
        if(!ft_on)return;
        const uint64_t now=SDL_GetTicksNS();
        ++ft_frames;
        namespace pf=tempest2000::profile;
        if(!pf::active){pf::active=true;pf::since=pf::Clock::now();pf::current=pf::Work::other;}
        pf::charge(pf::Clock::now());
        if(ft_last && now-ft_last>ft_limit){
            ++ft_slow;std::fprintf(stderr,"frametime: %.1f ms at %.2f s\n",(now-ft_last)/1e6,now/1e9);
            // where the frame's time went (the game thread's work kinds, ms; stages, ms)
            static const char* work[]={"other","session","device_step","presentation","snapshot","world","objects","web","effects","raster","measured"};
            static const char* stage[]={"logic_wait","picture_wait","photons","worker_join","object_scan","expand","upload","present","text","worker_a","worker_b"};
            std::fprintf(stderr,"  work:");
            for(unsigned i=0;i<unsigned(pf::Work::count);++i){const double ms=(pf::counters.exclusive_ns[i]-ft_work[i])/1e6;if(ms>=1)std::fprintf(stderr," %s %.1f",work[i],ms);}
            std::fprintf(stderr,"\n  stage:");
            for(unsigned i=0;i<pf::count;++i){const double ms=(pf::counters.us[i]-ft_stage[i])/1e3;if(ms>=1)std::fprintf(stderr," %s %.1f",stage[i],ms);}
            std::fprintf(stderr,"\n");
        }
        ft_work=pf::counters.exclusive_ns;ft_stage=pf::counters.us;
        ft_last=now;
    }
    std::array<int64_t,unsigned(tempest2000::profile::Work::count)> ft_work{};
    std::array<int64_t,tempest2000::profile::count> ft_stage{};
    void fullscreen(){
        const bool on=!(SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN);
        require(SDL_SetWindowFullscreen(window,on));
        settings::Save("fullscreen",on?"1":"0");
    }
    void pump(){
        render_cap=std::clamp(int(settings::Num("t2k_render_res",0)),0,4320);   // (collection) Render resolution
        // (collection) no pointer over the window (menus are pad / keyboard; play uses relative mouse); shown again
        // while the window is out of focus, as in the other games
        if(const bool focused=SDL_GetKeyboardFocus()==window;focused==SDL_CursorVisible())
            focused?SDL_HideCursor():SDL_ShowCursor();
        SDL_Event e;
        while(SDL_PollEvent(&e)){
            pads::HandleEvent(e);winstart::OnEvent(window,e);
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
            switch(const int action=menu::Update(nav,SDL_GetTicksNS());action){
            case menu::kSaveState:case menu::kLoadState:state_request=menu::Action(action);break;
            case menu::kQuit:quit=true;break;
            case menu::kReturnToTitle:memory.write_word(0xe9b0,1);memory.write_word(0xe9b6,0);break;
            case menu::kToggleFullscreen:fullscreen();break;
            case t2k_menu::kCheatWarp:   // (collection) warpy = -1: a warp at the end of this level (t2k.cpp CheatWarp)
                memory.write_word(0xe8c4,0xffff);menu::Toast("Warp after this level",SDL_GetTicksNS());break;
            }
            present();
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
    // (tests) T2KN_VLM_REROLL=N: one reroll at refresh N
    bool reroll_test(){static const char* e=SDL_getenv("T2KN_VLM_REROLL");static bool done=false;
        if(!e || done || refreshes<uint64_t(SDL_atoi(e)))return false;done=true;return true;}
    // (tests) T2KN_PRESS=R:fn,... (fn = fire / jump / zap / option / pause / camera): that function held for 4
    // refreshes from refresh R, as a keyboard key would be; R-E:fn holds it from R to E. left / right: the stick
    // pushed that way (bits 30 / 31, taken out before the controls see them); up / down: bits 28 / 29;
    // dleft / dright: the d-pad (bits 26 / 27)
    uint32_t press_test(){
        static const char* e=SDL_getenv("T2KN_PRESS");
        if(!e)return 0;
        static const char* names[]={"","fire","jump","zap","option","pause","camera","left","right","up","down","dleft","dright"};
        uint32_t bits=0;
        for(const char* p=e;*p;){
            const auto at=uint64_t(SDL_atoi(p));
            const char* colon=SDL_strchr(p,':');if(!colon)break;
            const char* dash=SDL_strchr(p,'-');
            const auto until=dash && dash<colon?uint64_t(SDL_atoi(dash+1))+1:at+4;
            const char* end=SDL_strchr(colon,',');
            const std::string name(colon+1,end?end:colon+1+SDL_strlen(colon+1));
            for(int f=1;f<13;++f)if(name==names[f] && refreshes>=at && refreshes<until)
                bits|=f==7?1u<<30:f==8?1u<<31:f==9?1u<<28:f==10?1u<<29:f==11?1u<<26:f==12?1u<<27:1u<<(f+controls::kKeyBit);
            if(!end)break;p=end+1;
        }
        return bits;
    }
    // (collection) T2.5K: the claw's movement steers the light synth (vlm_layer.h steers_vertically). The claw's
    // lane position (16.16) is read each refresh; it moves at the game's rate, so a direction is held 100 ms after
    // the last step. Wraps on closed webs.
    uint64_t last_mouse_test=0,last_claw_log=0;
    uint32_t stars_seen=0;
    int32_t last_claw_pos=0;GameAddress last_claw=0;int steer_dir=0;long long steer_ns=0;
    void steer_light_synth(GameMemory& memory){
        auto& layer=t2k_vlm::layer();
        if(!layer.running)return;
        const auto routine=memory.read_long(0xe326);
        // leaving a web (departure, hyperspace) and the arrival's flash: the warp held until the flash has gone, then
        // it slams back; the whole arrival (the next web flying in) keeps the light synth up though stars pause
        const bool arriving=routine==0x80d518;
        layer.warping=!memory.read_word(0xe854) && (routine==0x80d474 || routine==0x80d4d4 || (arriving && memory.read_long(0xdffc)));
        layer.arriving=arriving;
        const auto claw=memory.read_long(0xcb08);
        const bool active=memory.read_long(0xe374)==0x80f05e && !memory.read_word(0xe9b6) && !memory.read_word(0xe854) &&
            claw && claw+64<GameMemory::ram_size && memory.read_word(claw+54)==16;
        const auto now=t2k_vlm::now_ns();
        if(active){
            const auto pos=int32_t(memory.read_long(claw+16));
            if(claw==last_claw && pos!=last_claw_pos){
                int64_t d=int64_t(pos)-last_claw_pos;
                const int64_t span=int64_t(memory.read_word(0xc990))<<16;
                if(memory.read_word(0xdb3e) && span){if(d>span/2)d-=span;else if(d<-span/2)d+=span;}
                if(d){steer_dir=d>0?1:-1;steer_ns=now;}
            }
            last_claw_pos=pos;
        }
        last_claw=active?claw:0;
        layer.steer=active && now-steer_ns<100000000?steer_dir:0;
    }
    void sample_input(GameMemory& memory,ControllerMatrix& ports) override {
        pump();
        auto* pad=pads::Current();
        const bool back=pad && SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_BACK);
        if(back && !last_back && !menu::IsOpen())menu::Open();
        last_back=back;
        if(menu::IsOpen()){pause_menu(memory);pad=pads::Current();}
        if(quit)return;
        memory.effects.spatial=settings::Num("t2k_spatial_audio",1)!=0;
        memory.effects.mute_music=settings::Num("jukebox_in_game",0)!=0;   // (the menu's "Jukebox plays during gameplay")
        t2k_vlm::layer().level=memory.read_word(0x83ee);   // (collection) T2.5K: cwave, the light synth's effect
        steer_light_synth(memory);
        memory.effects.limit_effects(settings::Num("t2k_two_effects",0)!=0);
        const bool duel=memory.read_word(0xe99e)!=0;
        if(memory.read_word(0xe384)==2 || duel){
            auto* locked=multiplayer_primary?SDL_GetGamepadFromID(multiplayer_primary):nullptr;
            if(locked)pad=locked;
            else multiplayer_primary=pad?SDL_GetGamepadID(pad):0;
        }else multiplayer_primary=0;
        const auto test=press_test();
        const auto raw=controls::Held(pad)|(test&~(63u<<26));
        blocked&=raw;
        const auto held=raw&~blocked;
        const auto pressed=held&~previous;
        previous=held;
        const bool bksp=controls::KeyDown(SDL_SCANCODE_BACKSPACE);
        const bool in_menu=input.MenuScreen(memory);
        if(in_menu && ((pressed&2) || (bksp && !last_bksp)))input.MenuBack(memory);
        last_bksp=bksp;
        // (collection) T2.5K: Option (Y) in play = another light synth effect, at random
        if(t2k_vlm::layer().running && (vlm_remaster || vlm_original) && !memory.read_word(0xe854) &&
           memory.read_long(0xe374)==0x80f05e && !memory.read_word(0xe9b6) &&
           (controls::FnHeld(pressed,t2k_menu::kOption) || reroll_test()))
        {const auto name=t2k_vlm::layer().reroll();std::fprintf(stderr,"light synth: %s\n",name.c_str());
            menu::Toast("Light synth: "+name,SDL_GetTicksNS());}
        if(memory.read_word(0xe854) && controls::FnHeld(pressed,t2k_menu::kOption)){
            tempest2000::leave_pause(memory);   // (collection) the fade to the title must not start paused (owner: crash, 2026-12-09)
            memory.write_word(0xe9b0,1);
            memory.write_word(0xe9b6,0);
        }
        if(controls::FnHeld(pressed,t2k_menu::kCamera)){
            const int next=(std::clamp(int(settings::Num("camera_view",0)),0,2)+1)%3;
            settings::Save("camera_view",std::to_string(next));
            menu::Toast(std::array{"Camera: standard","Camera: whole web","Camera: close-up"}[next],SDL_GetTicksNS());
        }
        const bool bonus=bonus_motion_picture(memory) && !memory.read_word(0xe9b6);
        t2k_vlm::layer().bonus=bonus_motion_picture(memory);   // (collection) T2.5K: no light synth in bonus rounds
        // (collection) T2.5K, Original graphics: the game's stars left out while the light synth plays (game_memory.h);
        // a star draw left out counts as stars hidden, as the Remaster renderer's (the light synth fades in on it)
        tempest2000::skip_stars=vlm_original && !t2k_vlm::layer().bonus;
        if(const auto n=tempest2000::stars_skipped.load();n!=stars_seen){stars_seen=n;t2k_vlm::layer().last_stars_ns=t2k_vlm::now_ns();}
        input.stick=read_pad(ports.pads[0],pad,in_menu?held&~2u:held,true,!bonus);
        if(test>>30&1)input.stick.lx=-1;
        if(test>>31&1)input.stick.lx=1;
        if(test>>26&3){input.stick.digital=true;ports.pads[0].press(arrows[test>>26&1?0:1],true);}
        if(test>>28&1)ports.pads[0].press(arrows[2],true);   // (tests) up / down
        if(test>>29&1)ports.pads[0].press(arrows[3],true);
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
        const bool mouse=settings::Num("t2k_mouse",1)>0 && (SDL_GetKeyboardFocus()==window || SDL_getenv("T2KN_MOUSE"));
        if(SDL_GetWindowRelativeMouseMode(window)!=(mouse && (gameplay || bonus)))
            SDL_SetWindowRelativeMouseMode(window,mouse && (gameplay || bonus));
        float dx=0;
        auto buttons=SDL_GetRelativeMouseState(&dx,nullptr);
        // (tests) T2KN_MOUSE=R-E:N: N counts of a spinner each refresh from R to E; T2KN_CLAW_LOG=1: the claw's lane, logged
        if(static const char* e=SDL_getenv("T2KN_MOUSE");e){
            int from=0,to=0,n=0;
            if(std::sscanf(e,"%d-%d:%d",&from,&to,&n)==3 && last_mouse_test!=refreshes && refreshes>=uint64_t(from) && refreshes<uint64_t(to))dx+=float(n);
            last_mouse_test=refreshes;
        }
        if(static const bool log=SDL_getenv("T2KN_CLAW_LOG")!=nullptr;log && gameplay && last_claw_log!=refreshes){
            last_claw_log=refreshes;
            if(const auto claw=memory.read_long(0xcb08);claw && claw+64<GameMemory::ram_size)
                std::fprintf(stderr,"claw %llu %llu %.4f of %d%s\n",(unsigned long long)refreshes,(unsigned long long)SDL_GetTicks(),
                    int32_t(memory.read_long(claw+16))/65536.0,int(memory.read_word(0xc990)),memory.read_word(0xdb3e)?" closed":"");
        }
        blocked_mouse&=buttons;buttons&=~blocked_mouse;
        if(mouse){
            if(buttons&SDL_BUTTON_LMASK)ports.pads[0].press(bonus?B::Down:B::B,true);
            if(buttons&SDL_BUTTON_RMASK)ports.pads[0].press(bonus?B::Up:B::A,true);
            if(buttons&SDL_BUTTON_MMASK)ports.pads[0].press(B::C,true);
        }
        if(gameplay || (bonus && !memory.read_word(0xe854) && !memory.read_word(0xe382)))input.mouse(mouse?dx:0);
        else input.reset_motion();
        if(gameplay){
            memory.write_word(0xe350,uint16_t(std::clamp(int(settings::Num("camera_view",0)),0,2)));
        }
        // (collection) Bonus round height, as the emulated T2K (t2k.cpp BeforeFrame): pushing stops at +-40 in the
        // original (iycon limits +-$1400000) though rings go up to +-112; Full range = +-120. Static data the game
        // never writes, so written every frame (turning it off restores the original at once).
        const int32_t height=settings::Num("t2k_bonus_height",0)!=0?0x3C00000:0x1400000;
        memory.write_long(0x7d0c,uint32_t(height));memory.write_long(0x7d10,uint32_t(-height));
        // (collection) CHEATS, as the emulated T2K (t2k.cpp BeforeFrame): keypad cheats (chenable: Option skips a
        // level, 6 warps), infinite Superzapper (szap_avail: always a full one left), Beastly earned (system flags bit 2),
        // every start level (t2k_max / trad_max; game over keeps only the level reached, end_game.cpp).
        if(settings::Num("cheat_keys",0)!=0)memory.write_word(0xeaa4,1);
        if(settings::Num("cheat_inf_zap",0)!=0 && int16_t(memory.read_word(0xca68))<1)memory.write_word(0xca68,1);
        if(settings::Num("cheat_beastly",0)!=0)memory.write_byte(0x80b0,uint8_t(memory.read_byte(0x80b0)|4));
        if(settings::Num("cheat_levels",0)!=0){
            if(int16_t(memory.read_word(0xe9ee))<98)memory.write_word(0xe9ee,98);
            if(int16_t(memory.read_word(0xe9f2))<98)memory.write_word(0xe9f2,98);
        }
        memory.forced_bonus_round=int(std::clamp(settings::Num("cheat_bonus_round",0),0.,3.));
    }
};

}
