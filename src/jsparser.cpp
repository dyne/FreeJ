/*  FreeJ
 *
 *  Copyright (C) 2004-2010 Denis Roio       <jaromil@dyne.org>
 *  Copyright (C) 2004-2006 Silvano Galliani <kysucix@dyne.org>
 *  Copyright (C) 2010      Andrea Guzzo     <xant@dyne.org>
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
 * "$Id$"
 *
 */

#include "script_thread.h"
#include <string.h>
#include <algorithm>
#include <jsfriendapi.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/GCAPI.h>
#include <js/Initialization.h>
#include <js/Interrupt.h>
#include <js/SourceText.h>
#include <js/friend/MicroTask.h>
#include <mozilla/ScopeExit.h>


#include <context.h>
#include <signal.h>
#include <config.h>
#include <exceptions.h>
#include <jutils.h>
#include <errno.h>

#include <callbacks_js.h>
#include <controller.h>
#include <jsparser.h>
#include <jsparser_data.h> // private data header
#include <osc_ctrl.h>
#include <video_encoder.h>
#include <audio_collector.h>

#include <impl_layers.h>
#include <linklist.h>

#ifdef WITH_PDF
#include "pdf_layer_js.h"
#endif
#ifdef FREEJ_WITH_BLENDER
#include "blender_layer_js.h"
#endif
#ifdef WITH_LUNASVG
#include "lunasvg_layer_js.h"
#endif

Context *global_environment;

namespace {
std::atomic<ShowId> next_show_id{1};
std::atomic<size_t> physical_contexts{0};
thread_local std::weak_ptr<JSContext> thread_context;


std::shared_ptr<JSContext> acquire_context() {
  if (auto existing = thread_context.lock())
    return existing;
  if (!JS_IsInitialized() || strcmp(JS_GetImplementationVersion(), "JavaScript-C" FREEJ_MOZJS_VERSION) != 0)
    return {};
  JSContext *cx = JS_NewContext(32 * 1024 * 1024);
  if (!cx)
    return {};
  ++physical_contexts;
  std::shared_ptr<JSContext> result(cx, [](JSContext *context) {
    JS_DestroyContext(context);
    --physical_contexts;
  });
  if (!js::UseInternalJobQueues(cx) || !JS::InitSelfHostedCode(cx) ||
      !JS_AddInterruptCallback(cx, js_static_branch_callback))
    return {};
  thread_context = result;
  return result;
}
}

JsRealmScope::JsRealmScope(JsExecutionContext &execution)
  : execution_(execution), previous_(js_execution(execution.cx)), realm_(execution.cx, execution.obj) {
  ++execution_.active_entries_;
  ++execution_.parser->evaluation_depth_;
  auto &parser = *execution_.parser;
  std::lock_guard<std::mutex> lock(parser.interrupt_mutex_);
  previous_target_ = parser.interrupt_target_;
  parser.interrupt_target_ = &execution_;
  if (parser.stop_next_) {
    execution_.stop_requested_ = true;
    parser.stop_next_ = false;
  }
  if (execution_.stop_requested_)
    JS_RequestInterruptCallback(execution_.cx);
}

JsRealmScope::~JsRealmScope() {
  --execution_.active_entries_;
  --execution_.parser->evaluation_depth_;
  {
    auto &parser = *execution_.parser;
    std::lock_guard<std::mutex> lock(parser.interrupt_mutex_);
    parser.interrupt_target_ = previous_target_;
  }
  if (previous_ && previous_->stop_requested_)
    JS_RequestInterruptCallback(execution_.cx);
}

JsExecutionContext::JsExecutionContext(JsParser *jsParser)
  : parser(jsParser), cx(parser->physical_.get()), obj(cx) {
  JS::RealmOptions options;
  obj = JS_NewGlobalObject(cx, &global_class, nullptr, JS::FireOnNewGlobalHook, options);
  if (!obj)
    return;
  JsRealmScope realm(*this);
  JS::SetRealmPrivate(JS::GetCurrentRealmOrNull(cx), this);
  if (!init_class()) {
    js_report_exception(cx);
    JS::SetRealmPrivate(JS::GetCurrentRealmOrNull(cx), nullptr);
    obj = nullptr;
    return;
  }
  ++parser->executions_;
  counted_ = true;
}

