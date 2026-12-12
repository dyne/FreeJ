#pragma once
#include <blender_layer.h>
#include <functional>
#include <thread>
// Native test seam: completed GPU readback can be delayed without holding the
// shared graphics owner or any Layer/viewport lock. Product scheduling is real.
struct BlenderLayerTestAccess {
    static void afterRender(BlenderLayer&,std::function<void()>);
    static void tick(BlenderLayer&);
    static void clock(BlenderLayer&,BlenderLayer::Now);
    static std::uint64_t epoch(BlenderLayer&);
    static bool changing(BlenderLayer&);
    static void beforeOpenCommit(BlenderLayer&,std::function<void()>);
    static void beforeResizeCommit(BlenderLayer&,std::function<void()>);
    static void owner(BlenderLayer&,const std::function<void(std::thread::id,std::uintptr_t)>&);
};
