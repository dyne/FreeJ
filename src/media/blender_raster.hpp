#pragma once

#include "blender_scene.hpp"

namespace freej::blender {

struct RasterFrame {
    unsigned width{}, height{};
    std::uint64_t generation{};
    double seconds{};
    std::vector<std::uint32_t> pixels; // immutable input once handed to a Layer
    double readback_ms{};
    std::uint64_t pose_evaluations{};
};

// One designated thread owns the scene, EGL context and all GPU resources.
// Calls wait without holding any Layer/viewport lock. Callers must not retain
// references from edit(); it executes on the owner alongside rendering.
class RasterSession {
public:
    RasterSession(unsigned width, unsigned height, bool allow_software = false,
                  Scene::Now now = Scene::Clock::now);
    ~RasterSession();
    RasterSession(const RasterSession&) = delete;
    RasterSession& operator=(const RasterSession&) = delete;
    bool open(const std::filesystem::path&, std::string& error);
    void close();
    void edit(const std::function<void(Scene&)>&);
    bool camera(std::optional<Handle>, std::string& error); // null = fitted view
    void resize(unsigned width, unsigned height);
    RasterFrame render(std::optional<double> exact_seconds = std::nullopt);
    RasterFrame sample(double seconds); // captured pose, preserves live anchors
    RasterFrame snapshot(std::uint64_t generation,std::optional<Handle> clip,
        const std::map<std::uint32_t,PartControls>& controls,std::optional<Handle> camera,double seconds);
    std::string renderer_name();
    std::uintptr_t context_id();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace freej::blender