JsExecutionContext::~JsExecutionContext() {
  if (!obj)
    return;
  JSAutoRealm realm(cx, obj);
  JS::SetRealmPrivate(JS::GetCurrentRealmOrNull(cx), nullptr);
  release_bindings_after(0);
  while (!encoders_.empty()) {
    auto *encoder = encoders_.begin()->first;
    if (encoder->list)
      encoder->screen->remove_encoder(encoder);
    else
      delete encoder;
  }
  for (auto &entry : layers_)
    js_set_private(entry.second.wrapper, nullptr);
  layers_.clear();
#ifdef WITH_AUDIO
  if (has_live_source_) --parser->live_beat_realms_;
  beat_sources_.clear();
#endif
  audio_collectors_.clear();
  if (counted_) --parser->executions_;
}

void JsExecutionContext::release_bindings_after(std::uint64_t generation)
{
#ifdef WITH_AUDIO
  release_beat_listeners_after(generation);
#endif
  // Stop receivers before the callbacks they own, while the context is valid.
  while (!osc_receivers_.empty() && osc_receivers_.back().generation > generation) {
    auto *receiver = osc_receivers_.back().object;
    receiver->unbind_receiver();
    receiver->env->rem_controller(receiver);
  }
  while (!controller_listeners_.empty() && controller_listeners_.back().generation > generation)
    delete controller_listeners_.back().object;
}

bool JsExecutionContext::bind_layer(const std::shared_ptr<Layer> &layer, JSObject *wrapper) {
  layers_.try_emplace(layer.get(), cx, layer, wrapper);
  return true;
}

bool JsExecutionContext::bind_encoder(VideoEncoder *encoder, JSObject *wrapper) {
  encoders_.try_emplace(encoder, cx, wrapper);
  encoder->script_owner_ = this;
  return true;
}

void JsExecutionContext::forget_encoder(VideoEncoder *encoder) {
  if (!script_thread::is_owner())
    return parser->with_owner([&] { forget_encoder(encoder); });
  auto binding = encoders_.find(encoder);
  js_set_private(binding->second, nullptr);
  encoders_.erase(binding);
}

