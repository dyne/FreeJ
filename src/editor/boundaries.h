#ifndef FREEJ_EDITOR_BOUNDARIES_H
#define FREEJ_EDITOR_BOUNDARIES_H
#include "project.h"
namespace freej_edit {
Json boundary_index(const Project &project,const std::string &clip,const Json &settings,
                    const Json &words,bool map);
Json boundary_command(const Project &project,const std::string &clip,
                      const std::filesystem::path &settings,const std::filesystem::path &words,bool map);
}
#endif
