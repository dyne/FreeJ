#pragma once
#include <array>
#include <cstdint>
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
    enum class Result { missing, found, ambiguous } status{Result::missing};
    std::vector<Handle> candidates;
};
struct Pose {
    std::array<double,3> position, scale;
    std::array<double,4> quaternion; // glTF XYZW
    std::array<double,16> world; // column-major
    bool visible{}, effective_visible{};
};
struct PartControls {
    // Local glTF position/scale; rotation is intrinsic XYZ Euler radians.
    // Absent axes restore the current sampled channel, not a previous frame.
    std::array<std::optional<double>,3> position, rotation, scale;
    std::optional<bool> visible;
};
struct CameraDefinition {
    Handle node;
    bool perspective{};
    double near{}, far{};
    double yfov{}, aspect{}; // aspect zero uses output aspect
    double xmag{}, ymag{};
};
struct LightDefinition {
    Handle node;
    enum class Kind { directional, point, spot } kind{};
    std::array<double,3> color{1,1,1};
    double intensity{1}, range{}, inner_cone{}, outer_cone{};
};
}