bool JsExecutionContext::init_class() {

  if (!JS::InitRealmStandardClasses(cx))
    return false;

  /* Declare shell functions */
  if (!JS_DefineFunctions(cx, obj, global_functions)) {
    error("JsParser :: error defining global functions");
    return false;
  }

  ///////////////////////////////////////////////////////////
  // Initialize classes

  JS::RootedObject object_proto(cx); // reminder for inher.
  JS::RootedObject layer_object(cx); // used in REGISTER_CLASS macro
  // Screen (in C++ ViewPort) has only one class type
  // all implementations are masked behind the factory
  REGISTER_CLASS("Screen",
    screen_class,
    (js_construct<&screen_class, screen_constructor>),
    screen_properties,
    screen_methods,
    nullptr);

  REGISTER_CLASS("Parameter",
    parameter_class,
    (js_construct<&parameter_class, parameter_constructor>),
    parameter_properties,
    parameter_methods,
    nullptr);

  REGISTER_CLASS("Layer",
    layer_class,
    (js_construct<&layer_class, layer_constructor>),
    layer_properties,
    layer_methods,
    nullptr);
  object_proto = layer_object; // following registrations inherit from parent class Layer

#ifdef WITH_PDF
  if (!register_pdf_layer_js(cx, obj, object_proto))
    return false;
#endif
#ifdef FREEJ_WITH_BLENDER
  if (!register_blender_layer_js(cx, obj, object_proto))
    return false;
#endif
#ifdef WITH_LUNASVG
  svg_node_prototype_.init(cx);
  svg_text_prototype_.init(cx);
  if (!register_svg_layer(cx, obj, object_proto, &svg_node_prototype_, &svg_text_prototype_))
    return false;
#endif

  REGISTER_CLASS("GeometryLayer",
    geometry_layer_class,
    (js_construct<&geometry_layer_class, geometry_layer_constructor>),
    NULL,
    geometry_layer_methods,
    object_proto);

  REGISTER_CLASS("GeneratorLayer",
    generator_layer_class,
    (js_construct<&generator_layer_class, generator_layer_constructor>),
    NULL,
    generator_layer_methods,
    object_proto);

  REGISTER_CLASS("ImageLayer",
    image_layer_class,
    (js_construct<&image_layer_class, image_layer_constructor>),
    NULL,
    image_layer_methods,
    object_proto);


#ifdef WITH_AUDIO
  REGISTER_CLASS("AudioJack",
    js_audio_jack_class,
    (js_construct<&js_audio_jack_class, js_audio_jack_constructor>),
    NULL, // properties
    js_audio_jack_methods,
    object_proto);
  REGISTER_CLASS("BeatSource", js_beat_source_class,
    (js_construct<&js_beat_source_class, js_beat_source_constructor>),
    nullptr, js_beat_source_methods, object_proto);
#endif

  REGISTER_CLASS("CamLayer",
    cam_layer_class,
    (js_construct<&cam_layer_class, cam_layer_constructor>),
    cam_layer_properties,
    cam_layer_methods,
    object_proto);

#if defined WITH_FFMPEG
  REGISTER_CLASS("MovieLayer",
    video_layer_class,
    (js_construct<&video_layer_class, video_layer_constructor>),
    NULL, // properties
    video_layer_methods,
    object_proto);
#endif

#if defined WITH_TEXTLAYER
  REGISTER_CLASS("TextLayer",
    txt_layer_class,
    (js_construct<&txt_layer_class, txt_layer_constructor>),
    NULL, // properties
    txt_layer_methods,
    object_proto);
#endif

#ifdef WITH_XGRAB
  REGISTER_CLASS("XGrabLayer",
    js_xgrab_class,
    (js_construct<&js_xgrab_class, js_xgrab_constructor>),
    NULL, // properties
    js_xgrab_methods,
    object_proto);
#endif

#ifdef WITH_CAIRO
  REGISTER_CLASS("VectorLayer",
    vector_layer_class,
    (js_construct<&vector_layer_class, vector_layer_constructor>),
    vector_layer_properties,
    vector_layer_methods,
    object_proto);
#endif

  REGISTER_CLASS("Filter",
    filter_class,
    (js_construct<&filter_class, filter_constructor>),
    filter_properties,
    filter_methods,
    nullptr);

// controller classes
  REGISTER_CLASS("Controller",
    js_ctrl_class,
    nullptr,
    NULL, // properties
    js_ctrl_methods,
    nullptr);
  object_proto = layer_object;

  REGISTER_CLASS("KeyboardController",
    js_kbd_ctrl_class,
    (js_construct<&js_kbd_ctrl_class, js_kbd_ctrl_constructor>),
    NULL, // properties
    js_kbd_ctrl_methods,
    object_proto);

  REGISTER_CLASS("MouseController",
    js_mouse_ctrl_class,
    (js_construct<&js_mouse_ctrl_class, js_mouse_ctrl_constructor>),
    NULL, // properties
    js_mouse_ctrl_methods,
    object_proto);

  REGISTER_CLASS("JoystickController",
    js_joy_ctrl_class,
    (js_construct<&js_joy_ctrl_class, js_joy_ctrl_constructor>),
    NULL, // properties
    js_joy_ctrl_methods,
    object_proto);

  REGISTER_CLASS("TriggerController",
    js_trigger_ctrl_class,
    (js_construct<&js_trigger_ctrl_class, js_trigger_ctrl_constructor>),
    NULL, // properties
    js_trigger_ctrl_methods,
    object_proto);

  REGISTER_CLASS("ViMoController",
    js_vimo_ctrl_class,
    (js_construct<&js_vimo_ctrl_class, js_vimo_ctrl_constructor>),
    NULL, // properties
    js_vimo_ctrl_methods,
    object_proto);

#ifdef WITH_MIDI
  REGISTER_CLASS("MidiController",
    js_midi_ctrl_class,
    (js_construct<&js_midi_ctrl_class, js_midi_ctrl_constructor>),
    NULL, // properties
    js_midi_ctrl_methods,
    object_proto);
#endif

  REGISTER_CLASS("OscController",
    js_osc_ctrl_class,
    (js_construct<&js_osc_ctrl_class, js_osc_ctrl_constructor>),
    NULL, // properties
    js_osc_ctrl_methods,
    object_proto);

#ifdef WITH_CWIID
  REGISTER_CLASS("WiiController",
    js_wii_ctrl_class,
    (js_construct<&js_wii_ctrl_class, js_wii_ctrl_constructor>),
    NULL, // properties
    js_wii_ctrl_methods,
    object_proto);
#endif

#ifdef WITH_OGGTHEORA
// encoder class
  REGISTER_CLASS("VideoEncoder",
    js_vid_enc_class,
    (js_construct<&js_vid_enc_class, js_vid_enc_constructor>),
    NULL, // properties
    js_vid_enc_methods,
    nullptr);
#endif

  //JS_DefineProperties(global_context, layer_object, layer_properties);
  return true;
}

