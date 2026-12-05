#ifndef FREEJ_EDITOR_RENDER_H
#define FREEJ_EDITOR_RENDER_H
#include "project.h"
#include <functional>
namespace freej_edit {
Json render(const Project &project,const std::filesystem::path &output,
            const std::function<bool()> &cancelled={});
Json render_command(const Project &project,const std::filesystem::path &output);
}
#endif
