#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace freej::blender {

struct Handle {
    std::uint64_t generation{};
    std::uint32_t index{};
    enum class Kind { part, clip } kind{Kind::part};
    bool operator==(const Handle&) const = default;
};
struct Part { Handle id; std::string name; std::optional<std::uint32_t> parent; };
struct Clip { Handle id; std::string name; double duration{}; };
struct Lookup {
    enum class Status { missing, found, ambiguous } status{Status::missing};
    std::vector<Handle> candidates;
};
struct Pose {
    std::array<double,3> position, scale;
    std::array<double,4> quaternion; // glTF XYZW
    std::array<double,16> world;     // column-major
};
struct CameraDefinition {
    Handle node;
    bool perspective{};
    double near{}, far{}; // infinity when perspective zfar is absent
    double yfov{}, aspect{}; // aspect zero means use the output aspect
    double xmag{}, ymag{};
};
struct LightDefinition {
    Handle node;
    enum class Kind { directional, point, spot } kind{};
    std::array<double,3> color{1,1,1};
    double intensity{1}, range{}, inner_cone{}, outer_cone{};
};
struct ImportLimits {
    std::size_t encoded_bytes{64*1024*1024};
    std::size_t json_bytes{4*1024*1024};
    std::size_t decoded_bytes{256*1024*1024};
    std::size_t nodes{10000};
    std::size_t image_dimension{8192};
    std::size_t hierarchy_depth{256};
};
struct SceneRuntime; // renderer/mixer integration stays in a private header

// Host serialization is required. Failed opens leave this complete object,
// including its runtime (and hence transport/pose state), untouched.
class Scene {
public:
    Scene();
    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    bool open(const std::filesystem::path&, std::string& error, const ImportLimits& = {});
    bool open_bytes(const std::vector<std::uint8_t>&, std::string& error, const ImportLimits& = {});
    std::uint64_t generation() const;
    const std::vector<Part>& parts() const;
    const std::vector<Clip>& clips() const;
    const std::vector<CameraDefinition>& cameras() const;
    const std::vector<LightDefinition>& lights() const;
    Lookup find_part(const std::string&) const;
    Lookup find_clip(const std::string&) const;
    std::optional<Pose> pose(Handle) const;
    bool valid_part(Handle) const;
    bool valid_clip(Handle) const;
    SceneRuntime& runtime();
private:
    std::unique_ptr<SceneRuntime> state_;
};
} // namespace freej::blender