/////////////// JsParser ////////////////

// A script may request reset while its native call and JS frames are live.
class JsParser::EvaluationScope {
public:
  explicit EvaluationScope(JsParser &parser) : parser_(parser) {
    ++parser_.evaluation_depth_;
  }
  ~EvaluationScope() { --parser_.evaluation_depth_; }

private:
  JsParser &parser_;
};

void JsParser::with_owner(const std::function<void()> &work) const {
  script_thread::on_owner(work);
}

#ifdef WITH_AUDIO
bool JsParser::accepts_beat_callbacks() const {
  if (!owner_) return !reset_pending_;
  std::lock_guard<BaseLinklist> registry(owner_->controllers);
  return !reset_pending_ && !owner_->reset_requested_ && !owner_->resetting_ && !owner_->quit;
}

void JsParser::dispatch_live_beats() {
  if (!live_beat_realms_.load()) return;
  if (!script_thread::is_owner())
    return with_owner([&] { dispatch_live_beats(); });
  if (dispatching_beats_ || !accepts_beat_callbacks()) return;
  dispatching_beats_ = true;
  auto restore = mozilla::MakeScopeExit([&] { dispatching_beats_ = false; });
  {
    EvaluationScope evaluation(*this);
    // Keep existing executions alive for this traversal. A show opened from
    // a listener starts participating on the next frame.
    std::vector<JsExecutionContext *> active;
    auto include = [&](JsExecutionContext *execution) {
      if (execution && execution->has_live_source_) active.push_back(execution);
    };
    include(global_runtime);
    include(console_.get());
    for (auto *show = runtimes.begin(); show; show = static_cast<JsExecutionContext *>(show->next))
      include(show);
    for (auto *execution : active)
      if (execution->accepts_beat_callbacks()) execution->pump_beats();
  }
  settle_script_changes();
}
#endif

JsParser::JsParser(Context *env) : owner_(env) {
  with_owner([&] {
    physical_ = acquire_context();
    if (!physical_ || !init()) {
      physical_.reset();
      throw FreejError("Could not initialize the JavaScript interpreter");
    }
    if (owner_) global_environment = owner_;
  });
  act("javascript parser initialized");
}

JsParser::~JsParser() {
  with_owner([&] {
    reset();
    release_bindings();
    global_object.reset();
    delete global_runtime;
    if (global_environment == owner_) global_environment = nullptr;
    physical_.reset();
  });
}

uint32_t JsParser::next_random() {
  random_state_ = random_state_ * 1073741789u + 32749u;
  return random_state_;
}

