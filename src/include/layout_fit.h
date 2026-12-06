#pragma once

#include <SDL3/SDL_rect.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

enum class LayoutFit { contain, cover, stretch };

inline SDL_Rect round_layout_edges(float x, float y, float width, float height) {
  const int left=std::round(x), top=std::round(y);
  return {left,top,int(std::round(x+width))-left,int(std::round(y+height))-top};
}

// Display dimensions may incorporate a rational source pixel aspect.
inline void contain_layout_rect(SDL_Rect &destination, int64_t sw, int64_t sh) {
  const int64_t dw=destination.w, dh=destination.h;
  const bool wide=sw * dh > dw * sh;
  destination.w = wide ? dw : std::max<int64_t>(1, dh * sw / sh);
  destination.h = wide ? std::max<int64_t>(1, dw * sh / sw) : dh;
  destination.x += (dw - destination.w) / 2;
  destination.y += (dh - destination.h) / 2;
}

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
    contain_layout_rect(destination,sw,sh);
  }
}
