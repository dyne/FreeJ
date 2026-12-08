/*  FreeJ - Frei0r wrapper
 *
 *  Copyright (C) 2007-2010 Denis Roio <jaromil@dyne.org>
 *  Copyright (C) 2010    Andrea Guzzo   <xant@xant.net>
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
 * "$Id: $"
 *
 */

#include <config.h>

#ifdef WITH_FREI0R

#ifndef FREEJ_FREI0R_BUNDLED
#include <dlfcn.h>
#endif
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <frei0r_freej.h>
#ifdef FREEJ_FREI0R_BUNDLED
#include <frei0r/bundle.h>
#endif
#include <layer.h>
#include <jutils.h>

FACTORY_REGISTER_INSTANTIATOR(Filter, Freior, Frei0rFilter, core);

namespace {
struct Frei0rCallbacks {
  decltype(&::f0r_init) init;
  decltype(&::f0r_deinit) deinit;
  decltype(&::f0r_get_plugin_info) info;
  decltype(&::f0r_get_param_info) parameter;
  decltype(&::f0r_construct) construct;
  decltype(&::f0r_destruct) destruct;
  decltype(&::f0r_set_param_value) set;
  decltype(&::f0r_get_param_value) get;
  decltype(&::f0r_update) update;
  decltype(&::f0r_update2) update2;
};

#ifndef FREEJ_FREI0R_BUNDLED
template<class Function>
Function symbol(void *handle, const char *name) {
  return reinterpret_cast<Function>(dlsym(handle, name));
}

Frei0rCallbacks directory_callbacks(void *handle) {
  return {
    symbol<decltype(&::f0r_init)>(handle, "f0r_init"),
    symbol<decltype(&::f0r_deinit)>(handle, "f0r_deinit"),
    symbol<decltype(&::f0r_get_plugin_info)>(handle, "f0r_get_plugin_info"),
    symbol<decltype(&::f0r_get_param_info)>(handle, "f0r_get_param_info"),
    symbol<decltype(&::f0r_construct)>(handle, "f0r_construct"),
    symbol<decltype(&::f0r_destruct)>(handle, "f0r_destruct"),
    symbol<decltype(&::f0r_set_param_value)>(handle, "f0r_set_param_value"),
    symbol<decltype(&::f0r_get_param_value)>(handle, "f0r_get_param_value"),
    symbol<decltype(&::f0r_update)>(handle, "f0r_update"),
    symbol<decltype(&::f0r_update2)>(handle, "f0r_update2")
  };
}
#endif
}

// dlopen can return one library to multiple contexts or via multiple paths.
// Its global init/deinit pair spans all those registrations.
struct Freior::Module {
  Frei0rCallbacks abi;
  const void *identity;
  unsigned users = 0;
  bool initialized = false;
  f0r_plugin_info_t info{};
  std::vector<f0r_param_info_t> parameters;
  std::string plugin_name, plugin_author, plugin_explanation;
  std::vector<std::string> parameter_names, parameter_explanations;
  std::string failure;
  // Some C++ plugins rebuild their global parameter table on construction.
  // Serialize foreign calls per module so another placement cannot read that
  // table while it is being replaced. Instance buffers/controls stay separate.
  std::mutex calls;

  Module(Frei0rCallbacks callbacks, const void *key) : abi(callbacks), identity(key) {}
  ~Module() {
    if (initialized) abi.deinit();
#ifndef FREEJ_FREI0R_BUNDLED
    dlclose(const_cast<void *>(identity));
#endif
  }

  struct Catalog {
    std::mutex mutex;
    std::map<const void *, Module *> entries;
  };

  // CLI scripted quit uses std::exit with live layers. The lookup has process
  // lifetime; only releasing the last prototype may run plugin teardown.
  static Catalog &catalog() {
    static Catalog *const instance = new Catalog;
    return *instance;
  }