Controller *JsParser::shared_controller(const char *category) {
  auto existing = shared_controllers_.find(category);
  if (existing != shared_controllers_.end())
    return existing->second.get();
  auto controller = std::unique_ptr<Controller>(Factory<Controller>::new_instance(category));
  bool initialized = false;
  if (controller && owner_)
    script_thread::on_host([&] { initialized = controller->init(owner_); });
  if (!initialized)
    return nullptr;
  controller->javascript = true;
  return shared_controllers_.emplace(category, std::move(controller)).first->second.get();
}

void JsParser::forget_controller(Controller *controller) {
  auto entry = std::find_if(shared_controllers_.begin(), shared_controllers_.end(),
      [controller](const auto &item) { return item.second.get() == controller; });
  if (entry != shared_controllers_.end()) {
    entry->second.release();
    shared_controllers_.erase(entry);
  }
}

ViewPort *JsParser::shared_screen(const char *type) {
  if (!script_thread::is_owner())
    return script_thread::from_owner([&] { return shared_screen(type); });
  auto existing = shared_screens_.find(type);
  if (existing != shared_screens_.end())
    return existing->second.get();
  std::unique_ptr<ViewPort> screen(Factory<ViewPort>::new_instance("Screen", type));
  if (!screen)
    return nullptr;
  return shared_screens_.emplace(type, std::move(screen)).first->second.get();
}

void JsParser::forget_screen(ViewPort *screen) {
  auto entry = std::find_if(shared_screens_.begin(), shared_screens_.end(),
      [screen](const auto &item) { return item.second.get() == screen; });
  if (entry != shared_screens_.end()) {
    entry->second.release();
    shared_screens_.erase(entry);
  }
}

void JsParser::release_bindings() {
  script_thread::on_host([&] { shared_controllers_.clear(); });
  for (auto &entry : shared_screens_) {
    if (entry.second->list)
      entry.second.release(); // The registering Context owns the screen's remaining lifetime.
  }
  script_thread::on_host([&] { shared_screens_.clear(); });
}

bool JsParser::own_layer(JSContext *cx, JS::HandleObject object, Layer *layer) {
  auto *execution = js_execution(cx);
  try {
    std::shared_ptr<Layer> owned(layer, [this](Layer *released) {
      script_layers_.erase(released);
      if (released->screen)
        released->screen->rem_layer(released);
      else
        released->stop();
      delete released;
    });
    script_layers_.emplace(layer, owned);
    if (execution->bind_layer(owned, object))
      return true;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  }
  js_set_private(object, nullptr);
  return false;
}

JSObject *JsParser::layer_object(JSContext *cx, Layer *layer, JSObject *parent) {
  auto *execution = js_execution(cx);
  auto binding = execution->layers_.find(layer);
  if (binding != execution->layers_.end())
    return binding->second.wrapper;

  JS::RootedObject wrapper(cx, js_new_wrapper(cx, layer->jsclass));
  if (!wrapper || !js_set_private(wrapper, layer))
    return nullptr;

  auto existing = script_layers_.find(layer);
  if (existing != script_layers_.end()) {
    try {
      auto owned = existing->second.lock();
      if (owned && !execution->bind_layer(owned, wrapper))
        return nullptr;
    } catch (const std::bad_alloc &) {
      JS_ReportOutOfMemory(cx);
      return nullptr;
    }
  }
  return wrapper;
}

bool js_own_layer(JSContext *cx, JS::HandleObject object, Layer *layer) {
  JsParser *parser = js_get_parser(cx);
  if (parser)
    return parser->own_layer(cx, object, layer);
  js_set_private(object, nullptr);
  delete layer;
  return false;
}

JSObject *js_layer_object(JSContext *cx, Layer *layer, JSObject *parent) {
  JsParser *parser = js_get_parser(cx);
  return parser ? parser->layer_object(cx, layer, parent) : nullptr;
}

