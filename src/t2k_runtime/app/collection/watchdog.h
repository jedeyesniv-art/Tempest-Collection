#pragma once
// (collection) A hang watchdog (player report 2026-12-12, LCD Steam Deck: "after five or six stages the game freezes";
// the log stopped at start-up - a hang writes nothing, the crash report only runs on a crash). Always on: a thread
// looks every half second at when the last picture was shown (Alive(), from did_present). After 5 s without one it
// writes the main thread's call stack to the log (userdata\logs\t2k_native.log) three times, a second apart - the
// same stack each time = stuck there, different ones = busy in a loop - and a line when pictures come back. Stacks are
// module+offset of each return address; read them against the release's t2k_native.pdb (llvm-symbolizer
// --relative-address). Pausing the main thread for a moment uses sampler.h's copy-then-unwind (no locks while paused).
// T2KN_HANG_TEST=S (tests): the main thread stops for good at S game seconds.
#ifdef _WIN32
#include "sampler.h"
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace watchdog {
struct State {
    HANDLE target=nullptr;
    DWORD64 stack_low=0,stack_high=0;
    std::atomic<ULONGLONG> last{0};
    std::atomic<bool> stop{false};
    std::thread thread;
};
inline State& state(){static State s;return s;}
inline void Alive(){state().last.store(GetTickCount64(),std::memory_order_relaxed);}

inline void WriteStack(State& s,int number){
    static std::vector<uint8_t> copy(256*1024);
    if(SuspendThread(s.target)==DWORD(-1)){std::fprintf(stderr,"watchdog: main thread not paused\n");return;}
    CONTEXT ctx{};ctx.ContextFlags=CONTEXT_FULL;
    const bool got=GetThreadContext(s.target,&ctx)!=0;
    size_t size=0;
    if(got && ctx.Rsp>=s.stack_low && ctx.Rsp<s.stack_high){
        size=std::min<size_t>(copy.size(),size_t(s.stack_high-ctx.Rsp));
        std::memcpy(copy.data(),reinterpret_cast<const void*>(ctx.Rsp),size);
    }
    ResumeThread(s.target);
    DWORD64 stack[48];int depth=0;
    if(size){
        const DWORD64 from=ctx.Rsp,to=from+size,shift=reinterpret_cast<DWORD64>(copy.data())-from;
        ctx.Rsp+=shift;if(ctx.Rbp>=from && ctx.Rbp<to)ctx.Rbp+=shift;
        depth=sampler::unwind(ctx,from+shift,to+shift,shift,from,to,stack);
    }
    std::fprintf(stderr,"watchdog: main thread stack %d (%d frames):\n",number,depth);
    char at[300];
    for(int i=0;i<depth;++i){sampler::where(stack[i],at,sizeof at);std::fprintf(stderr,"  %s\n",at);}
    if(!depth && got){sampler::where(ctx.Rip,at,sizeof at);std::fprintf(stderr,"  at %s (no unwind)\n",at);}
    std::fflush(stderr);
}

inline void Start(){
    auto& s=state();
    DuplicateHandle(GetCurrentProcess(),GetCurrentThread(),GetCurrentProcess(),&s.target,
                    THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,0);
    if(!s.target)return;
    {ULONG_PTR low=0,high=0;GetCurrentThreadStackLimits(&low,&high);s.stack_low=low;s.stack_high=high;}
    Alive();
    s.thread=std::thread([&s]{
        bool reported=false;ULONGLONG stalled_at=0;
        while(!s.stop.load()){
            Sleep(500);
            const ULONGLONG now=GetTickCount64(),last=s.last.load(std::memory_order_relaxed);
            if(now-last<5000){
                if(reported)std::fprintf(stderr,"watchdog: pictures again after %.1f s\n",(now-stalled_at)/1000.0);
                reported=false;continue;
            }
            if(reported)continue;
            reported=true;stalled_at=last;
            std::fprintf(stderr,"watchdog: no picture for %.1f s\n",(now-last)/1000.0);
            for(int i=1;i<=3 && !s.stop.load();++i){WriteStack(s,i);if(i<3)Sleep(1000);}
        }
    });
}
inline void Stop(){
    auto& s=state();
    if(!s.thread.joinable())return;
    s.stop=true;s.thread.join();
}
}
#else
namespace watchdog{inline void Start(){} inline void Stop(){} inline void Alive(){}}
#endif