  bool start() {
    auto reject = [&](const char *reason) { failure = reason; return false; };
    if (!abi.init || !abi.deinit || !abi.info || !abi.construct || !abi.destruct)
      return reject("required lifecycle callback is missing");
    if (!abi.init()) return reject("plugin init returned failure");
    initialized = true;
    abi.info(&info);
    if (!info.name || !*info.name || info.frei0r_version != FREI0R_MAJOR_VERSION ||
        info.num_params < 0 || info.plugin_type < F0R_PLUGIN_TYPE_FILTER ||
        info.plugin_type > F0R_PLUGIN_TYPE_MIXER3 ||
        info.color_model < F0R_COLOR_MODEL_BGRA8888 || info.color_model > F0R_COLOR_MODEL_PACKED32)
      return reject("invalid plugin name, ABI version, kind, color model or parameter count");
    bool mixer = info.plugin_type == F0R_PLUGIN_TYPE_MIXER2 || info.plugin_type == F0R_PLUGIN_TYPE_MIXER3;
    if ((mixer && !abi.update2) || (!mixer && !abi.update)) return reject("required frame callback is missing");
    if (info.plugin_type == F0R_PLUGIN_TYPE_SOURCE && info.color_model == F0R_COLOR_MODEL_PACKED32) {
      warning("frei0r source %s has no defined channel order (PACKED32)", info.name);
      return reject("source PACKED32 has no defined channel order");
    }
    if (info.num_params && (!abi.parameter || !abi.set || !abi.get)) return reject("required parameter callback is missing");
    plugin_name = info.name;
    plugin_author = info.author ? info.author : "";
    plugin_explanation = info.explanation ? info.explanation : "";
    info.name = plugin_name.c_str();
    info.author = plugin_author.c_str();
    info.explanation = plugin_explanation.c_str();
    parameters.resize(info.num_params);
    parameter_names.resize(info.num_params);
    parameter_explanations.resize(info.num_params);
    for (int i = 0; i < info.num_params; ++i) {
      auto &p = parameters[i];
      abi.parameter(&p, i);
      if (!p.name || p.type < F0R_PARAM_BOOL || p.type > F0R_PARAM_STRING) return reject("invalid parameter name or type");
      // frei0r.hpp rebuilds its global parameter strings when constructing
      // another instance. Keep the facade's metadata independent of those
      // borrowed pointers, for every provider and every live prototype.
      parameter_names[i] = p.name;
      parameter_explanations[i] = p.explanation ? p.explanation : "";
      p.name = parameter_names[i].c_str();
      p.explanation = parameter_explanations[i].c_str();
    }
    return true;
  }

  static Module *acquire(Catalog &loaded, const void *key, const Frei0rCallbacks &abi, std::string *failure = nullptr) {
    auto found = loaded.entries.find(key);
    if (found != loaded.entries.end()) {
#ifndef FREEJ_FREI0R_BUNDLED
      dlclose(const_cast<void *>(key)); // balance this open of an already registered DSO
#endif
      ++found->second->users;
      return found->second;
    }
    std::unique_ptr<Module> candidate(new Module(abi, key));
    if (!candidate->start()) {
      if (failure) *failure = candidate->failure;
      return nullptr;
    }
    candidate->users = 1;
    loaded.entries.emplace(key, candidate.get());
    return candidate.release();
  }
#ifndef FREEJ_FREI0R_BUNDLED
  static Module *open(const char *file) {
    Catalog &loaded = catalog();
    std::lock_guard<std::mutex> lock(loaded.mutex);
    void *handle = dlopen(file, RTLD_LAZY | RTLD_LOCAL);
    return handle ? acquire(loaded, handle, directory_callbacks(handle)) : nullptr;
  }
#else
  static Module *open(const f0r_plugin_descriptor_t *d, std::string *failure) {
    if (!d->get_param_info || !d->set_param_value || !d->get_param_value) {
      *failure = "required bundle parameter callback is missing";
      return nullptr;
    }
    Frei0rCallbacks abi{d->init, d->deinit, d->get_plugin_info, d->get_param_info,
                        d->construct, d->destruct, d->set_param_value, d->get_param_value,
                        d->update, d->update2};
    Catalog &loaded = catalog();
    std::lock_guard<std::mutex> lock(loaded.mutex);
    return acquire(loaded, d, abi, failure);
  }
#endif

