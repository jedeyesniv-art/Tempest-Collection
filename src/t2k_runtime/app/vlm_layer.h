#pragma once
// (collection) T2.5K: Jeff Minter's Virtual Light Machine (VLM-1, the Jaguar CD's light synth, 1994) playing to
// T2K's own sound in place of the starfield. The VLM is Lightsynth's native one (src/vlm, MIT-0: no emulator), its
// core read from the player's VirtualLightMachine.jag (mwenge's free build of the published source; never shipped).
// It runs on its own thread at 60 Hz (the Jaguar's rate); the renderer (triangle_gpu.h) hides the Remaster stars and
// lays the newest picture under the scanned picture wherever stars were shown in the last moment.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "vlm_cart.h"
#include "vlm_engine.h"

namespace t2k_vlm {

// TEMPEST 2500 (t2k_native.exe --t2500, the launcher's third T2K choice): the light synth always, in Remaster or (its
// menu's Graphics, t2k_vlm_graphics) Original graphics.
// Plain native T2K (no flag) never shows it.
inline bool tempest2500=false;

using Clock=std::chrono::steady_clock;
inline long long now_ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();}

// The VLM's picture is 326 x 240 shown as 4:3: the columns more each side for a picture of this aspect.
inline int side_for(float aspect){
    constexpr float pixel_aspect=(4.f/3.f)*240.f/326.f;
    const int cols=int(aspect*240.f/pixel_aspect+.5f);
    return std::clamp((cols-326+1)/2,0,vlm_engine::Engine::kMaxSide);
}

// The effects in play: banks 1-9 without the near-black ones and the owner's vetoes (below). Names: Lightsynth vlm_fx.
struct Effect{int bank,effect;};
// (owner, 2026-12-09: "play will also affect the background") the claw's left / right movement is the VLM's d-pad
// (its interactor, VLM mode). Measured (every effect, same music, a direction held 3 s vs none): 34 of 81 effects
// follow it, nearly all on left / right only; these few follow only up / down, so for them the claw's left / right
// is sent as up / down. (1-7 Orange Bloom: up 55 vs right 6; 1-9 Ember Pentagram: up 14, right 0.)
inline bool steers_vertically(Effect e){return e.bank==0 && (e.effect==7 || e.effect==9);}
inline std::string effect_name(Effect e){
    static const char* const names[9][9]={
        {"Pink Star Mandala","Blue Flower Wheel","Jewelled Kaleidoscope","Violet Starburst","Cyan Diamond Rings",
         "Golden Lattice","Orange Bloom","Green Fireflies","Ember Pentagram"},
        {"Purple Star Blades","Spark Scatter","Red Moth","Blue Lotus Pool","Pink Sunwheel","Neon Horizon",
         "Teal Star Lattice","Lime Hexagram","Octagon Ring"},
        {"Spinning Star","Colour Bars","Shattered Rainbow","Rainbow Frames","Melting Spectrum","Light Beam",
         "Blue Whirlpool","Psychedelic Vortex","Flower Power Swirl"},
        {"Green Pulse Tunnel","Confetti Cloud","Rainbow Nautilus","Comet Streak","Paint Splash","Blue Spider Web",
         "Magenta Pinwheel","Blue Petal Cross","Pink Tidal Smear"},
        {"Ice Fountain","Fire Fern","Rainbow Wheel","Pink Pentacle","Wave Strata","Teal Starburst Grid",
         "Golden Arch","Blue Cascade","Spectrum Curtain"},
        {"Butterfly Dots","Dot Wings","Dot Globe","Sunflower","Mirror Twins","Yellow Propeller",
         "Coral Kaleidoscope","Spiral Galaxy","Sun Swirl"},
        {"Fountain Glow","Twisting Ribbon","Rose Cross","Dot Whirlwind","Phoenix Wings","Fire Cross",
         "Rising Streams","Blue Pinwheel","Golden Quartet"},
        {"Amethyst Fronds","Sunflower Rays","Neon Eye","Dust Storm","Spirograph Rings","Pink Mosaic","Lace Wings",
         "Pinwheel Knot","Cyan Knotwork"},
        {"Stardust","Night Lattice","Ghost Mandala","Ghost Web","Deep Night","Midnight","Violet X","Faint Dust",
         "Shard Mirror"}};
    return std::to_string(e.bank+1)+"-"+std::to_string(e.effect)+"  "+names[e.bank][e.effect-1];
}
// Never destroyed (2026-12-11): built after layer(), a normal static went first at exit while the light synth's worker
// still read it (crash on quitting TEMPEST 2500: effects()[i] through a freed vector).
inline const std::vector<Effect>& effects(){
    static const std::vector<Effect>& list=*new std::vector<Effect>([]{
        std::vector<Effect> l;
        // Left out: the near-black six (Lightsynth vlm_fx::Dark: 3-1 6-1 2-3 1-9 6-6 7-8) and the owner's vetoes
        // (2026-12-09: 3-2 3-4 4-1 4-5 9-5 9-6 - 9-5 / 9-6 confirmed 2026-12-11 - and all of bank 10, the Jaguar logo
        // over the effect, never offered).
        const Effect dark[]={{2,1},{5,1},{1,3},{0,9},{5,6},{6,8},{2,2},{2,4},{3,1},{3,5},{8,5},{8,6}};
        for(int b=0;b<9;++b)for(int e=1;e<=9;++e)
            if(std::none_of(std::begin(dark),std::end(dark),[&](const Effect& d){return d.bank==b && d.effect==e;}))
                l.push_back({b,e});
        return l;
    }());
    return list;
}
// Another effect at random from effects() (the vetoes already out), never the one shown (owner: random each level
// and on Y).
inline int random_effect(std::mt19937& random,int not_this){
    const int n=int(effects().size());
    if(not_this<0)return std::uniform_int_distribution<int>(0,n-1)(random);
    std::uniform_int_distribution<int> pick(0,n-2);
    int i=pick(random);if(i>=not_this)++i;
    return i;
}

