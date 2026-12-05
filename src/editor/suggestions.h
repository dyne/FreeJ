#ifndef FREEJ_EDITOR_SUGGESTIONS_H
#define FREEJ_EDITOR_SUGGESTIONS_H
#include "project.h"
namespace freej_edit {
Json suggest_cuts(const Project &project,const std::string &clip,const Json &request,const Json &words);
Json suggest_command(const Project &project,const std::string &clip,const std::filesystem::path &request,
                     const std::filesystem::path &words);
}
#endif
