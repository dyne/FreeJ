#ifndef FREEJ_EDITOR_CAPTION_GLOSSARY_H
#define FREEJ_EDITOR_CAPTION_GLOSSARY_H

#include "json.h"

namespace freej_edit {
struct Project;
using CaptionGlossary = std::map<std::vector<std::string>,std::string>;

CaptionGlossary load_caption_glossary(const Json &value);
Json suggest_captions(const Project &project,const std::string &attachment_id);
}

#endif
