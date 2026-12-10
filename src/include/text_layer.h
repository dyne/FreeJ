/*  FreeJ
 *  (c) Copyright 2005 Denis Roio aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 2 of the License,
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
 * "$Id: layer.h 670 2005-08-21 18:49:32Z jaromil $"
 *
 */

#ifndef __TEXT_LAYER_H__
#define __TEXT_LAYER_H__

#include <config.h>
#if defined WITH_TEXTLAYER

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <layer.h>
#include <utility>

namespace freej_edit { struct Json; }
namespace freej_text { class Caption; }


class TextLayer: public Layer {

 public:
  TextLayer();
  ~TextLayer();

  bool open(const char *file);
  void *feed();
  void close();

  void calculate_string_size(char *text, int *w, int *h);
  // calculates the width and height of a string if it would be printed with
  // current settings

  void write(const char *str);
  std::pair<int, int> set_caption(const freej_edit::Json &words, const freej_edit::Json &style);
  int caption_at(double seconds);
  void set_fgcolor(int r, int g, int b);
  void set_bgcolor(int r, int g, int b);
  bool set_font(const char *path, int sz);
  bool set_font(const char *path);
  bool set_fontsize(int sz);

 protected:
  bool _init();

 private:
  SDL_Color bgcolor;
  SDL_Color fgcolor;
  int size;

  TTF_Font *font;
  char *fontfile;
  char *fontname;
  std::shared_ptr<SDL_Surface> surf, pending_surface;
  std::unique_ptr<freej_text::Caption> caption;

  void stage_text(std::shared_ptr<SDL_Surface> surface);
  char *_get_fontfile(const char *name);

   // allow to use Factory on this class
  FACTORY_ALLOWED
};

#endif
#endif
