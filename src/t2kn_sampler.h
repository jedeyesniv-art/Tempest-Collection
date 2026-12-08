// t2kn_sampler.h - a sampling profiler for native T2K's test runs (T2KN_SAMPLE=from:to, seconds since start).
#pragma once

namespace t2kn_sampler {
void Start();    // on the main thread, at start (does nothing without T2KN_SAMPLE)
void Mark();     // a picture presented (the report keeps the samples in the longest gap between two)
void Report();   // at the end: the functions most often on the main thread's stack, to stderr
}  // namespace t2kn_sampler