  void release() {
    Catalog &loaded = catalog();
    std::lock_guard<std::mutex> lock(loaded.mutex);
    if (!--users) {
      loaded.entries.erase(identity);
      delete this;
    }
  }
};

Freior::Freior() : info{}, opened(false), module(nullptr) {
  set_name("Unknown");
}

Freior::~Freior() {
  if (module) module->release();
}

int Freior::open(char *file) {
  if (opened || !file) return 0;
#ifdef FREEJ_FREI0R_BUNDLED
  return 0;
#else
  return finish_open(Module::open(file));
#endif
}

#ifdef FREEJ_FREI0R_BUNDLED
bool Freior::open_descriptor(const f0r_plugin_descriptor_t *descriptor) {
  return !opened && finish_open(Module::open(descriptor, &open_failure));
}
#endif

int Freior::finish_open(Module *candidate) {
  module = candidate;
  if (!module) return 0;
  opened = true;
  info = module->info;
  param_infos = module->parameters;
  f0r_set_param_value = module->abi.set;
  f0r_get_param_value = module->abi.get;
  f0r_construct = module->abi.construct;
  set_name(info.name);
  if (get_debug() > 2) print_info();
  return 1;
}

void Freior::print_info() {
  notice("frei0r %s by %s, type %d, color model %d, %d parameters",
         info.name, author(), info.plugin_type, info.color_model, info.num_params);
  for (const auto &p : module->parameters)
    act("%s (type %d) %s", p.name, p.type, p.explanation ? p.explanation : "");
}

void Freior::init_parameters(Linklist<Parameter> &parameters) {
  for (const auto &p : module->parameters) {
    auto *param = new Parameter(static_cast<Parameter::Type>(p.type));
    param->set_name(p.name);
    snprintf(param->description, sizeof(param->description), "%s", p.explanation ? p.explanation : "");
    param->filter_set_f = set_parameter;
    param->filter_get_f = get_parameter;
    parameters.append(param);
  }
}

void Freior::get_parameter(FilterInstance *instance, Parameter *param, int index) {
  read_parameter(instance,param,index);
}

bool Freior::read_parameter(FilterInstance *instance, Parameter *param, int index) {
  auto *prototype=static_cast<Freior *>(instance->proto);
  if (!instance->core || !param || index<1 || index>prototype->info.num_params ||
      int(param->type)!=prototype->get_parameter_type(index-1) || !prototype->module->abi.get) return false;
  std::lock_guard<std::mutex> call_lock(prototype->module->calls);
  const auto get = prototype->module->abi.get;
  const int i = index - 1;
  bool ok=false, changed=param->changed;
  switch (param->type) {
  case Parameter::BOOL: {
    f0r_param_bool v{};
    get(instance->core, &v, i);
    bool value=v>=0.5;
    ok=std::isfinite(v) && v>=0 && v<=1 && param->set(&value);
    break;
  }
  case Parameter::NUMBER: {
    double v{};
    get(instance->core, &v, i);
    ok=param->set(&v);
    break;
  }
  case Parameter::COLOR: {
    f0r_param_color_t v{};
    get(instance->core, &v, i);
    double color[] = {v.r,v.g,v.b};
    ok=param->set(color);
    break;
  }
  case Parameter::POSITION: {
    f0r_param_position_t v{};
    get(instance->core, &v, i);
    double point[] = {v.x,v.y};
    ok=param->set(point);
    break;
  }
  case Parameter::STRING: {
    // The string value crosses the ABI as char**. The legacy directory-host
    // header has an older char typedef, so spell the pointer explicitly.
    char *v=nullptr;
    get(instance->core,&v,i);
    ok=param->set(v ? v:const_cast<char *>(""));
    break;
  }
  default: break;
  }
  param->changed=changed;
  return ok;
}