struct Layer{
    // Set by the front end
    std::vector<std::filesystem::path> search;   // folders that may hold VirtualLightMachine.jag
    std::atomic<int> level{0},side{0};
    std::atomic<long long> last_stars_ns{0};      // the renderer: when stars were last hidden
    std::atomic<bool> bonus{false};               // a bonus round: its own stars, no light synth (owner: chill)
    std::atomic<int> chosen{0};                   // the effect shown (index in effects())
    std::atomic<bool> arriving{false};            // the next web flying in: shown even while the stars pause
    std::atomic<bool> warping{false};             // leaving a web (departure, hyperspace): the picture pulls away
    std::atomic<int> steer{0};                    // the claw moving: -1 one way, 1 the other, 0 still (the d-pad)
    // The newest picture (0x00RRGGBB, width x 240)
    std::mutex picture_mutex;
    std::vector<uint32_t> picture;
    int width=0;
    uint64_t version=0;

    bool tried=false,running=false;
    std::string error;

    bool start(){
        if(tried)return running;
        tried=true;
        std::vector<uint8_t> jag;
        for(const auto& dir:search){
            std::ifstream in(dir/"VirtualLightMachine.jag",std::ios::binary);
            if(!in)continue;
            jag.assign(std::istreambuf_iterator<char>(in),{});
            if(!jag.empty())break;
        }
        if(jag.empty()){error="Light synth: download VirtualLightMachine.jag from mwenge (github.com/mwenge/vlm/releases) into the game folder";return false;}
        vlm_cart::Info info;
        if(vlm_cart::Build(jag,&info,&error).empty())return false;
        core_=std::move(info.core);
        chosen=random_effect(level_random_,-1);
        // (tests) T2KN_VLM_EFFECT=B-E: always that effect (if in the list)
        if(const char* f=std::getenv("T2KN_VLM_EFFECT"))
            for(size_t i=0;i<effects().size();++i)
                if(std::to_string(effects()[i].bank+1)+"-"+std::to_string(effects()[i].effect)==f){chosen=int(i);fixed_=true;}
        const auto first=effects()[size_t(chosen.load())];
        if(!engine_.Start(core_,first.bank,first.effect,&error))return false;
        shown_level_=level;
        running=true;
        worker_=std::thread([this]{run();});
        return true;
    }
    // T2K's mixed sound: interleaved 16-bit stereo at rate -> 44.1 kHz (the CD's line-in), linear.
    void push(const int16_t* lr,size_t pairs,unsigned rate){
        if(!running || !pairs)return;
        std::lock_guard lock(audio_mutex_);
        const double step=double(rate)/44100.;
        for(;;){
            const size_t i=size_t(pos_);
            if(i>=pairs)break;
            const double f=pos_-double(i);
            const int16_t l0=i?lr[2*(i-1)]:last_l_,r0=i?lr[2*(i-1)+1]:last_r_;
            audio_.push_back(int16_t(l0+(lr[2*i]-l0)*f));
            audio_.push_back(int16_t(r0+(lr[2*i+1]-r0)*f));
            pos_+=step;
        }
        pos_-=double(pairs);
        last_l_=lr[2*(pairs-1)];last_r_=lr[2*(pairs-1)+1];
        constexpr size_t keep=3*735*2;   // at most three frames waiting (Lightsynth's line-in)
        if(audio_.size()>keep)audio_.erase(audio_.begin(),audio_.end()-keep);
    }
    // Y in play: another effect, at random (not the one shown); it stays until the next level. Returns its name.
    std::string reroll(){
        const int i=random_effect(random_,chosen);
        want_=i;++want_seq_;
        return effect_name(effects()[size_t(i)]);
    }
    ~Layer(){
        stop_=true;
        if(worker_.joinable())worker_.join();
    }

private:
    vlm_engine::Engine engine_;
    std::vector<uint8_t> core_;
    int shown_level_=-1;
    bool fixed_=false,steered_=false;
    std::mt19937 random_{std::random_device{}()},level_random_{std::random_device{}()};   // (Y: main thread; levels: worker)
    std::atomic<int> want_{0};
    std::atomic<unsigned> want_seq_{0};
    unsigned taken_seq_=0;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::mutex audio_mutex_;
    std::vector<int16_t> audio_,taken_;
    double pos_=0;
    int16_t last_l_=0,last_r_=0;

