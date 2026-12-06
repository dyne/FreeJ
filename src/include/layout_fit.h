#pragma once

#include <SDL3/SDL_rect.h>
#include <algorithm>
#include <cstdint>

enum class LayoutFit { contain, cover, stretch };

// Inputs have positive dimensions. Crop or letterbox centrally using the same
// integer boundaries for an imported picture and a live video frame.
inline void fit_layout_rects(SDL_Rect &source, SDL_Rect &destination, LayoutFit fit) {
  const int64_t sw = source.w, sh = source.h, dw = destination.w, dh = destination.h;
  if (fit == LayoutFit::stretch || sw * dh == dw * sh) return;
  const bool wide = sw * dh > dw * sh;
  if (fit == LayoutFit::cover) {
    source.w = wide ? std::max<int64_t>(1, sh * dw / dh) : sw;
    source.h = wide ? sh : std::max<int64_t>(1, sw * dh / dw);
    source.x += (sw - source.w) / 2;
    source.y += (sh - source.h) / 2;
  } else {
    destination.w = wide ? dw : std::max<int64_t>(1, dh * sw / sh);
    destination.h = wide ? std::max<int64_t>(1, dw * sh / sw) : dh;
    destination.x += (dw - destination.w) / 2;
    destination.y += (dh - destination.h) / 2;
  }
}
