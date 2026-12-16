#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace tempest2000::profile {
using Clock=std::chrono::steady_clock;
enum Stage { logic_wait, picture_wait, photons, worker_join, object_scan, expand, upload, present, text, worker_a, worker_b, count };
enum class Work { other, session, device_step, presentation, snapshot, world, objects, web, effects, raster, measured, count };
struct Counters {
    std::array<int64_t,static_cast<unsigned>(Work::count)> exclusive_ns{};
    unsigned instance_draws=0,instance_count=0;
    unsigned gpu_fields=0,beams=0,page_reads=0;
    unsigned fields=0,largest=0,upper=0,lower=0;
    std::array<int64_t,count> us{};
    unsigned batches=0,stars=0,skipped=0;
};
inline thread_local bool active=false;
// (collection) the game step is running (app/collection/sampler.h reads it from its own thread; set only when sampling)
inline std::atomic<bool> in_session{false};
inline bool sampling=false;
inline std::atomic<unsigned> gpu_reads{0},gpu_downloads{0};   // (collection) read-backs that wait for the GPU (sampler report)
inline std::atomic<bool> waiting{false};   // (collection) the main thread waits for the display (sampler: not counted)
struct Waiting{bool on=sampling;Waiting(){if(on)waiting=true;}~Waiting(){if(on)waiting=false;}};
struct InSession{bool on=sampling && !in_session.exchange(true);~InSession(){if(on)in_session=false;}};
// (collection) the scan's worker threads as their caller sees them (render_workers.h render_batch), for the rate
// watch: batches, their whole time, the caller's wait after its own share, how long after the hand-over the workers
// started (two a batch) and the workers' own work
// frame scans (object_scanout.cpp scan_jaguar_frame): all, those drawn on one thread only, and those drawn on three
// and then AGAIN on one (a blend that would read a page back: composite_is_local)
struct WorkerWatch{unsigned batches=0;double batch_ms=0,join_ms=0,wake_ms=0,worst_wake_ms=0,work_ms=0;
    unsigned scans=0,serial_scans=0,redone_scans=0;double redone_ms=0;
    // the most erased areas a GPU page carried into a scan (native_buffers.cpp scan_gpu: each is masked there, every
    // scan, until a draw on the page or a read-back takes them)
    unsigned erased_most=0;
    // the most words a scan's cell table carried besides its cells (scan_gpu's extras: CPU-owned detail cells'
    // pixels and layered pairs, copied and uploaded every scan) and the most CPU-owned detail cells a page held
    unsigned extras_most=0,detail_most=0;
    unsigned hud_gpu_steps=0,hud_settles=0,hud_text_steps=0,hud_queued_steps=0,hud_draws=0;};   // (NativeBuffers::settle)
inline thread_local WorkerWatch worker_watch;
inline thread_local Counters counters;
inline thread_local Work current=Work::other;
inline thread_local Clock::time_point since;
inline thread_local unsigned generation=0;
inline void charge(Clock::time_point now){
    counters.exclusive_ns[static_cast<unsigned>(current)]+=std::chrono::duration_cast<std::chrono::nanoseconds>(now-since).count();
    since=now;
}
struct Scope {
    bool enabled=active;
    unsigned id=generation;
    Work previous=current;
    explicit Scope(Work work){
        if(enabled){charge(Clock::now());current=work;}
    }
    ~Scope(){if(enabled && active && id==generation){charge(Clock::now());current=previous;}}
};
struct Timer {
    Scope scope{Work::measured};
    Stage stage;
    bool enabled=active;
    Clock::time_point start;
    explicit Timer(Stage s):stage(s){if(enabled)start=Clock::now();}
    ~Timer(){if(enabled && active)counters.us[stage]+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();}
};
}