void Freior::set_parameter(FilterInstance *instance, Parameter *param, int index) {
  if (!instance->core) return;
  auto *prototype=static_cast<Freior *>(instance->proto);
  if(index<1 || index>prototype->info.num_params || int(param->type)!=prototype->get_parameter_type(index-1)) return;
  const auto set = prototype->module->abi.set;
  if(!set) return;
  std::lock_guard<std::mutex> call_lock(prototype->module->calls);
  const int i = index - 1;
  const auto *values = static_cast<const double *>(param->value);
  switch (param->type) {
  case Parameter::BOOL: {
    f0r_param_bool v = *static_cast<bool *>(param->value) ? 1.0 : 0.0;
    set(instance->core, &v, i);
    break;
  }
  case Parameter::NUMBER: {
    f0r_param_double v = values[0];
    set(instance->core, &v, i);
    break;
  }
  case Parameter::COLOR: {
    f0r_param_color_t v{static_cast<float>(values[0]), static_cast<float>(values[1]), static_cast<float>(values[2])};
    set(instance->core, &v, i);
    break;
  }
  case Parameter::POSITION: {
    f0r_param_position_t v{values[0], values[1]};
    set(instance->core, &v, i);
    break;
  }
  case Parameter::STRING: {
    char *value=static_cast<char *>(param->value);
    set(instance->core,&value,i);
    break;
  }
  default: break;
  }
}

bool Freior::construct(FilterInstance *inst, unsigned width, unsigned height) {
  // Legacy live layers also construct at smaller dimensions. The canonical
  // frame API enforces the supported ABI geometry in prepare_frame instead.
  if (!module || inst->proto != this || inst->core || !width || !height ||
      width > UINT16_MAX || height > UINT16_MAX) return false;
  // One aligned slot per input. Copy even aligned input: the plugin
  // never receives a caller-owned raster or the output as an input buffer.
  const unsigned slots = input_count();
  const size_t pixels = size_t(width) * height;
  if (slots && pixels > SIZE_MAX / 4 / slots) return false;
  void *scratch = nullptr;
  if (slots && posix_memalign(&scratch, 16, pixels * 4 * slots) != 0) return false;
  {
    std::lock_guard<std::mutex> call_lock(module->calls);
    inst->core = module->abi.construct(width, height);
  }
  if (!inst->core) { free(scratch); return false; }
  free(inst->frei0r_input_);
  inst->frei0r_input_ = static_cast<uint32_t *>(scratch);
  inst->frame_width_ = width;
  inst->frame_height_ = height;
  // First construction imports verified defaults. Reconstruction restores all
  // cached controls; pending pre-construction values also take precedence.
  int index=1;
  for(auto *p=inst->parameters.begin();p;p=static_cast<Parameter *>(p->next),++index) {
    if(p->changed) { set_parameter(inst,p,index);p->changed=false; }
    else if(!read_parameter(inst,p,index)) { destruct(inst);return false; }
  }
  return true;
}

bool Freior::apply(Layer *layer, FilterInstance *instance) {
  if (info.plugin_type != F0R_PLUGIN_TYPE_FILTER || !construct(instance, layer->geo.w, layer->geo.h))
    return false;
  if (Filter::apply(layer, instance)) return true;
  destruct(instance);
  return false;
}

void Freior::destruct(FilterInstance *inst) {
  if (inst->core) {
    std::lock_guard<std::mutex> call_lock(module->calls);
    module->abi.destruct(inst->core);
    inst->core = nullptr;
  }
}

