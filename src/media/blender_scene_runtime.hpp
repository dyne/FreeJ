#pragma once

#include "blender_scene.hpp"
#include "blender_transport_clock.hpp"
#include <map>
#include <threepp/loaders/GLTFLoader.hpp>

namespace freej::blender {
// Private integration data, never installed or exposed through a Layer header.
struct SceneRuntime {
    struct Transform {
        std::array<double,3> position, scale;
        std::array<double,4> quaternion;
        bool visible{};
    };
    struct Channel {
        std::uint32_t node{};
        enum class Path { position, rotation, scale } path{};
        bool step{};
        std::vector<double> times;
        std::vector<std::array<double,4>> values;
    };
    std::uint64_t generation{};
    threepp::GLTFResult model;
    std::vector<Part> parts;
    std::vector<Clip> clips;
    std::vector<CameraDefinition> cameras;
    std::vector<LightDefinition> lights;
    // Captured once from the validated GLB, before any live scene mutation.
    std::map<std::uint32_t,Transform> rest;
    std::vector<std::vector<Channel>> channels;
    std::map<std::uint32_t,PartControls> controls;
    std::optional<std::uint32_t> selected_clip;
    TransportClock clock;
    std::uint64_t pose_evaluations{};
};
} // namespace freej::blender
