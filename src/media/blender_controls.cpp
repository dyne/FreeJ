#include "blender_scene_runtime.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace freej::blender {
namespace {
bool finite_controls(const PartControls& controls) {
    for(const auto* values:{&controls.position,&controls.rotation,&controls.scale})
        for(const auto& value:*values)
            if(value && (!std::isfinite(*value) || std::abs(*value)>std::numeric_limits<float>::max())) return false;
    return true;
}
}
std::uint64_t Scene::pose_evaluations() const { return state_->pose_evaluations; }
double Scene::sample_snapshot(std::uint64_t generation,std::optional<Handle> clip,
    const std::map<std::uint32_t,PartControls>& controls,double seconds) {
    if(generation!=state_->generation || (clip && !valid_clip(*clip)))
        throw std::invalid_argument("Blender snapshot has a stale scene or clip");
    if(!std::isfinite(seconds) || seconds<0) throw std::invalid_argument("invalid Blender snapshot time");
    for(const auto& [index,value]:controls)
        if(!state_->rest.count(index) || !finite_controls(value))
            throw std::invalid_argument("Blender snapshot has invalid part controls");
    auto replacement=controls; // allocation/validation precede any mutation
    state_->controls.swap(replacement);
    state_->selected_clip=clip?std::optional<std::uint32_t>(clip->index):std::nullopt;
    return sample(seconds);
}
bool Scene::set_controls(Handle handle,const PartControls& controls,std::string& error) {
    if(!valid_part(handle)) {
        error="Blender controls: stale or invalid part handle";
        return false;
    }
    if(!finite_controls(controls)) {
        error="Blender controls: values must be finite and representable as floats";
        return false;
    }
    state_->controls[handle.index]=controls;
    update();
    error.clear();
    return true;
}

std::optional<PartControls> Scene::controls(Handle handle) const {
    if(!valid_part(handle)) return {};
    const auto found=state_->controls.find(handle.index);
    if(found==state_->controls.end()) return PartControls{};
    return found->second;
}

bool Scene::clear_controls(Handle handle,std::string& error) {
    if(!valid_part(handle)) {
        error="Blender controls: stale or invalid part handle";
        return false;
    }
    state_->controls.erase(handle.index);
    update();
    error.clear();
    return true;
}
} // namespace freej::blender
