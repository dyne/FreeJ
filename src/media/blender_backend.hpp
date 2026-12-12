#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace threepp { class Object3D; class Camera; }

namespace freej::blender {

// Internal native backend. Its context, renderer and target have one owner.
// Call on that owner's thread; software rendering requires explicit opt-in.
class OffscreenRenderer {
public:
    OffscreenRenderer(unsigned width, unsigned height, bool allow_software = false);
    ~OffscreenRenderer();
    OffscreenRenderer(const OffscreenRenderer&) = delete;
    OffscreenRenderer& operator=(const OffscreenRenderer&) = delete;

    // Top row first, straight alpha, numeric 0xAARRGGBB as used by FreeJ.
    std::vector<std::uint32_t> render(threepp::Object3D& scene, threepp::Camera& camera);
    // Reallocate only the targets; retain this owner's single EGL context.
    void resize(unsigned width, unsigned height);
    std::string renderer_name() const;
    std::uintptr_t context_id() const;
    double readback_ms() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace freej::blender
