/*  FreeJ
 *  (c) Copyright 2009 Denis Roio aka jaromil <jaromil@dyne.org>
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

#include <config.h>

#include <stdlib.h>

#include <layer.h>
#include <blitter.h>

#include <jutils.h>
#include <soft_screen.h>
#include "engine/composition_tick.h"
#include "engine/work_observer.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

// our objects are allowed to be created trough the factory engine
FACTORY_REGISTER_INSTANTIATOR(ViewPort, SoftScreen, Screen, soft);




SoftScreen::SoftScreen()
  : ViewPort() {

  screen_buffer = NULL;
  set_name("SOFT");
}

SoftScreen::~SoftScreen() {
  func("%s",__PRETTY_FUNCTION__);
  if(screen_buffer) free(screen_buffer);
}

void SoftScreen::setup_blits(Layer *lay) {

  Blitter *b = new Blitter();

  setup_linear_blits(b);

  lay->blitter = b;

  lay->set_blit("RGB"); // default

}

bool SoftScreen::_init() {

  screen_buffer = calloc(1, geo.bytesize);
  return screen_buffer != nullptr;
}

void SoftScreen::blit(Layer *src) {
  if(src->screen != this) {
    error("%s: blit called on a layer not belonging to screen",
	  __PRETTY_FUNCTION__);
    return;
  }

  auto *b = src->current_blit;
  if (!b || !b->fun)
    return;
  void *pixels = src->buffer;
  if (!src->blitter->prepare_frame(src, this, nullptr, pixels)) return;
  if (!b->lay_height)
    return;

  src->blitter->draw_linear(*b, pixels, get_surface());

}

void SoftScreen::set_buffer(void *buf) {
  if(screen_buffer) free(screen_buffer);
  screen_buffer = buf;
}

void *SoftScreen::coords(int x, int y) {
  return static_cast<uint32_t *>(get_surface()) + y * geo.w + x;
}

void *SoftScreen::get_surface() {
  if(!screen_buffer) {
    error("SOFT screen output is not properly initialised via set_buffer");
    error("this will likely segfault FreeJ");
    return NULL;
  }
  return screen_buffer;
}

namespace freej_engine {
FrameLease compose_software(const CompositionView &view,const std::vector<Contribution> &sources,const std::function<void()> &checkpoint) {
  if (!view.width || !view.height || view.width>std::numeric_limits<std::size_t>::max()/4/view.height)
    throw std::invalid_argument("invalid composition geometry");
  auto output=std::make_shared<Frame>();
  output->layout={view.width,view.height,std::size_t(view.width)*4,FrameFormat::rgba32};
  output->pixels.resize(std::size_t(view.width)*view.height,0);
  WorkObserver::Phase progress("compositing pixels");
  progress.work("pixels",output->pixels.size()*view.sources.size());
  std::uint64_t completed=0;
  const bool single=view.sources.size()==1;
  for (auto index:view.sources) {
    const auto &picture=*sources.at(index).picture;
    if (picture.layout.width!=view.width || picture.layout.height!=view.height ||
        picture.layout.stride_bytes!=std::size_t(view.width)*4 ||
        picture.layout.format!=FrameFormat::rgba32 || picture.pixels.size()!=output->pixels.size())
      throw std::invalid_argument("composition requires matching native 32-bit source geometry");
    if (single) {
      // One straight-alpha layer over transparent black preserves all
      // visible pixels and normalizes hidden RGB in fully transparent pixels.
      constexpr std::size_t batch=65536;
      for (std::size_t start=0;start<picture.pixels.size();start+=batch) {
        const auto count=std::min(batch,picture.pixels.size()-start);
        std::transform(picture.pixels.data()+start,picture.pixels.data()+start+count,
            output->pixels.data()+start,[](std::uint32_t pixel) { return pixel>>24 ? pixel : 0u; });
        if (checkpoint) checkpoint();
        progress.update(start+count);
      }
      return output;
    }
    // Straight alpha over transparent black, in declared bottom-to-top order.
    for (std::size_t i=0;i<output->pixels.size();++i) {
      auto in=picture.pixels[i],under=output->pixels[i];
      unsigned a=in>>24,b=under>>24,weight=b*(255-a);
      unsigned alpha=a*255+weight;
      std::uint32_t result=((alpha+127)/255)<<24;
      if (alpha) for (unsigned shift: {0u,8u,16u}) {
        auto value=(((in>>shift)&255)*a*255+((under>>shift)&255)*weight+alpha/2)/alpha;
        result|=value<<shift;
      }
      output->pixels[i]=result;
      if ((i+1)%65536==0 || i+1==output->pixels.size()) {
        if (checkpoint) checkpoint();
        progress.update(completed+i+1);
      }
    }
    completed+=output->pixels.size();
  }
  return output;
}
}

