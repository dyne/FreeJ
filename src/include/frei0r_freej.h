/*  FreeJ - Frei0r wrapper
 *  (c) Copyright 2007 Denis Rojo <jaromil@dyne.org>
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
 */

#ifndef __FREI0R_H__
#define __FREI0R_H__

#include <config.h>
#ifdef WITH_FREI0R

#include <vector>
#include <string>

#include <linklist.h>
#include <frei0r.h>
#include <filter.h>
#include <factory.h>

struct Frei0rFrame {
  const uint32_t *pixels;
  unsigned width, height;
};

class Freior: public Filter {
  friend class GenF0rLayer;
 public:

  Freior();
  virtual ~Freior();

  int type();
  int open(char *file);
  bool apply(Layer *lay, FilterInstance *instance);
  const char *description();
  const char *author();
  void print_info();
  int  get_parameter_type(int i);
  char *get_parameter_description(int i);

  f0r_plugin_info_t info;

  bool opened;
  std::string open_failure;

  // Public compatibility members used by existing native embeddings.
  std::vector<f0r_param_info_t> param_infos;
  decltype(&::f0r_set_param_value) f0r_set_param_value = nullptr;
  decltype(&::f0r_get_param_value) f0r_get_param_value = nullptr;
  decltype(&::f0r_construct) f0r_construct = nullptr;

  bool construct(FilterInstance *instance, unsigned width, unsigned height);
  unsigned input_count() const;
  bool process_frames(FilterInstance *, double seconds, const Frei0rFrame *, size_t count);
  static void get_parameter(FilterInstance *, Parameter *, int);
  static bool read_parameter(FilterInstance *, Parameter *, int);
  static void set_parameter(FilterInstance *, Parameter *, int);

 protected:
  void destruct(FilterInstance *inst);
  void update(FilterInstance *inst, double time, uint32_t *inframe, uint32_t *outframe);
  void init_parameters(Linklist<Parameter> &parameters);

 private:
  friend class Plugger;
  friend class FilterInstance;
  struct Module;
  int finish_open(Module *);
  bool dispatch(FilterInstance *, double, const uint32_t *const *, unsigned,
                uint32_t *, bool convert_bgra);
#ifdef FREEJ_FREI0R_BUNDLED
  bool open_descriptor(const struct f0r_plugin_descriptor *);
#endif
  Module *module;
  FACTORY_ALLOWED
};

#endif // WITH_FREI0R
#endif
