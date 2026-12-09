#ifndef FREEJ_EDITOR_PROJECT_YAML_H
#define FREEJ_EDITOR_PROJECT_YAML_H

#include "json.h"
#include <filesystem>

namespace freej_edit {

bool is_yaml_project(const std::filesystem::path &path);
Json parse_project_yaml(const std::string &text);
std::string project_document_text(const std::filesystem::path &path,const Json &document);

}
#endif
