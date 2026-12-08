/*  FreeJ
 *
 *  Copyright (C) 2001-2010 Denis Roio <jaromil@dyne.org>
 *  Copyright (C) 2010    Andrea Guzzo <xant@xant.net>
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
 */

#ifndef __filter_instance_h__
#define __filter_instance_h__

#include <config.h>

#include <parameter.h>
#include <linklist.h>
#include <stdint.h>
#include <memory>
#include <factory.h>

class Filter;
struct Frei0rFrame;

class FilterInstance : public Entry {
  friend class Filter;
  friend class Layer;

 public:
  FilterInstance();
  FilterInstance(Filter *fr);
  virtual ~FilterInstance();

  virtual void init(Filter *fr);
  virtual uint32_t *process(float fps, uint32_t *inframe);
  // Timeline entry point; additive, without changing the existing vtable/layout.
  uint32_t *process_at(double seconds, uint32_t *inframe);
  // Packed, top-first BGRA bytes with straight alpha. Inputs are borrowed for
  // this call; output belongs to the instance until its next call or resize.
  // Sources retain the generator API. Failure returns nullptr before dispatch.
  uint32_t *process_frames_at(double seconds, const Frei0rFrame *inputs, size_t count);
  bool prepare_frame(unsigned width,unsigned height);
  // Reset plugin history at the current geometry, preserving cached controls.
  // Reproducible seeking must then replay every input/control tick from its
  // stable origin; reset cannot reset process-global randomness in a plugin.
  bool reset_frame();

  virtual bool set_parameter(int idx); ///< apply the parameter value
  bool set_parameter_value(int idx, void *value); ///< store and apply a typed parameter
  bool set_parameter_value(int idx, Parameter::Type type, const void *value);
  virtual bool get_parameter(int idx); ///< get the parameter value
  virtual bool apply(Layer *lay);

  virtual bool inuse();

  Layer *get_layer();

  // XXX - most of this stuff should be private or protected
  Filter *proto;

  bool active;

  void *core;
    
  uint32_t *outframe;

  Linklist<Parameter> parameters;

 protected:
  void set_layer(Layer *lay);

 private:
  Layer *layer;
  uint16_t frame_width_ = 0;
  uint16_t frame_height_ = 0;

  friend class Freior;
  friend class GeneratorLayer;
  bool allocate_output(size_t bytes);
  std::shared_ptr<Filter> prototype_owner_;
  uint32_t *frei0r_input_ = nullptr;

  FACTORY_ALLOWED
};

#endif
