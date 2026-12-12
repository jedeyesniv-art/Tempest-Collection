#pragma once
#include <cstdint>
#include <cstdlib>
#include <functional>

namespace tempest2000 {
// (collection) The highest levels the level select offers (yak.s t2k_max / trad_max, 0xe9ee / 0xe9f2). The Jaguar kept
// them only until the attract mode or a power-off (its "keys" are the lasting way); here they are kept between runs
// (owner, 2026-12-12): game over raises them, every reset restores them instead of 15. The collection front end loads
// and saves them (userdata t2k_native_levels.txt).
struct SavedLevels {
    uint16_t t2k=15,trad=15;
    std::function<void(const SavedLevels&)> changed;
};
inline SavedLevels& saved_levels(){static SavedLevels levels;return levels;}
// (collection) Level-select scrolling this many times the Jaguar's speed (50 frames to leave a web and 50 for the next
// to arrive there: ~1.7 s a step). A divisor of 50. T2KN_SELECT_SPEED=N (tests): another.
inline unsigned select_scroll_speed(){
    static const unsigned k=[]{const char* e=std::getenv("T2KN_SELECT_SPEED");const int n=e?std::atoi(e):5;
        return 50%n==0 && n>0?unsigned(n):5u;}();
    return k;
}
}
