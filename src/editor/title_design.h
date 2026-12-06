#ifndef FREEJ_EDITOR_TITLE_DESIGN_H
#define FREEJ_EDITOR_TITLE_DESIGN_H

#include "json.h"

namespace freej_edit {
// Resolve the authored role and color tokens before the ordinary title validator.
void validate_design(const Json &design);
Json resolve_title(const Json &design, const Json &cue, const std::string &format,
                   const std::string &field);
}
#endif
