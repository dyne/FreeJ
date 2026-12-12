#include "blender_scene_runtime.hpp"

#include <cmath>
#include <limits>

namespace freej::blender {
bool Scene::set_controls(Handle handle,const PartControls& controls,std::string& error) {
    if(!valid_part(handle)) {
        error="Blender controls: stale or invalid part handle";
        return false;
    }
    for(const auto* values:{&controls.position,&controls.rotation,&controls.scale}) {
        for(const auto& value:*values) {
            if(value && (!std::isfinite(*value) || std::abs(*value)>std::numeric_limits<float>::max())) {
                error="Blender controls: values must be finite and representable as floats";
                return false;
            }
        }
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
