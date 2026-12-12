#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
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
    bool visible{}, effective_visible{}; // local flag, then all ancestor flags
};
struct PartControls {
    std::array<std::optional<double>,3> position, rotation, scale;
    std::optional<bool> visible;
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
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    explicit Scene(Now now = Clock::now);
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
    // Seconds on one host-monotonic transport. Selection resets to zero and
    // pauses. No clip (including a static scene) evaluates the rest pose.
    bool select_clip(Handle, std::string& error);
    bool select_clip(const std::string& name, std::string& error);
    void play();
    void pause();
    // Loop interval [0,duration); otherwise clamp to the final key. A zero
    // duration always samples zero. Before the first key hold its first value.
    void set_loop(bool);
    bool looping() const;
    bool playing() const;
    double playhead() const;
    // Explicit deterministic sample/seek; preserves play/pause, resets anchor.
    // Negative or nonfinite seconds fail without changing transport or pose.
    bool seek(double seconds, std::string& error);
    void update(); // evaluate current host-clock time; cadence never advances it
    // Atomically replace one part's overrides; absent axes/visibility restore
    // the current sampled values. Position/scale use glTF local coordinates.
    // Rotation overrides Euler angles in radians, intrinsic XYZ (R=Rx*Ry*Rz),
    // taking unaffected angles from the sampled quaternion's XYZ decomposition.
    // Values must be finite and representable by the backend's float storage.
    // Changes evaluate immediately at the current transport time, even paused.
    bool set_controls(Handle, const PartControls&, std::string& error);
    std::optional<PartControls> controls(Handle) const;
    bool clear_controls(Handle, std::string& error);
    SceneRuntime& runtime();
private:
    void evaluate(double seconds);
    double position_at(Clock::time_point) const;
    Now now_;
    std::unique_ptr<SceneRuntime> state_;
};
} // namespace freej::blender
