#pragma once

#include "blender_scene.hpp"
#include <threepp/loaders/GLTFLoader.hpp>

namespace freej::blender {
// Private integration data, never installed or exposed through a Layer header.
struct SceneRuntime {
    std::uint64_t generation{};
    threepp::GLTFResult model;
    std::vector<Part> parts;
    std::vector<Clip> clips;
    std::vector<CameraDefinition> cameras;
    std::vector<LightDefinition> lights;
};
} // namespace freej::blender
