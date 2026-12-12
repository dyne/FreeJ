#pragma once
#include <chrono>
#include <algorithm>
#include <cmath>

namespace freej::blender {
// Shared by the scene API and native request snapshots. No render cadence is
// involved, and snapshot evaluation never changes the anchor.
struct TransportClock {
    using Time=std::chrono::steady_clock::time_point;
    double anchor{};
    Time at{};
    bool playing{}, loop{};
    double map(double seconds,double duration) const {
        return duration==0 ? 0 : loop ? std::fmod(seconds,duration) : std::min(seconds,duration);
    }
    double position(Time now,double duration) const {
        return map(anchor+(playing?std::max(0.,std::chrono::duration<double>(now-at).count()):0),duration);
    }
    void seek(double seconds,Time now,double duration) { anchor=map(seconds,duration); at=now; }
    void play(Time now) { if (!playing) { at=now; playing=true; } }
    void pause(Time now,double duration) { seek(position(now,duration),now,duration); playing=false; }
    void looping(bool value,Time now,double duration) {
        const double seconds=position(now,duration); loop=value; seek(seconds,now,duration);
    }
};
}