    void run(){
        auto next=Clock::now();
        const auto period=std::chrono::nanoseconds(1000000000/60);
        while(!stop_){
            std::this_thread::sleep_until(next);
            next+=period;
            if(Clock::now()>next+std::chrono::milliseconds(100))next=Clock::now();
            const int l=level;
            int select=-1;
            if(l!=shown_level_ && !fixed_){select=random_effect(level_random_,chosen);shown_level_=l;}
            if(want_seq_!=taken_seq_){taken_seq_=want_seq_;select=want_;}
            if(select>=0){const auto e=effects()[size_t(select)];engine_.Select(e.bank,e.effect);chosen=select;}
            if(side!=engine_.Side())engine_.SetWide(side);
            {std::lock_guard lock(audio_mutex_);taken_.swap(audio_);audio_.clear();}
            if(!taken_.empty())engine_.Push(taken_.data(),taken_.size()/2);
            taken_.clear();
            {
                const bool vertical=steers_vertically(effects()[size_t(chosen.load())]);
                const int s=steer;
                engine_.SetVlmMode();
                engine_.SetPad(s<0?(vertical?vlm_pad::kUp:vlm_pad::kLeft):s>0?(vertical?vlm_pad::kDown:vlm_pad::kRight):0);
                if(s && !steered_){steered_=true;std::fprintf(stderr,"light synth: steered by the claw\n");}
            }
            std::string why;
            if(!engine_.Frame(&why)){error=why;continue;}
            std::lock_guard lock(picture_mutex);
            picture=engine_.Picture();width=engine_.Width();++version;
        }
    }
};
inline Layer& layer(){static Layer l;return l;}

