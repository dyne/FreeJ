#pragma once
#include "project.h"
#include <set>

namespace freej_edit {
void load_geometry_cues(Project &project, std::set<std::string> &ids,bool infer_duration);
Json geometry_cue_report(const Project &project, std::optional<Rational> time = {});
void check_geometry_cue_inputs(const Project &project);
void paint_geometry_cues(const Project &project, const SequenceLayout &layout,
    freej_engine::Frame &frame, Rational time, const std::function<void()> &check,bool transparent=false);
}
