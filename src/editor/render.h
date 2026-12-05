#ifndef FREEJ_EDITOR_RENDER_H
#define FREEJ_EDITOR_RENDER_H
#include "project.h"
#include <functional>
namespace freej_edit {
// Project must outlive the context-local source and its settled preparation.
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project);
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project,
    std::shared_ptr<const AudioData> audio);
Json render(const Project &project,const std::filesystem::path &output,
            const std::function<bool()> &cancelled={});
Json render_command(const Project &project,const std::filesystem::path &output);
}
#endif