// How strongly the light synth shows (fade) and the black-hole bend when leaving a web (bend), stepped once a picture.
// Shared by the Remaster renderer (triangle_gpu.h draw_vlm) and Original graphics (blend below).
struct Motion{
    float fade=0,pull=0,bend=0,slam=-1,slam_from=0;long long last_ns=0;
    // on = the light synth is wanted at all (brightness > 0, Remaster / Original with it)
    void step(bool on){
        auto& l=layer();
        const long long now=now_ns();
        const float dt=last_ns?float(std::min(now-last_ns,100000000ll))/1e9f:0;last_ns=now;
        const bool want=on && l.running && !l.bonus && (now-l.last_stars_ns<250000000ll || l.arriving);
        fade=std::clamp(fade+(want?dt:-dt)/.4f,0.f,1.f);
        if(!on || !l.running)fade=0;
        // (owner) leaving a web: the light synth falls into a black hole - in over 2.5 s (owner: "see it transform");
        // when the next web comes it slams back in 0.3 s from wherever it got to, a little past (the picture bulges
        // out for a moment, bend < 0) and settling ("slamming back into this reality")
        if(l.warping){pull=std::min(1.f,pull+dt/2.5f);slam=-1;bend=pull*pull*(3-2*pull);}
        else if(pull>0){slam=0;slam_from=bend;pull=0;}
        if(slam>=0){
            slam+=dt/.3f;
            const float t=std::min(slam,1.f);
            bend=slam_from*std::cos(1.5f*3.14159265f*t)*(1-t)*(1-t);
            if(slam>=1){slam=-1;bend=0;}
        }
    }
};

// Original graphics (TEMPEST 2500): the light synth laid under the game's own picture on the CPU, at the Jaguar's
// resolution (its picture is 240 lines too), by the Remaster shader's rule (triangle_gpu.h draw_vlm): it shows only where
// the game's picture is dark, fading out over the first quarter of brightness; the same black-hole bend. game =
// 0xAARRGGBB, columns x rows, the whole 4:3 picture; vlm = 0x00RRGGBB, vlm_width x 240.
inline void blend(uint32_t* game,unsigned columns,unsigned rows,const uint32_t* vlm,int vlm_width,float strength,float bend){
    if(!columns || !rows || vlm_width<=0 || strength<=0)return;
    const float vw=float(vlm_width),vh=240.f;
    const float grain_mix=std::clamp(std::abs(bend)*2,0.f,1.f);
    auto texel=[&](int x,int y){return vlm[size_t(std::clamp(y,0,239))*size_t(vlm_width)+size_t(std::clamp(x,0,vlm_width-1))];};
    for(unsigned y=0;y<rows;++y){
        uint32_t* row=game+size_t(y)*columns;
        const float v0=(float(y)+.5f)/float(rows);
        for(unsigned x=0;x<columns;++x){
            const uint32_t g=row[x];
            const unsigned gr=g>>16&255,gg=g>>8&255,gb=g&255;
            float under=1-float(std::max(gr,std::max(gg,gb)))/255.f*4;
            if(under<=0)continue;
            under*=under;
            float u=(float(x)+.5f)/float(columns),v=v0;
            float r=0,gn=0,b=0;
            const float dx=u-.5f,dy=v-.5f,rad=2*std::max(std::abs(dx),std::abs(dy));
            const bool bent=bend!=0 && rad>0;
            if(bent){const float s=std::pow(rad,-.5f*bend);u=.5f+dx*s;v=.5f+dy*s;}
            // linear (the shader's sampler, clamped at the edges)
            const float fx=u*vw-.5f,fy=v*vh-.5f;
            const int x0=int(std::floor(fx)),y0=int(std::floor(fy));
            const float ax=fx-float(x0),ay=fy-float(y0);
            const uint32_t t00=texel(x0,y0),t10=texel(x0+1,y0),t01=texel(x0,y0+1),t11=texel(x0+1,y0+1);
            auto mix=[&](int shift){
                const float a=float(t00>>shift&255)*(1-ax)+float(t10>>shift&255)*ax;
                const float c=float(t01>>shift&255)*(1-ax)+float(t11>>shift&255)*ax;
                return a*(1-ay)+c*ay;
            };
            r=mix(16);gn=mix(8);b=mix(0);
            if(bent && grain_mix>0){   // the light synth's own pixels shown unsmoothed as it goes in
                const uint32_t t=texel(int(u*vw),int(v*vh));
                r+=(float(t>>16&255)-r)*grain_mix;gn+=(float(t>>8&255)-gn)*grain_mix;b+=(float(t&255)-b)*grain_mix;
            }
            const float k=strength*under;
            const auto add=[k](unsigned base,float c){return unsigned(std::min(255.f,float(base)+c*k+.5f));};
            row[x]=(g&0xff000000u)|add(gr,r)<<16|add(gg,gn)<<8|add(gb,b);
        }
    }
}

}  // namespace t2k_vlm