bool JsParser::own_encoder(JSContext *cx, JSObject *object, VideoEncoder *encoder) {
  auto *execution = js_execution(cx);
  try {
    return execution->bind_encoder(encoder, object);
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
}

bool js_own_encoder(JSContext *cx, JSObject *object, VideoEncoder *encoder) {
  JsParser *parser = js_get_parser(cx);
  return parser && parser->own_encoder(cx, object, encoder);
}

bool JsParser::own_audio_collector(JSContext *cx, const std::shared_ptr<AudioCollector> &collector) {
  auto *execution = js_execution(cx);
  try {
    execution->audio_collectors_.push_back(collector);
    // Each collector owns an input, while the PipeWire graph serves all shows.
    collector->share_device();
    return true;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
}

std::shared_ptr<AudioCollector> JsParser::audio_collector(JSContext *cx,
                                                        AudioCollector *collector) const {
  auto *execution = js_execution(cx);
  const auto &collectors = execution->audio_collectors_;
  auto found = std::find_if(collectors.begin(), collectors.end(),
      [collector](const auto &current) { return current.get() == collector; });
  return found == collectors.end() ? nullptr : *found;
}

void JsParser::gc() {
  if (!script_thread::is_owner())
    return script_thread::on_owner([&] { gc(); });
  if (physical_)
    JS_MaybeGC(physical_.get());
}

std::size_t JsParser::runtime_count() const {
  if (!script_thread::is_owner())
    return script_thread::from_owner([&] { return runtime_count(); });
  return executions_;
}

bool JsParser::init() {
  notice("Initializing %s", JS_GetImplementationVersion());

  // Keep the native compatibility realm stable across engine resets.
  global_runtime = new JsExecutionContext(this);
  if (!global_runtime->obj) {
    delete global_runtime;
    global_runtime = NULL;
    return false;
  }

  /* Create a new runtime environment. */
  js_runtime = JS_GetRuntime(physical_.get()); // XXX - for retrocompatibilty

  /* Create a new context. */
  global_context = global_runtime->cx; // XXX - for retrocompatibilty

  global_object.init(global_context, global_runtime->obj);
  return true;
}

int JsParser::include(JSContext *cx, const char* jscript) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  const char *debian_path = "share/doc/freej/scripts/javascript/lib"; // WTF!!!
  int res = 0;
  char temp[512];
  FILE *fd;

  snprintf(temp,512,"%s",jscript);
  fd = fopen(temp,"r");
  if(!fd) {
    snprintf(temp,511,"%s/%s/%s",PREFIX,debian_path,jscript);
    fd = fopen(temp,"r");
    if(!fd) {
      error("included file %s not found", jscript);
      error("locations checked: current and %s/%s",
            PREFIX,debian_path);
      error("javascript include('%s') failed", jscript);

      return res;
    } else
      func("included file %s",temp);
  }

  fclose(fd);

  JSObject *gobj = JS::CurrentGlobalOrNull(cx);
  if(!gobj) {
    error("JSParser missing global object in context %p",cx);
    return false;
  }

  res = this->open(cx, gobj, temp);

  if (!res) {
    // all errors already reported,
    // js->open talks a lot
    error("JS include('%s') failed", jscript);
    return res;
  }

  func("JS: included %s", jscript);
  return res;
}

/* Return 1 on successful evaluation, or 0 on error. */
int JsParser::open(const char* script_file) {
  ShowId id;
  return open(script_file, id);
}

ShowId JsParser::open_show(const char *script_file) {
  ShowId id;
  open(script_file, id);
  return id;
}

int JsParser::open(const char *script_file, ShowId &id) {
  if (!script_thread::is_owner())
    return script_thread::from_owner([&] { return open(script_file, id); });
  id = 0;
  if (!script_file)
    return 0;
  const ShowId new_id = next_show_id.fetch_add(1, std::memory_order_relaxed);
  if (new_id > max_show_id) {
    error("No more JavaScript show identifiers are available");
    return 0;
  }
  int ret;
  {
    EvaluationScope evaluation(*this);
    auto new_script = std::make_unique<JsExecutionContext>(this);
    if (!new_script->obj)
      return 0;
    {
      JsRealmScope realm(*new_script);
      new_script->show_id_ = new_id;
      new_script->set_name(script_file);
      runtimes.append(new_script.get());
      ret = open(new_script->cx, new_script->obj, script_file);
    }
    if (ret) {
      id = new_id;
      new_script.release();
    }
  }
  settle_script_changes();
  checkpoint();
  return ret;
}

ShowId JsParser::show_id(JSContext *cx) const {
  auto *execution = js_execution(cx);
  return execution && execution->parser == this ? execution->show_id_ : 0;
}

bool JsParser::unload_show(ShowId id) {
  if (!script_thread::is_owner())
    return script_thread::from_owner([&] { return unload_show(id); });
  if (!id)
    return false;
  for (auto *show = runtimes.begin(); show; show = static_cast<JsExecutionContext *>(show->next)) {
    if (show->show_id_ != id)
      continue;
    if (show->retiring_)
      return false;
    show->retiring_ = true;
    show_retirement_pending_ = true;
    settle_script_changes();
    return true;
  }
  return false;
}

void JsParser::settle_script_changes() {
  if (owner_)
    owner_->settle_script_changes();
  else if (evaluation_depth_ == 0)
    retire_shows();
}

void JsParser::retire_shows() {
  if (!show_retirement_pending_)
    return;
  show_retirement_pending_ = false;
  for (auto *show = runtimes.begin(); show;) {
    auto *next = static_cast<JsExecutionContext *>(show->next);
    if (show->retiring_) {
      if (show->active_entries_)
        show_retirement_pending_ = true;
      else
        delete show;
    }
    show = next;
  }
}

int JsParser::open(JSContext *cx, JSObject *obj, const char* script_file) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS::Value res;
  bool eval_res = true;
  FILE *fd;
  char *buf = NULL;
  int len;

  fd = fopen(script_file,"r");
  if(!fd) {
    //error("%s: %s : %s",__func__,script_file,strerror(errno));
    JS_ReportErrorUTF8(cx, "in function '%s': '%s'", script_file, strerror(errno)
    );
    return 0;
  }
  buf = readFile(fd, &len);
  fclose(fd);
  if (!buf) {
    JS_ReportErrorUTF8(cx, "in function '%s': '%s'", script_file, "No buffer for file .... out of memory?"
    );
    return 0;
  }
  JS::RootedObject global(cx, obj);
  const int result = evaluate(cx, global, script_file, buf, len);
  free(buf);
  return result;
}

