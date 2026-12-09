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
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "vlm_cart.h"
#include "vlm_engine.h"

namespace t2k_vlm {

using Clock=std::chrono::steady_clock;
inline long long now_ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();}

// The VLM's picture is 326 x 240 shown as 4:3: the columns more each side for a picture of this aspect.
inline int side_for(float aspect){
    constexpr float pixel_aspect=(4.f/3.f)*240.f/326.f;
    const int cols=int(aspect*240.f/pixel_aspect+.5f);
    return std::clamp((cols-326+1)/2,0,vlm_engine::Engine::kMaxSide);
}

// The effect for a level: banks 1-8 without the near-black ones (Lightsynth vlm_fx::Dark), stepping by 7 so
// neighbouring levels differ and every effect comes round (66 effects; 7 shares no factor with 66).
struct Effect{int bank,effect;};
inline Effect effect_for_level(int level){
    static const std::vector<Effect> list=[]{
        std::vector<Effect> l;
        const Effect dark[]={{2,1},{5,1},{1,3},{0,9},{5,6},{6,8}};   // 3-1 6-1 2-3 1-9 6-6 7-8
        for(int b=0;b<8;++b)for(int e=1;e<=9;++e)
            if(std::none_of(std::begin(dark),std::end(dark),[&](const Effect& d){return d.bank==b && d.effect==e;}))
                l.push_back({b,e});
        return l;
    }();
    const size_t n=list.size();
    return list[(size_t(std::max(level,0))*7)%n];
}

struct Layer{
    // Set by the front end
    std::vector<std::filesystem::path> search;   // folders that may hold VirtualLightMachine.jag
    std::atomic<int> level{0},side{0};
    std::atomic<long long> last_stars_ns{0};      // the renderer: when stars were last hidden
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
        if(jag.empty()){error="Light synth: put VirtualLightMachine.jag in the game folder";return false;}
        vlm_cart::Info info;
        if(vlm_cart::Build(jag,&info,&error).empty())return false;
        core_=std::move(info.core);
        const auto first=effect_for_level(level);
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
    ~Layer(){
        stop_=true;
        if(worker_.joinable())worker_.join();
    }

private:
    vlm_engine::Engine engine_;
    std::vector<uint8_t> core_;
    int shown_level_=-1;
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
            if(l!=shown_level_){const auto e=effect_for_level(l);engine_.Select(e.bank,e.effect);shown_level_=l;}
            if(side!=engine_.Side())engine_.SetWide(side);
            {std::lock_guard lock(audio_mutex_);taken_.swap(audio_);audio_.clear();}
            if(!taken_.empty())engine_.Push(taken_.data(),taken_.size()/2);
            taken_.clear();
            std::string why;
            if(!engine_.Frame(&why)){error=why;continue;}
            std::lock_guard lock(picture_mutex);
            picture=engine_.Picture();width=engine_.Width();++version;
        }
    }
};
inline Layer& layer(){static Layer l;return l;}

}  // namespace t2k_vlm
