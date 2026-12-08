/*  FreeJ - FilterInstance base class
 *
 *  Copyright (C) 2001-2010 Denis Roio <jaromil@dyne.org>
 *  Copyright (C) 2010    Andrea Guzzo <xant@dyne.org>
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

$Id:$

 */

#include <config.h>
#include <layer.h>
#include <filter.h>
#include <frei0r_freej.h>

#include <jutils.h>

FACTORY_REGISTER_INSTANTIATOR(FilterInstance, FilterInstance, FilterInstance, core);


FilterInstance::FilterInstance()
 : Entry() 
{
  proto = NULL;
  core = NULL;
  outframe = NULL;
  active = false;
  layer = NULL;
}

FilterInstance::FilterInstance(Filter *fr)
	: Entry()
{
  proto = NULL;
  core = NULL;
  outframe = NULL;
  active = false;
  layer = NULL;
  init(fr);
}

FilterInstance::~FilterInstance() {
  func("~FilterInstance");

  rem();
  if(proto)
    proto->destruct(this);

  free(frei0r_input_);
  if(outframe)
    free(outframe);
  while (Parameter *parameter = parameters.begin())
    delete parameter;
}

bool FilterInstance::allocate_output(size_t bytes) {
  void *aligned = nullptr;
  if (!bytes || posix_memalign(&aligned, 16, bytes) != 0) return false;
  memset(aligned, 0, bytes);
  free(outframe);
  outframe = static_cast<uint32_t *>(aligned);
  return true;
}

void FilterInstance::init(Filter *fr)
{
  func("initializing instance for filter %s",fr->name);
  proto = fr;
  prototype_owner_ = fr->registry_owner_.lock();
  set_name(proto->name);
  fr->init_parameters(parameters);
  active = true;
}

uint32_t *FilterInstance::process(float fps, uint32_t *inframe) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
  if(!proto) {
    error("void filter instance was called for process: %p", this);
    return inframe;
  }
  proto->update(this, fps, inframe, outframe);
  return outframe;
}

uint32_t *FilterInstance::process_at(double seconds, uint32_t *inframe) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
  if (!proto) return inframe;
  proto->update(this, seconds, inframe, outframe);
  return outframe;
}

uint32_t *FilterInstance::process_frames_at(double seconds, const Frei0rFrame *inputs, size_t count) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
#ifdef WITH_FREI0R
  auto *effect = dynamic_cast<Freior *>(proto);
  if (effect && effect->process_frames(this, seconds, inputs, count)) return outframe;
#endif
  return nullptr;
}

bool FilterInstance::prepare_frame(unsigned width,unsigned height) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
#ifdef WITH_FREI0R
  auto *effect=dynamic_cast<Freior *>(proto);
  if(!effect || width<8 || height<8 || width>2048 || height>2048 || width%8 || height%8) return false;
  if (core && width == frame_width_ && height == frame_height_ && outframe) return true;
  if (core) for(auto *p=parameters.begin();p;p=static_cast<Parameter *>(p->next)) p->changed=true;
  effect->destruct(this);
  if (!effect->construct(this,width,height)) return false;
  if(allocate_output(std::size_t(width)*height*4)) return true;
  for(auto *p=parameters.begin();p;p=static_cast<Parameter *>(p->next)) p->changed=true;
  effect->destruct(this);
#endif
  return false;
}

bool FilterInstance::reset_frame() {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
#ifdef WITH_FREI0R
  auto *effect=dynamic_cast<Freior *>(proto);
  if(!effect || !core || !outframe) return false;
  for(auto *p=parameters.begin();p;p=static_cast<Parameter *>(p->next)) p->changed=true;
  effect->destruct(this);
  return effect->construct(this,frame_width_,frame_height_);
#else
  return false;
#endif
}

bool FilterInstance::set_parameter(int idx) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
  Parameter *param;
  param = (Parameter*)parameters[idx];

  if( ! param) {
    error("parameter [%u] not found in filter %s", idx, proto->name );
    return false;
  } else {
    func("parameter %s found in filter %s at position %u",
	 param->name, proto->name, idx);
  }

  if(!param->filter_set_f) {
    error("no filter callback function registered in this parameter");
    return false;
  }

  (*param->filter_set_f)(this, param, idx);

  return true;
}

bool FilterInstance::set_parameter_value(int idx, void *value) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
  auto *param = parameters.pick(idx);
  return param && param->filter_set_f && value && param->set(value) && set_parameter(idx);
}

bool FilterInstance::set_parameter_value(int idx, Parameter::Type type, const void *value) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
  auto *param=parameters.pick(idx);
  if(!core || !param || param->type!=type) return false;
  return set_parameter_value(idx,const_cast<void *>(value));
}

bool FilterInstance::get_parameter(int idx) {
  std::lock_guard<Linklist<Parameter>> lock(parameters);
  Parameter *param;
  param = (Parameter*)parameters[idx];

  if (!param) {
    error("parameter [%d] not found in filter %s", idx, proto->name);
    return false;
  } else {
    func("parameter %s found in filter %s at position %u",
	 param->name, proto->name, idx);
  }

  if(!param->filter_get_f) {
    error("no filter callback function registered in this parameter");
    return false;
  }

#ifdef WITH_FREI0R
  if(dynamic_cast<Freior *>(proto)) return Freior::read_parameter(this,param,idx);
#endif

  (*param->filter_get_f)(this, param, idx);

  return true;
}

bool FilterInstance::apply(Layer *lay)
{
    std::lock_guard<Layer> state_lock(*lay);
    std::lock_guard<Linklist<FilterInstance>> list_lock(lay->filters);
    bool ret = false;
    if (!layer && proto)
        ret = proto->apply(lay, this);
    return ret;
}
 
void FilterInstance::set_layer(Layer *lay)
{
    layer = lay;
}

Layer *FilterInstance::get_layer()
{
    return layer;
}

bool FilterInstance::inuse()
{
    if (layer)
        return true;
    return false;
}