// compile a script and root it to an object
int JsParser::use(JSContext *cx, JSObject *, const char *script_file) {
  FILE *file = fopen(script_file, "r");
  if (!file) {
    JS_ReportErrorUTF8(cx, "in function '%s': '%s'", script_file, strerror(errno));
    return 0;
  }
  fclose(file);
  // The legacy implementation never initialized its script object.
  JS_ReportErrorUTF8(cx, "use cannot create a script object for %s", script_file);
  return 0;
}

int JsParser::parse(const char *command) {
  if (!script_thread::is_owner())
    return script_thread::from_owner([&] { return parse(command); });
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  int eval_res;

  if(!command) { /* true paranoia */
    warning("NULL command passed to javascript parser");
    return 0;
  }

  func("JS parse: %s", command);

  {
    EvaluationScope evaluation(*this);
    if (!console_) {
      auto session = std::make_unique<JsExecutionContext>(this);
      if (!session->obj)
        return 0;
      console_ = std::move(session);
    }
    JsRealmScope realm(*console_);
    const auto initial_bindings = console_->binding_generation_;
    eval_res = evaluate(console_->cx, console_->obj, "parsed command", command, strlen(command));
    if (!eval_res) {
      JS_ClearPendingException(console_->cx);
      console_->release_bindings_after(initial_bindings);
    }
  }
  settle_script_changes();
  checkpoint();

  func("JS parse result: %i", eval_res);
  return eval_res;
}

