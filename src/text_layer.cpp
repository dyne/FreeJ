/*  FreeJ
 *  (c) Copyright 2005-2006 Denis Roio aka jaromil <jaromil@dyne.org>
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

#include <config.h>
#if defined WITH_TEXTLAYER

#include <fontconfig/fontconfig.h>

#include <context.h>
#include <text_layer.h>
#include <jutils.h>
#include <jsparser_data.h>
#include "sdl_pixels.h"
#include "text_caption.h"
#include "include/text_layout.h"
#include <stdexcept>
#include <filesystem>
#include <iomanip>
#include <sstream>

freej_text::Raster freej_text::raster(const std::vector<std::uint8_t> &font_bytes,int size,const std::string &text,int wrap,const std::string &align) {
  if (!TTF_WasInit() && !TTF_Init()) throw std::runtime_error(SDL_GetError());
  // The caller's verified buffer outlives both objects; reverse destruction
  // closes the font before its stream, including every exception path.
  std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> input(
      SDL_IOFromConstMem(font_bytes.data(),font_bytes.size()),SDL_CloseIO);
  if (!input) throw std::runtime_error(std::string("font_error: ")+SDL_GetError());
  std::unique_ptr<TTF_Font,decltype(&TTF_CloseFont)> pinned(TTF_OpenFontIO(input.get(),false,size),TTF_CloseFont);
  if (!pinned) throw std::runtime_error(std::string("font_error: ")+SDL_GetError());
  // Decode scalar values strictly; SDL_ttf's replacement glyph is not substitution permission.
  for (std::size_t i=0;i<text.size();) {
    auto first=static_cast<unsigned char>(text[i++]);
    std::uint32_t ch=first; int count=0;
    if (first>=0xc2 && first<=0xdf) { ch=first&31;count=1; }
    else if (first>=0xe0 && first<=0xef) { ch=first&15;count=2; }
    else if (first>=0xf0 && first<=0xf4) { ch=first&7;count=3; }
    else if (first>=128) throw std::runtime_error("invalid_utf8");
    for (int n=0;n<count;++n) {
      if (i==text.size() || (static_cast<unsigned char>(text[i])&192)!=128) throw std::runtime_error("invalid_utf8");
      ch=(ch<<6)|(static_cast<unsigned char>(text[i++])&63);
    }
    if ((count==1 && ch<128)||(count==2 && ch<2048)||(count==3 && ch<65536)||
        ch>0x10ffff||(ch>=0xd800 && ch<=0xdfff)||ch==0) throw std::runtime_error("invalid_utf8");
    if (ch!='\n' && !TTF_FontHasGlyph(pinned.get(),ch)) {
      std::ostringstream message;
      message<<"missing_glyph: U+"<<std::uppercase<<std::hex<<std::setfill('0')<<std::setw(4)<<ch;
      throw std::runtime_error(message.str());
    }
  }
  TTF_SetFontWrapAlignment(pinned.get(),align=="left" ? TTF_HORIZONTAL_ALIGN_LEFT :
      align=="right" ? TTF_HORIZONTAL_ALIGN_RIGHT : TTF_HORIZONTAL_ALIGN_CENTER);
  Raster out;
  if (!TTF_GetStringSizeWrapped(pinned.get(),text.c_str(),text.size(),wrap,&out.width,&out.height))
    throw std::runtime_error(SDL_GetError());
  if (out.width<1 || out.height<1 || out.width>8192 || out.height>8192 ||
      std::uint64_t(out.width)*out.height>16*1024*1024) throw std::runtime_error("text_overflow: raster exceeds limit");
  SDL_Color white{255,255,255,255};
  std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
      TTF_RenderText_Blended_Wrapped(pinned.get(),text.c_str(),text.size(),white,wrap),SDL_DestroySurface);
  if (!surface) throw std::runtime_error(SDL_GetError());
  out.width=surface->w;out.height=surface->h;
  out.alpha.resize(std::size_t(out.width)*out.height);
  for (int y=0;y<out.height;++y) for (int x=0;x<out.width;++x) {
    Uint8 r,g,b,a;
    if (!SDL_ReadSurfacePixel(surface.get(),x,y,&r,&g,&b,&a)) throw std::runtime_error(SDL_GetError());
    out.alpha[std::size_t(y)*out.width+x]=a;
  }
  return out;
}

// our objects are allowed to be created trough the factory engine
FACTORY_REGISTER_INSTANTIATOR(Layer, TextLayer, TextLayer, truetype);

TextLayer::TextLayer()
  :Layer() {
  func("%s this=%p",__PRETTY_FUNCTION__, this);

  // set defaults

  font = NULL;
  fontfile = NULL;
  fontname = NULL;

  size = 30;

  fgcolor.r = 0xff;
  fgcolor.g = 0xff;
  fgcolor.b = 0xff;
  fgcolor.a = 0xff;

  bgcolor.r = 0x00;
  bgcolor.g = 0x00;
  bgcolor.b = 0x00;
  bgcolor.a = 0xff;

  type = Layer::TEXT;
  set_name("TXT");
  jsclass = &txt_layer_class;

  { // setup specific layer parameters
    parameters = new Linklist<Parameter>();
    Parameter *param;
    
    param = new Parameter(Parameter::NUMBER);
    strcpy(param->name, "size");
    strcpy(param->description, "set the size of the font");
    parameters->append(param);
  }
}


TextLayer::~TextLayer() { 
  func("%s this=%p",__PRETTY_FUNCTION__, this);
  close();
}

bool TextLayer::open(const char *file) {
  // open a file and read its contents here?
  // skip it for now, this layer is mostly used for realtime printing
  // would be cool to implement something like justification and paragraph
  // formatting for long texts, left for later on...

  return true;
}

bool TextLayer::_init() {
  // width/height is skipped for its functionality
  // in fact the size is changing at every new print
  // so we'll call the Layer::_init(wdt,hgt) many times

  if (!TTF_WasInit() && !TTF_Init()) {
    error("Can't initialize SDL_ttf: %s", SDL_GetError());
    return false;
  }

  set_font("sans"); // just try one..

  opened = true;

  return true;
}

void TextLayer::close() {
  stop();
  deferred_calls->cancel_jobs();
  std::lock_guard<Layer> lock(*this);
  clear_frame();
  surf.reset();
  pending_surface.reset();
  caption.reset();
  if (font)
    TTF_CloseFont(font);
  font = nullptr;
  free(fontfile);
  free(fontname);
  fontfile = fontname = nullptr;
  opened = false;
}

void TextLayer::calculate_string_size(char *text, int *w, int *h) {
  TTF_GetStringSizeWrapped(font, text, 0, 0, w, h);
}

void TextLayer::set_fgcolor(int r, int g, int b) {
  fgcolor.r = r;
  fgcolor.g = g;
  fgcolor.b = b;
}

void TextLayer::set_bgcolor(int r, int g, int b) {
  bgcolor.r = r;
  bgcolor.g = g;
  bgcolor.b = b;
}

char *TextLayer::_get_fontfile(const char *name) {
  // An explicit asset path is pinned by the caller; never substitute it.
  std::error_code ec;
  if (std::filesystem::is_regular_file(name,ec)) return strdup(name);
  char *path = NULL;
  FcPattern *pat, *match;
  FcFontSet *fs;
  FcResult result;
  FcChar8 *file;

  if (!FcInit ()) { // if already initialized returns immediately
    error("Can't init font config library\n");
    return NULL;
  }

  pat = FcNameParse ((FcChar8 *)name);

  FcConfigSubstitute (0, pat, FcMatchPattern);
  FcDefaultSubstitute (pat);

  fs = FcFontSetCreate ();

  match = FcFontMatch (0, pat, &result);
  if (match) FcFontSetAdd (fs, match);

  FcPatternDestroy (pat);

  if (fs && fs->nfont > 0)
    if (FcPatternGetString(fs->fonts[0], FC_FILE, 0, &file) == FcResultMatch)
      path = strdup((const char *)file);

  FcFontSetDestroy (fs);
  
  return path;

}

bool TextLayer::set_font(const char *name, int sz) {
  char *path = _get_fontfile(name);
  if(!path) {
    error("Couldn't find a suitable font for name '%s'\n", name);
    return false;
  }
  // check font
  TTF_Font *tmpfont = TTF_OpenFont(path, sz);
  if(!tmpfont) {
    error("Couldn't load font file %s with size %d: %s\n", path, sz, SDL_GetError());
    free(path);
    return false;
  }
  // update object state
  if(fontname) free(fontname);
  fontname = strdup(name);
  if(fontfile) free(fontfile);
  fontfile = path;
  if(font) TTF_CloseFont(font);
  font = tmpfont;
  // TODO(shammash): the user should be able to set a style
  TTF_SetFontStyle(font, TTF_STYLE_NORMAL);
  // here can be also: TTF_STYLE_BOLD _ITALIC _UNDERLINE
  size = sz;
  return true;
}

bool TextLayer::set_font(const char *name) {
  return set_font(name, size);
}

bool TextLayer::set_fontsize(int sz) {
  if(!fontname) {
    error("You must specify a font before setting its size");
    return false;
  }
  char *tmpfn = strdup(fontname); // dup two times, but code should be clearer
  bool rv = set_font(tmpfn, sz);
  free(tmpfn);
  return rv;
}

void TextLayer::stage_text(std::shared_ptr<SDL_Surface> surface) {
  std::lock_guard<Layer> lock(*this);
  // A fast or paused script may submit several complete samples before the
  // next worker tick. Retain the newest surface and keep the published frame.
  pending_surface = std::move(surface);
}

std::pair<int, int> TextLayer::set_caption(const freej_edit::Json &words, const freej_edit::Json &style) {
  auto prepared = std::make_unique<freej_text::Caption>(font, fgcolor, words, style);
  const auto size = prepared->size();
  caption = std::move(prepared);
  return size;
}

int TextLayer::caption_at(double seconds) {
  if (!caption) throw std::runtime_error("TextLayer.captionAt requires a caption");
  auto sample = caption->sample(seconds);
  if (sample.surface) stage_text(std::move(sample.surface));
  return sample.word;
}

void TextLayer::write(const char *str) {
  // choose first font and initialize ready for printing
  
  if(!font) {
    error("no font selected on text layer %s, please choose one!", this->name);
    return;
  }

  // surf = TTF_RenderText_Blended(font, str, fgcolor);
  std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> tmp(
      TTF_RenderText_Shaded(font, str, 0, fgcolor, bgcolor), SDL_DestroySurface);
  if(!tmp) {
  	error("Error render text: %s", SDL_GetError());
	return;
  }
  std::shared_ptr<SDL_Surface> converted(SDL_ConvertSurface(tmp.get(), freej_pixel_format()), SDL_DestroySurface);
  if (converted) {
    if (caption) caption->invalidate();
    stage_text(std::move(converted));
  }
}

void *TextLayer::feed() {
  std::lock_guard<Layer> lock(*this);
  if (pending_surface) {
    if (geo.w != pending_surface->w || geo.h != pending_surface->h) {
      clear_frame();
      geo.init(pending_surface->w, pending_surface->h, 32);
      need_crop = true;
    }
    surf = std::move(pending_surface);
  }
  return surf ? surf->pixels : nullptr;
}

#endif
