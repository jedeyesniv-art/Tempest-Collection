#pragma once
#include "render_profile.h"
#include <thread>
#include <future>
#include <condition_variable>
#include <mutex>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#endif

namespace tempest2000 {
// (collection) T2KN_WORKERS (tests; owner's Deck 2026-12-16: 8-16 ms game steps and 8-10 ms pictures on the main
// thread where the GPU needs 4.5-6.5): 0 = every batch on the calling thread, no worker threads; spin or spin:N = a
// worker stays awake N microseconds (1000) after a task before it sleeps and the caller waits for the workers awake
// (no sleep / wake through the system between the batches of one scan); cycle or cycle:S = asleep / off / awake in
// turn, S seconds each (10), a log line at each change - one run compares them on the same screen. Unset = the
// workers sleep between tasks.
struct WorkerMode{
    std::atomic<bool> off{false};
    std::atomic<int> spin_us{0};
    double cycle_seconds=0;int phase=0;profile::Clock::time_point changed;
    WorkerMode(){
        const char* e=std::getenv("T2KN_WORKERS");
        if(!e)return;
        if(e[0]=='0')off=true;
        else if(!std::strncmp(e,"spin",4))spin_us=e[4]==':'?std::max(1,std::atoi(e+5)):1000;
        else if(!std::strncmp(e,"cycle",5)){cycle_seconds=e[5]==':'?std::max(1.,std::atof(e+6)):10;changed=profile::Clock::now();}
        say();
    }
    void say() const{
        if(off)std::fprintf(stderr,"scan threads: off (T2KN_WORKERS)\n");
        else if(spin_us)std::fprintf(stderr,"scan threads: awake %d us after a task (T2KN_WORKERS)\n",spin_us.load());
        else std::fprintf(stderr,"scan threads: asleep between tasks (T2KN_WORKERS)\n");
    }
    // the caller's thread, between batches: the next mode of a cycle when its time is up (true = changed)
    bool turn(){
        if(cycle_seconds<=0 || std::chrono::duration<double>(profile::Clock::now()-changed).count()<cycle_seconds)return false;
        changed=profile::Clock::now();phase=(phase+1)%3;
        off=phase==1;spin_us=phase==2?1000:0;
        say();return true;
    }
};
inline WorkerMode& worker_mode(){static WorkerMode mode;return mode;}
inline void worker_pause(){
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    _mm_pause();
#else
    std::this_thread::yield();
#endif
}
class RenderWorker {
    std::mutex mutex;
    std::condition_variable ready;
    std::packaged_task<void()> pending;
    bool stopping=false;
    std::atomic<bool> posted{false},done{true};   // (collection) for the awake waits (T2KN_WORKERS=spin)
    std::thread thread;
public:
    RenderWorker():thread([this]{
        auto& mode=worker_mode();
        std::unique_lock lock(mutex);
        for(;;){
            if(const int spin=mode.spin_us.load(std::memory_order_relaxed);spin && !stopping && !pending.valid()){
                lock.unlock();
                const auto until=profile::Clock::now()+std::chrono::microseconds(spin);
                while(!posted.load(std::memory_order_acquire) && profile::Clock::now()<until)worker_pause();
                lock.lock();
            }
            ready.wait(lock,[&]{return stopping || pending.valid();});
            if(stopping)return;
            auto task=std::move(pending);
            posted.store(false,std::memory_order_release);
            lock.unlock();
            task();
            done.store(true,std::memory_order_release);
            lock.lock();
        }
    }){}
    ~RenderWorker(){
        {std::lock_guard lock(mutex);stopping=true;}
        ready.notify_one();
        thread.join();
    }
    template<class Fn> auto submit(Fn fn){
        std::packaged_task<void()> task(std::move(fn));
        auto result=task.get_future();
        {std::lock_guard lock(mutex);pending=std::move(task);done.store(false,std::memory_order_release);posted.store(true,std::memory_order_release);}
        ready.notify_one();
        return result;
    }
    void wait_awake(){while(!done.load(std::memory_order_acquire))worker_pause();}
};
inline RenderWorker* render_workers(){
    thread_local RenderWorker workers[2];
    return workers;
}
template<class A,class B,class C> void render_batch(A first,B second,C foreground){
    using Ms=std::chrono::duration<double,std::milli>;
    auto& mode=worker_mode();
    auto& watch=profile::worker_watch;
    const auto begun=profile::Clock::now();
    const int spin_us=mode.spin_us.load(std::memory_order_relaxed);
    if(mode.off.load(std::memory_order_relaxed)){
        first();second();foreground();
        ++watch.batches;watch.batch_ms+=Ms(profile::Clock::now()-begun).count();
        return;
    }
    auto* workers=render_workers();
    const bool recording=profile::active;
    std::array<profile::Clock::time_point,2> started{},ended{};
    auto timed=[&](unsigned i,auto& fn){
        started[i]=profile::Clock::now();
        fn();
        ended[i]=profile::Clock::now();
    };
    auto a=workers[0].submit([&]{timed(0,first);});
    std::future<void> b;
    try{
        b=workers[1].submit([&]{timed(1,second);});
        foreground();
    }catch(...){
        a.wait();if(b.valid())b.wait();throw;
    }
    const auto own_done=profile::Clock::now();
    {
        profile::Timer wait(profile::worker_join);
        if(profile::active)++profile::counters.batches;
        if(spin_us){workers[0].wait_awake();workers[1].wait_awake();}
        b.wait();a.get();b.get();
    }
    // (collection) what the worker threads cost the caller, for the rate watch's log line
    const auto end=profile::Clock::now();
    ++watch.batches;watch.batch_ms+=Ms(end-begun).count();watch.join_ms+=Ms(end-own_done).count();
    for(unsigned i=0;i<2;++i){
        const double wake=Ms(started[i]-begun).count();
        watch.wake_ms+=wake;watch.worst_wake_ms=std::max(watch.worst_wake_ms,wake);
        watch.work_ms+=Ms(ended[i]-started[i]).count();
    }
    if(recording){
        profile::counters.us[profile::worker_a]+=std::chrono::duration_cast<std::chrono::microseconds>(ended[0]-started[0]).count();
        profile::counters.us[profile::worker_b]+=std::chrono::duration_cast<std::chrono::microseconds>(ended[1]-started[1]).count();
    }
}
}