void JsParser::stop() {
  std::lock_guard<std::mutex> lock(interrupt_mutex_);
  if (interrupt_target_)
    interrupt_target_->stop_requested_ = true;
  else
    stop_next_ = true;
  JS_RequestInterruptCallback(physical_.get());
}

bool JsParser::branch_callback(JSContext *cx, JSScript *) {
  auto *execution = js_execution(cx);
  return !execution || !execution->stop_requested_.exchange(false);
}

char* JsParser::readFile(FILE *file, int *len){
  char *buf;
  int ch;

  fseek(file,0,SEEK_END);
  *len = ftell(file);
  rewind(file);
  ch=fgetc(file);
  /* ignore first line starting with # */
  if(ch=='#') {
    *len-=1;
    while((ch=fgetc(file))!=EOF) {
      *len-=1;
      if(ch=='\n')
        break;
    }
  } else {
    ungetc(ch,file);
  }

  buf = (char*)calloc(*len,sizeof(char));
  if (!buf)
    return NULL;
  fread(buf,*len,sizeof(char),file);

  return buf;
}

int JsParser::reset() {
  if (!script_thread::is_owner())
    return script_thread::from_owner([&] { return reset(); });
  int i = console_ ? 1 : 0;
#ifdef WITH_AUDIO
  if (global_runtime) global_runtime->release_beat_listeners_after(0);
#endif
  console_.reset();

  JsExecutionContext *ecx = runtimes.begin();
  while (ecx) {
    delete ecx;
    ecx = runtimes.begin();
    i++;
  }
  reset_pending_ = false;
  show_retirement_pending_ = false;
  return i;
}

size_t JsParser::physical_context_count() { return physical_contexts.load(); }

void JsParser::checkpoint() {
  if (!script_thread::is_owner())
    return script_thread::on_owner([&] { checkpoint(); });
  JSContext *cx = physical_.get();
  if (JS::GetCurrentRealmOrNull(cx))
    return;
  constexpr unsigned jobs_per_turn = 2;
  for (unsigned i = 0; i < jobs_per_turn; ++i) {
    JS::Rooted<mozilla::Maybe<JS::MicroTask>> job(cx, JS::DequeueNextRegularMicroTask(cx));
    if (job.isNothing()) break;
    if (!job->isJS()) continue;
    JS::RootedObject global(cx, job->asJS().executionGlobal());
    if (!global) continue;
    auto *execution = static_cast<JsExecutionContext *>(JS::GetRealmPrivate(JS::GetObjectRealmOrNull(global)));
    if (!execution || execution->retiring_) continue;
    {
      JsRealmScope realm(*execution);
      if (!JS::RunJSMicroTask(cx, job))
        js_report_exception(cx);
    }
    execution->parser->settle_script_changes();
  }
}

int JsParser::evaluate(JSContext *cx, JS::HandleObject, const char *name,
                       const char *buf, unsigned int len) {
  JS::CompileOptions options(cx);
  options.setFileAndLine(name, 1);
  JS::SourceText<mozilla::Utf8Unit> text;
  JS::RootedValue result(cx);
  if (text.init(cx, buf, len, JS::SourceOwnership::Borrowed) &&
      JS::Evaluate(cx, options, text, &result))
    return 1;
  js_report_exception(cx);
  return 0;
}

void js_debug_property(JSContext *cx, JS::Value value) {
  js_debug_argument(cx, value);
}

void js_debug_argument(JSContext *cx, JS::Value value) {
  if ((value).isInt32()) {
    func("JavaScript integer: %d", (value).toInt32());
  } else if ((value).isDouble()) {
    func("JavaScript number: %g", value.toDouble());
  } else if ((value).isBoolean()) {
    func("JavaScript boolean: %s", (value).toBoolean() ? "true" : "false");
  } else if ((value).isString()) {
    std::string text;
    if (js_get_string(cx, value, text))
      func("JavaScript string: %s", text.c_str());
  } else if ((value).isNull()) {
    func("JavaScript null");
  } else if ((value).isUndefined()) {
    func("JavaScript undefined");
  } else {
    func("JavaScript object");
  }
}
