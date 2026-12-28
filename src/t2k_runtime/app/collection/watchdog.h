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
#elif defined(__APPLE__)
// (MACOS.md) The same on the Mac: the main thread paused with thread_suspend, its registers and stack copied, then
// resumed before the copy's frame-pointer chain is walked (crash_report.h; addresses read the same way, with atos).
#include "crash_report.h"
#include <mach/mach.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace watchdog {
struct State {
    thread_act_t target=MACH_PORT_NULL;
    uintptr_t stack_low=0,stack_high=0;
    std::atomic<int64_t> last{0};
    std::atomic<bool> stop{false};
    std::thread thread;
};
inline State& state(){static State s;return s;}
inline int64_t now_ms(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
inline void Alive(){state().last.store(now_ms(),std::memory_order_relaxed);}

inline void WriteStack(State& s,int number){
    static std::vector<uint8_t> copy(256*1024);
    if(thread_suspend(s.target)!=KERN_SUCCESS){std::fprintf(stderr,"watchdog: main thread not paused\n");return;}
#if defined(__arm64__) || defined(__aarch64__)
    arm_thread_state64_t ts{};mach_msg_type_number_t count=ARM_THREAD_STATE64_COUNT;
    const bool got=thread_get_state(s.target,ARM_THREAD_STATE64,reinterpret_cast<thread_state_t>(&ts),&count)==KERN_SUCCESS;
    const uintptr_t pc=got?__darwin_arm_thread_state64_get_pc(ts):0,fp=got?__darwin_arm_thread_state64_get_fp(ts):0,
                    sp=got?__darwin_arm_thread_state64_get_sp(ts):0,lr=got?__darwin_arm_thread_state64_get_lr(ts):0;
#else
    x86_thread_state64_t ts{};mach_msg_type_number_t count=x86_THREAD_STATE64_COUNT;
    const bool got=thread_get_state(s.target,x86_THREAD_STATE64,reinterpret_cast<thread_state_t>(&ts),&count)==KERN_SUCCESS;
    const uintptr_t pc=got?ts.__rip:0,fp=got?ts.__rbp:0,sp=got?ts.__rsp:0,lr=0;
#endif
    size_t size=0;
    if(got && sp>=s.stack_low && sp<s.stack_high){
        size=std::min<size_t>(copy.size(),size_t(s.stack_high-sp));
        std::memcpy(copy.data(),reinterpret_cast<const void*>(sp),size);
    }
    thread_resume(s.target);
    uintptr_t stack[48];int depth=0;
    if(size)depth=crash_report::walk(pc,fp,sp,sp+size,intptr_t(reinterpret_cast<uintptr_t>(copy.data())-sp),stack,48);
    else if(got){stack[0]=pc;depth=1;}
    std::fprintf(stderr,"watchdog: main thread stack %d (%d frames):\n",number,depth);
    char at[300];
    if(lr){crash_report::where(lr,at,sizeof at);std::fprintf(stderr,"  lr %s\n",at);}
    for(int i=0;i<depth;++i){crash_report::where(stack[i],at,sizeof at);std::fprintf(stderr,"  %s\n",at);}
    std::fflush(stderr);
}

inline void Start(){
    auto& s=state();
    s.target=mach_thread_self();   // (called on the main thread)
    crash_report::this_stack(s.stack_low,s.stack_high);
    Alive();
    s.thread=std::thread([&s]{
        bool reported=false;int64_t stalled_at=0;
        while(!s.stop.load()){
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            const int64_t now=now_ms(),last=s.last.load(std::memory_order_relaxed);
            if(now-last<5000){
                if(reported)std::fprintf(stderr,"watchdog: pictures again after %.1f s\n",(now-stalled_at)/1000.0);
                reported=false;continue;
            }
            if(reported)continue;
            reported=true;stalled_at=last;
            std::fprintf(stderr,"watchdog: no picture for %.1f s\n",(now-last)/1000.0);
            for(int i=1;i<=3 && !s.stop.load();++i){WriteStack(s,i);if(i<3)std::this_thread::sleep_for(std::chrono::seconds(1));}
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