void Freior::update(FilterInstance *inst, double time, uint32_t *in, uint32_t *out) {
  // Preserve the historic physical byte lanes on the legacy live API.
  // Canonical BGRA consumers use process_frames instead.
  const uint32_t *inputs[] = {in};
  if (info.plugin_type == F0R_PLUGIN_TYPE_FILTER && in)
    dispatch(inst, time, inputs, 1, out, false);
  else if (info.plugin_type == F0R_PLUGIN_TYPE_SOURCE && !in)
    dispatch(inst, time, inputs, 0, out, false);
}

unsigned Freior::input_count() const {
  switch (info.plugin_type) {
  case F0R_PLUGIN_TYPE_FILTER: return 1;
  case F0R_PLUGIN_TYPE_MIXER2: return 2;
  case F0R_PLUGIN_TYPE_MIXER3: return 3;
  default: return 0;
  }
}

bool Freior::process_frames(FilterInstance *inst, double seconds, const Frei0rFrame *inputs, size_t count) {
  const unsigned expected = input_count();
  if (!expected || count != expected || !inputs || inst->frame_width_ < 8 || inst->frame_height_ < 8 ||
      inst->frame_width_ > 2048 || inst->frame_height_ > 2048 ||
      inst->frame_width_ % 8 || inst->frame_height_ % 8) return false;
  const uint32_t *frames[3] = {};
  for (unsigned i = 0; i < expected; ++i) {
    if (!inputs[i].pixels || inputs[i].width != inst->frame_width_ ||
        inputs[i].height != inst->frame_height_) return false;
    frames[i] = inputs[i].pixels;
  }
  return dispatch(inst, seconds, frames, expected, inst->outframe, true);
}

bool Freior::dispatch(FilterInstance *inst, double seconds, const uint32_t *const *inputs,
                      unsigned count, uint32_t *out, bool convert_bgra) {
  if (!module || inst->proto != this || !inst->core || (count && !inst->frei0r_input_) || !out ||
      !std::isfinite(seconds) || count != input_count() ||
      (count > 1 ? !module->abi.update2 : !module->abi.update)) return false;
  const size_t pixels = size_t(inst->frame_width_) * inst->frame_height_;
  const bool rgba = convert_bgra && info.color_model == F0R_COLOR_MODEL_RGBA8888;
  const uint32_t *frames[3] = {};
  for (unsigned i = 0; i < count; ++i) {
    if (!inputs[i]) return false;
    auto *copy = inst->frei0r_input_ + i * pixels;
    memcpy(copy, inputs[i], pixels * 4);
    if (rgba) {
      auto *bytes = reinterpret_cast<unsigned char *>(copy);
      for (size_t p = 0; p < pixels; ++p) std::swap(bytes[p*4], bytes[p*4+2]);
    }
    frames[i] = copy;
  }
  Filter::update(inst, seconds, nullptr, out);
  {
    std::lock_guard<std::mutex> call_lock(module->calls);
    if (count > 1)
      module->abi.update2(inst->core, seconds, frames[0], frames[1], frames[2], out);
    else
      module->abi.update(inst->core, seconds, frames[0], out);
  }
  if (rgba) {
    auto *bytes = reinterpret_cast<unsigned char *>(out);
    for (size_t p = 0; p < pixels; ++p) std::swap(bytes[p*4], bytes[p*4+2]);
  }
  return true;
}

const char *Freior::description()
{
    return info.explanation ? info.explanation : "";
}

const char *Freior::author()
{
    return info.author ? info.author : "";
}

int Freior::get_parameter_type(int i)
{
    return module && i >= 0 && i < info.num_params ? module->parameters[i].type : -1;
}

char *Freior::get_parameter_description(int i)
{
    return module && i >= 0 && i < info.num_params ? const_cast<char *>(module->parameters[i].explanation) : nullptr;
}

int Freior::type()
{
    return Filter::FREIOR;
}

#endif // WITH_FREI0R

