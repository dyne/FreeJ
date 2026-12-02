/*  FreeJ
 *  Frei0r generator layer
 *  (c) Copyright 2007 - 2009 Denis Roio <jaromil@dyne.org>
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
 */

#include <stdlib.h>

#include <config.h>

#include <generator_layer.h>
#include <frei0r_freej.h>
#include <fps.h>

#include <jutils.h>
#include <context.h>

// Keep the factory key used by native callers.
FACTORY_REGISTER_INSTANTIATOR(Layer, GeneratorLayer, GeneratorLayer, ff_f0r);

GeneratorLayer::GeneratorLayer()
  :Layer() {

  generator = NULL;
  generators = NULL;

  type = Layer::GENERATOR;
  set_name("GEN");
  //jsclass = &gen0r_layer_class;
  //  set_filename("/particle generator");
  swap_buffer = NULL;
}

GeneratorLayer::~GeneratorLayer() {
  stop();
  close();
  if (swap_buffer)
    free(swap_buffer);
}

#ifdef WITH_FREI0R
static void get_frei0r_layer_parameter(Layer *lay, Parameter *param, int idx) {
  Freior::get_parameter(static_cast<GeneratorLayer *>(lay)->generator, param, idx);
}
static void set_frei0r_layer_parameter(Layer *lay, Parameter *param, int idx) {
  Freior::set_parameter(static_cast<GeneratorLayer *>(lay)->generator, param, idx);
}
#endif

void GeneratorLayer::register_generators(Linklist<Filter> *gens) {
  generators = gens;
  act("%u generators available", gens->len());
}

bool GeneratorLayer::open(const char *file) {
#ifdef WITH_FREI0R
  func("%s - %s",__PRETTY_FUNCTION__, file);

  if(!generators) {
    error("No generators registered");
    return false;
  }

  auto *proto = dynamic_cast<Freior *>(generators->search(file));
  if(!proto) {
    error("generator not found: %s", file);
    return(false);
  }

  close();

  generator = Factory<FilterInstance>::new_instance("FilterInstance");
  if (!generator) return false;
  generator->init(proto);

  if (!proto->construct(generator, geo.w, geo.h)) {
    error("freior constructor returned NULL instantiating generator %s", file);
    close();
    return false;
  }
  parameters = &generator->parameters;
  for (auto *param = parameters->begin(); param; param = static_cast<Parameter *>(param->next)) {
    param->layer_set_f = param->filter_set_f ? set_frei0r_layer_parameter : nullptr;
    param->layer_get_f = param->filter_get_f ? get_frei0r_layer_parameter : nullptr;
  }

  if (!generator->allocate_output(geo.bytesize)) {
    close();
    return false;
  }
  set_filename(file);
  opened = true;
  return true;
#else
  (void)file;
  return false;
#endif
}

void GeneratorLayer::close() {
  if(generator) {
    parameters = nullptr; // owned by the generator instance
    delete generator;
    generator = NULL;
  }
  opened = false;
}

bool GeneratorLayer::_init() {
  
  //  open("lissajous0r");
  //  open("ising0r");

  if (!swap_buffer)
    swap_buffer = malloc(geo.bytesize);
  else { // if changing context ensure we can handle its resolution
    swap_buffer = realloc(swap_buffer, geo.bytesize);
  }
  return(true);
}

void *GeneratorLayer::feed() {
  void *res;
  if (generator) {
      res = generator->process(fps.get(), NULL);
      jmemcpy(swap_buffer, res, geo.bytesize);
  }
  return swap_buffer;
}

    
