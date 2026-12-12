#include "blender_scene_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace freej::blender {
namespace {
double duration(const SceneRuntime& state) {
    return state.selected_clip ? state.clips[*state.selected_clip].duration : 0;
}
} // namespace

double Scene::position_at(Clock::time_point now) const {
    return state_->clock.position(now,duration(*state_));
}

double Scene::playhead() const { return position_at(now_()); }
bool Scene::playing() const { return state_->clock.playing; }
std::optional<Handle> Scene::selected_clip() const {
    return state_->selected_clip ? std::optional<Handle>(state_->clips[*state_->selected_clip].id) : std::nullopt;
}
bool Scene::looping() const { return state_->clock.loop; }

bool Scene::select_clip(Handle handle, std::string& error) {
    if(!valid_clip(handle)) {
        error="Blender transport: stale or invalid clip handle";
        return false;
    }
    const auto now=now_();
    state_->selected_clip=handle.index;
    state_->clock.playing=false;
    state_->clock.seek(0,now,duration(*state_));
    evaluate(0);
    error.clear();
    return true;
}

bool Scene::select_clip(const std::string& name, std::string& error) {
    const auto lookup=find_clip(name);
    if(lookup.status!=Lookup::Result::found) {
        error=lookup.status==Lookup::Result::ambiguous ?
            "Blender transport: ambiguous clip name; select a candidate ID" :
            "Blender transport: clip name not found";
        return false;
    }
    return select_clip(lookup.candidates.front(),error);
}

void Scene::play() {
    state_->clock.play(now_());
}

void Scene::pause() {
    const auto now=now_();
    state_->clock.pause(now,duration(*state_));
    evaluate(state_->clock.anchor);
}

void Scene::set_loop(bool loop) {
    // Freeze under the old mapping before changing it, so toggling looping
    // does not resurrect elapsed time accumulated past a clamped end.
    const auto now=now_();
    state_->clock.looping(loop,now,duration(*state_));
    evaluate(state_->clock.anchor);
}

bool Scene::seek(double seconds, std::string& error) {
    if(!std::isfinite(seconds) || seconds<0) {
        error="Blender transport: seconds must be finite and nonnegative";
        return false;
    }
    const auto now=now_();
    state_->clock.seek(seconds,now,duration(*state_));
    evaluate(state_->clock.anchor);
    error.clear();
    return true;
}

void Scene::update() { evaluate(position_at(now_())); }
double Scene::sample(double seconds) {
    if (!std::isfinite(seconds) || seconds<0) throw std::invalid_argument("invalid Blender sample time");
    seconds=state_->clock.map(seconds,duration(*state_));
    evaluate(seconds); return seconds;
}

void Scene::evaluate(double seconds) {
    ++state_->pose_evaluations;
    // Rebuild every pose from immutable authored transforms. Evaluation never
    // integrates a previous pose or retains channels from a previous clip.
    for(const auto& [index,rest]:state_->rest) {
        auto& object=*state_->model.nodes.at(static_cast<int>(index));
        object.position.set(rest.position[0],rest.position[1],rest.position[2]);
        object.scale.set(rest.scale[0],rest.scale[1],rest.scale[2]);
        object.quaternion.set(rest.quaternion[0],rest.quaternion[1],rest.quaternion[2],rest.quaternion[3]);
        object.visible=rest.visible;
    }
    if(state_->selected_clip) {
        for(const auto& channel:state_->channels[*state_->selected_clip]) {
            // Channels outside the selected glTF scene have no runtime target.
            if(!state_->rest.count(channel.node)) continue;
            auto& object=*state_->model.nodes.at(static_cast<int>(channel.node));
            const auto upper=std::upper_bound(channel.times.begin(),channel.times.end(),seconds);
            const std::size_t first=upper==channel.times.begin() ? 0 :
                static_cast<std::size_t>(upper-channel.times.begin()-1);
            const std::size_t second=std::min(first+1,channel.times.size()-1);
            double fraction=0;
            if(!channel.step && seconds>channel.times[first] && first!=second) {
                fraction=(seconds-channel.times[first])/(channel.times[second]-channel.times[first]);
            }
            const auto& a=channel.values[first];
            const auto& b=channel.values[second];
            if(channel.path==SceneRuntime::Channel::Path::rotation) {
                object.quaternion.set(a[0],a[1],a[2],a[3]);
                if(fraction>0) object.quaternion.slerp(threepp::Quaternion(b[0],b[1],b[2],b[3]),fraction);
            } else {
                auto& target=channel.path==SceneRuntime::Channel::Path::position ? object.position : object.scale;
                target.set(a[0]+(b[0]-a[0])*fraction,
                           a[1]+(b[1]-a[1])*fraction,
                           a[2]+(b[2]-a[2])*fraction);
            }
        }
    }
    for(const auto& [index,controls]:state_->controls) {
        auto& object=*state_->model.nodes.at(static_cast<int>(index));
        for(unsigned axis=0;axis<3;++axis) {
            if(controls.position[axis]) object.position[axis]=*controls.position[axis];
            if(controls.scale[axis]) object.scale[axis]=*controls.scale[axis];
        }
        if(std::any_of(controls.rotation.begin(),controls.rotation.end(),[](const auto& angle){return angle.has_value();})) {
            threepp::Euler rotation;
            rotation.setFromQuaternion(object.quaternion,threepp::Euler::XYZ);
            rotation.set(controls.rotation[0].value_or(rotation.x),
                         controls.rotation[1].value_or(rotation.y),
                         controls.rotation[2].value_or(rotation.z));
            object.quaternion.setFromEuler(rotation);
        }
        if(controls.visible) object.visible=*controls.visible;
    }
    if(state_->model.scene) state_->model.scene->updateMatrixWorld(true);
}
} // namespace freej::blender
