#pragma once

#include <config.h>
#ifdef WITH_TEXTLAYER

#include <SDL3_ttf/SDL_ttf.h>
#include <memory>
#include <utility>
#include "editor/json.h"

namespace freej_text {

double caption_time(const freej_edit::Json &value);

class Caption {
public:
  struct Sample {
    std::shared_ptr<SDL_Surface> surface;
    int word;
  };

  Caption(TTF_Font *font, SDL_Color ink, const freej_edit::Json &words, const freej_edit::Json &style);
  ~Caption();
  std::pair<int, int> size() const;
  Sample sample(double seconds);
  void invalidate();

private:
  struct Layout;
  std::unique_ptr<Layout> layout_;
};

} // namespace freej_text
#endif
