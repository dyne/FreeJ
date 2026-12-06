/*  FreeJ - blitter layer component
 *
 *  (c) Copyright 2004-2009 Denis Roio aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 3 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */


#include <algorithm>
#include "sdl_pixels.h"

#include <layer.h>
#include <blitter.h>
#include <context.h>
#include <iterator.h>
#include <linklist.h>


#include <sdl_screen.h>

#include <jutils.h>
#include <config.h>





Blit::Blit() :Entry() {
  sprintf(desc,"none");

  value = 0.0;

  fun = NULL;
  sdl_fun = nullptr;
  type = NONE;
  past_frame = NULL;

}

Blit::~Blit() {
  // clean up all parameters
  Parameter *par;
  par = parameters.begin();
  while(par) {
    par->rem();
    delete par;
    par = parameters.begin();
  }
}

Blitter::Blitter() : screen(nullptr), default_blit(nullptr), geo(nullptr) {}

Blitter::~Blitter() {

  Blit *b = blitlist.begin();
  while(b) {
    b->rem();
    delete(b);
    b = blitlist.begin();
  }

}



void Blitter::crop(Layer *layer, ViewPort *screen, Geometry *transformed)
{
  auto *source = transformed ? transformed : &layer->geo;
  crop_at(layer, screen, source, layer->geo.x - (int(source->w) - layer->geo.w) / 2,
          layer->geo.y - (int(source->h) - layer->geo.h) / 2);
}

void Blitter::set_placement(std::optional<SDL_Rect> box, LayoutFit fit, Uint8 opacity) {
  placement_ = box;
  fit_ = fit;
  opacity_ = box ? opacity : 255;
  geo = nullptr; // Recompute ordinary cropping when a slot is released.
  if (!box) placed_surface_.reset();
}

bool Blitter::prepare_frame(Layer *layer, ViewPort *viewport, Geometry *transformed, void *&pixels) {
  Geometry *source = transformed ? transformed : &layer->geo;
  if (!placement_) {
    if (layer->need_crop || geo != source) crop(layer, viewport, transformed);
    return true;
  }
  SDL_Rect destination = *placement_;
  SDL_Rect crop{0, 0, source->w, source->h};
  if (!opacity_ || !destination.w || !destination.h || !crop.w || !crop.h) {
    layer->current_blit->lay_height = 0;
    return true;
  }
  fit_layout_rects(crop, destination, fit_);
  if (source->w == destination.w && source->h == destination.h) {
    crop_at(layer, viewport, source, destination.x, destination.y);
    return true;
  }
  if (!placed_surface_ || placed_surface_->w != destination.w || placed_surface_->h != destination.h) {
    placed_surface_.reset(SDL_CreateSurface(destination.w, destination.h, freej_pixel_format()));
    if (!placed_surface_) return false;
    placed_geometry_.init(destination.w, destination.h, 32);
    placed_geometry_.bytewidth = placed_surface_->pitch;
  }
  std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> input(
      SDL_CreateSurfaceFrom(source->w, source->h, freej_pixel_format(), pixels, source->bytewidth),
      SDL_DestroySurface);
  if (!input || !SDL_SetSurfaceBlendMode(input.get(), SDL_BLENDMODE_NONE) ||
      !SDL_BlitSurfaceScaled(input.get(), &crop, placed_surface_.get(), nullptr, SDL_SCALEMODE_LINEAR))
    return false;
  pixels = placed_surface_->pixels;
  crop_at(layer, viewport, &placed_geometry_, destination.x, destination.y);
  return true;
}

void Blitter::crop_at(Layer *layer, ViewPort *screen, Geometry *source, int x, int y) {
  auto &blit = *layer->current_blit;
  geo = source;
  const int left = std::max(0, x);
  const int top = std::max(0, y);
  const int width = std::max(0, std::min(int(screen->geo.w), x + geo->w) - left);
  const int height = std::max(0, std::min(int(screen->geo.h), y + geo->h) - top);
  layer->need_crop = false;
  layer->hidden = width == 0 || height == 0;
  blit.lay_height = layer->hidden ? 0 : height;
  if (layer->hidden)
    return;

  const int src_x = left - x;
  const int src_y = top - y;
  if (blit.type == Blit::SDL) {
    blit.sdl_rect = {src_x, src_y, width, height};
    blit.sdl_destination = {left, top, width, height};
  } else {
    const int source_stride = geo->bytewidth / sizeof(uint32_t);
    blit.lay_bytepitch = width * sizeof(uint32_t);
    blit.lay_stride = source_stride;
    blit.scr_stride = screen->geo.w;
    blit.lay_offset = src_y * source_stride + src_x;
    blit.scr_offset = top * screen->geo.w + left;
  }
}

// Interpolate the completed blend with the original screen. This preserves
// the selected operator and source alpha throughout the fade.
static void mix_row(uint32_t *destination, const uint32_t *previous, int bytes, Uint8 opacity) {
  auto *after = reinterpret_cast<Uint8 *>(destination);
  const auto *before = reinterpret_cast<const Uint8 *>(previous);
  for (int i = 0; i < bytes; ++i)
    after[i] = (after[i] * opacity + before[i] * (255 - opacity) + 127) / 255;
}

void Blitter::draw_linear(Blit &blit, void *pixels, void *target) {
  auto *out = static_cast<uint32_t *>(target) + blit.scr_offset;
  auto *in = static_cast<uint32_t *>(pixels) + blit.lay_offset;
  const int count = blit.lay_bytepitch / sizeof(uint32_t);
  if (opacity_ != 255) previous_.resize(count);
  for (int row = 0; row < blit.lay_height; ++row) {
    auto *dst = out + row * blit.scr_stride;
    if (opacity_ != 255) std::copy_n(dst, count, previous_.begin());
    blit.fun(in + row * blit.lay_stride, dst, blit.lay_bytepitch, &blit.parameters);
    if (opacity_ != 255) mix_row(dst, previous_.data(), blit.lay_bytepitch, opacity_);
  }
}

const char *Blitter::draw_sdl(Blit &blit, void *pixels, SDL_Surface *target) {
  SDL_Rect src = blit.sdl_rect, dst = blit.sdl_destination;
  if (opacity_ == 255 || !target)
    return blit.sdl_fun(pixels, &src, target, &dst, geo, &blit.parameters);

  // Bound scratch memory by drawing the visible rectangle in short strips.
  const int rows = std::min(dst.h, 32);
  previous_.resize(size_t(dst.w) * rows);
  for (int y = 0; y < dst.h; y += rows) {
    SDL_Rect from{src.x, src.y+y, src.w, std::min(rows, dst.h-y)};
    SDL_Rect to{dst.x, dst.y+y, dst.w, from.h};
    auto *first = static_cast<uint32_t *>(target->pixels) + to.y * (target->pitch / 4) + to.x;
    for (int r = 0; r < from.h; ++r)
      std::copy_n(first + r * (target->pitch / 4), dst.w, previous_.data() + r * dst.w);
    if (const char *error = blit.sdl_fun(pixels, &from, target, &to, geo, &blit.parameters))
      return error;
    for (int r = 0; r < from.h; ++r)
      mix_row(first + r * (target->pitch / 4), previous_.data() + r * dst.w, dst.w * 4, opacity_);
  }
  return nullptr;
}
