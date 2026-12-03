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

#ifndef PREFIX
#define PREFIX "/usr"
#endif

#include <string.h>
#include <algorithm>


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

Context *global_environment;

namespace {
// The bundled SpiderMonkey requires its first runtime and context to be
// created serially. Each runtime subsequently has an independent lifetime.
std::mutex runtime_creation_mutex;
std::atomic<ShowId> next_show_id{1};
}

JsExecutionContext::JsExecutionContext(JsParser *jsParser)
  : parser(jsParser), cx(NULL), rt(NULL), obj(NULL)
{
  {
    std::lock_guard<std::mutex> lock(runtime_creation_mutex);
    rt = JS_NewRuntime(8L * 1024L * 1024L);
    if (rt)
      cx = JS_NewContext(rt, STACK_CHUNK_SIZE);
  }
  if (!rt) {
    error("JsParser :: error creating runtime");
    return;
  }
  JS_SetRuntimePrivate(rt, this);

  if (cx == NULL) {
    error("JsParser :: error creating context");
    return;
  }

  JS_BeginRequest(cx);
  // Store a reference to ourselves in the context ...
  JS_SetContextPrivate(cx, parser);

  /* Set a more strict error checking */
  JS_SetOptions(cx, JSOPTION_VAROBJFIX); // | JSOPTION_STRICT);

  /* Set the branch callback */
#if defined JSOPTION_NATIVE_BRANCH_CALLBACK
  JS_SetBranchCallback(cx, js_static_branch_callback);
#else
  JS_SetOperationCallback(cx, js_static_branch_callback);
#endif

  /* Set the error reporter */
  JS_SetErrorReporter(cx, js_error_reporter);

  /* Create the global object here */
  //  JS_SetGlobalObject(global_context, global_object);
  //  this is done in init_class / JS_InitStandardClasses.
  obj = JS_NewObject(cx, &global_class, NULL, NULL);
  if (obj && !init_class())
    obj = NULL;
  if (obj) {
    try {
      std::lock_guard<std::mutex> lock(parser->contexts_mutex_);
      parser->contexts_.push_back(cx);
#if !defined JSOPTION_NATIVE_BRANCH_CALLBACK
      if (parser->stop_requested_)
        JS_TriggerOperationCallback(cx);
#endif
    } catch (const std::bad_alloc &) {
      JS_ReportOutOfMemory(cx);
      obj = nullptr;
    }
  }
  JS_EndRequest(cx);
  // deassociate this context from the creating thread
  // so that it can be used in other threads
  // https://developer.mozilla.org/en/SpiderMonkey/JSAPI_Reference/JS_NewContext
  JS_ClearContextThread(cx);
}

JsExecutionContext::~JsExecutionContext()
{
  if (cx) {
    {
      std::lock_guard<std::mutex> lock(parser->contexts_mutex_);
      auto &contexts = parser->contexts_;
      contexts.erase(std::remove(contexts.begin(), contexts.end(), cx), contexts.end());
    }
    release_bindings_after(0);
    while (!encoders_.empty()) {
      auto *encoder = encoders_.begin()->first;
      if (encoder->list)
        encoder->screen->remove_encoder(encoder);
      else
        delete encoder;
    }
    if (!layers_.empty()) {
      JsRequestScope request(cx);
      if (request) {
        for (auto &entry : layers_)
          JS_RemoveRoot(cx, &entry.second.wrapper);
      }
      layers_.clear();
    }
    audio_collectors_.clear();
    // Destroying the runtime's last context collects its now-unrooted global.
    if (!JS_GetContextThread(cx))
      JS_SetContextThread(cx);
    JS_DestroyContext(cx);
  }
  if (rt)
    JS_DestroyRuntime(rt);
}

void JsExecutionContext::release_bindings_after(std::uint64_t generation)
{
  // Stop receivers before the callbacks they own, while the context is valid.
  while (!osc_receivers_.empty() && osc_receivers_.back().generation > generation) {
    auto *receiver = osc_receivers_.back().object;
    receiver->unbind_receiver();
    receiver->env->rem_controller(receiver);
  }
  while (!controller_listeners_.empty() && controller_listeners_.back().generation > generation)
    delete controller_listeners_.back().object;
}

void JsExecutionContext::gc()
{
  JsRequestScope request(cx);
  if (request)
    JS_MaybeGC(cx);
}

bool JsExecutionContext::bind_layer(const std::shared_ptr<Layer> &layer, JSObject *wrapper)
{
  auto binding = layers_.emplace(layer.get(), LayerBinding{layer, wrapper}).first;
  if (JS_AddNamedRoot(cx, &binding->second.wrapper, "FreeJ layer wrapper"))
    return true;
  layers_.erase(binding);
  return false;
}

bool JsExecutionContext::bind_encoder(VideoEncoder *encoder, JSObject *wrapper)
{
  auto binding = encoders_.emplace(encoder, wrapper).first;
  if (JS_AddNamedRoot(cx, &binding->second, "FreeJ video encoder wrapper")) {
    encoder->script_owner_ = this;
    return true;
  }
  encoders_.erase(binding);
  return false;
}

void JsExecutionContext::forget_encoder(VideoEncoder *encoder)
{
  auto binding = encoders_.find(encoder);
  JsRequestScope request(cx);
  if (request) {
    JS_SetPrivate(cx, binding->second, nullptr);
    JS_RemoveRoot(cx, &binding->second);
  }
  encoders_.erase(binding);
}

bool JsExecutionContext::init_class() {

  /* Initialize the built-in JS objects and the global object
   * As a side effect, JS_InitStandardClasses establishes obj as
   * the global object for cx, if one is not already established. */
  if (!JS_InitStandardClasses(cx, obj))
    return false;

  /* Declare shell functions */
  if (!JS_DefineFunctions(cx, obj, global_functions)) {
    error("JsParser :: error defining global functions");
    return false;
  }

  ///////////////////////////////////////////////////////////
  // Initialize classes

  JSObject *object_proto; // reminder for inher.
  JSObject *layer_object; // used in REGISTER_CLASS macro
  // Screen (in C++ ViewPort) has only one class type
  // all implementations are masked behind the factory
  REGISTER_CLASS("Screen",
    screen_class,
    screen_constructor,
    screen_properties,
    screen_methods,
    NULL);

  REGISTER_CLASS("Parameter",
    parameter_class,
    parameter_constructor,
    parameter_properties,
    parameter_methods,
    NULL);

  REGISTER_CLASS("Layer",
    layer_class,
    layer_constructor,
    layer_properties,
    layer_methods,
    NULL);
  object_proto = layer_object; // following registrations inherit from parent class Layer

  REGISTER_CLASS("GeometryLayer",
    geometry_layer_class,
    geometry_layer_constructor,
    NULL,
    geometry_layer_methods,
    object_proto);

  REGISTER_CLASS("GeneratorLayer",
    generator_layer_class,
    generator_layer_constructor,
    NULL,
    generator_layer_methods,
    object_proto);

  REGISTER_CLASS("ImageLayer",
    image_layer_class,
    image_layer_constructor,
    NULL,
    image_layer_methods,
    object_proto);

#ifdef WITH_FLASH
  REGISTER_CLASS("FlashLayer",
    flash_layer_class,
    flash_layer_constructor,
    NULL,
    flash_layer_methods,
    object_proto);
#endif

#ifdef WITH_AUDIO
  REGISTER_CLASS("AudioJack",
    js_audio_jack_class,
    js_audio_jack_constructor,
    NULL, // properties
    js_audio_jack_methods,
    object_proto);
#endif

  REGISTER_CLASS("CamLayer",
    cam_layer_class,
    cam_layer_constructor,
    cam_layer_properties,
    cam_layer_methods,
    object_proto);

#if defined WITH_FFMPEG
  REGISTER_CLASS("MovieLayer",
    video_layer_class,
    video_layer_constructor,
    NULL, // properties
    video_layer_methods,
    object_proto);
#endif

#if defined WITH_TEXTLAYER
  REGISTER_CLASS("TextLayer",
    txt_layer_class,
    txt_layer_constructor,
    NULL, // properties
    txt_layer_methods,
    object_proto);
#endif

#ifdef WITH_XGRAB
  REGISTER_CLASS("XGrabLayer",
    js_xgrab_class,
    js_xgrab_constructor,
    NULL, // properties
    js_xgrab_methods,
    object_proto);
#endif

#ifdef WITH_CAIRO
  REGISTER_CLASS("VectorLayer",
    vector_layer_class,
    vector_layer_constructor,
    vector_layer_properties,
    vector_layer_methods,
    object_proto);
#endif

  REGISTER_CLASS("Filter",
    filter_class,
    filter_constructor,
    filter_properties,
    filter_methods,
    NULL);

// controller classes
  REGISTER_CLASS("Controller",
    js_ctrl_class,
    NULL,
    NULL, // properties
    js_ctrl_methods,
    NULL);
  object_proto = layer_object;

  REGISTER_CLASS("KeyboardController",
    js_kbd_ctrl_class,
    js_kbd_ctrl_constructor,
    NULL, // properties
    js_kbd_ctrl_methods,
    object_proto);

  REGISTER_CLASS("MouseController",
    js_mouse_ctrl_class,
    js_mouse_ctrl_constructor,
    NULL, // properties
    js_mouse_ctrl_methods,
    object_proto);

  REGISTER_CLASS("JoystickController",
    js_joy_ctrl_class,
    js_joy_ctrl_constructor,
    NULL, // properties
    js_joy_ctrl_methods,
    object_proto);

  REGISTER_CLASS("TriggerController",
    js_trigger_ctrl_class,
    js_trigger_ctrl_constructor,
    NULL, // properties
    js_trigger_ctrl_methods,
    object_proto);

  REGISTER_CLASS("ViMoController",
    js_vimo_ctrl_class,
    js_vimo_ctrl_constructor,
    NULL, // properties
    js_vimo_ctrl_methods,
    object_proto);

#ifdef WITH_MIDI
  REGISTER_CLASS("MidiController",
    js_midi_ctrl_class,
    js_midi_ctrl_constructor,
    NULL, // properties
    js_midi_ctrl_methods,
    object_proto);
#endif

  REGISTER_CLASS("OscController",
    js_osc_ctrl_class,
    js_osc_ctrl_constructor,
    NULL, // properties
    js_osc_ctrl_methods,
    object_proto);

#ifdef WITH_CWIID
  REGISTER_CLASS("WiiController",
    js_wii_ctrl_class,
    js_wii_ctrl_constructor,
    NULL, // properties
    js_wii_ctrl_methods,
    object_proto);
#endif

#ifdef WITH_OGGTHEORA
// encoder class
  REGISTER_CLASS("VideoEncoder",
    js_vid_enc_class,
    js_vid_enc_constructor,
    NULL, // properties
    js_vid_enc_methods,
    NULL);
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

JsParser::JsParser(Context *env) : owner_(env) {
  if (!init())
    throw FreejError("Could not initialize the JavaScript interpreter");
  if (owner_)
    global_environment = owner_;
  act("javascript parser initialized");
}

JsParser::~JsParser() {
  reset();
  delete global_runtime;
  release_bindings();
  if (global_environment == owner_)
    global_environment = nullptr;
  func("JsParser::close()");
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
  if (!controller || !owner_ || !controller->init(owner_))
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
  shared_controllers_.clear();
  for (auto &entry : shared_screens_) {
    if (entry.second->list)
      entry.second.release(); // The registering Context owns the screen's remaining lifetime.
  }
  shared_screens_.clear();
}

bool JsParser::own_layer(JSContext *cx, JSObject *object, Layer *layer) {
  auto *execution = static_cast<JsExecutionContext *>(JS_GetRuntimePrivate(JS_GetRuntime(cx)));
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
  JS_SetPrivate(cx, object, nullptr);
  return false;
}

JSObject *JsParser::layer_object(JSContext *cx, Layer *layer, JSObject *parent) {
  auto *execution = static_cast<JsExecutionContext *>(JS_GetRuntimePrivate(JS_GetRuntime(cx)));
  auto binding = execution->layers_.find(layer);
  if (binding != execution->layers_.end())
    return binding->second.wrapper;

  JSObject *wrapper = JS_NewObject(cx, layer->jsclass, nullptr, parent);
  if (!wrapper || !JS_SetPrivate(cx, wrapper, layer))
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

JSBool js_own_layer(JSContext *cx, JSObject *object, Layer *layer) {
  JsParser *parser = js_get_parser(cx);
  if (parser)
    return parser->own_layer(cx, object, layer);
  JS_SetPrivate(cx, object, nullptr);
  delete layer;
  return JS_FALSE;
}

JSObject *js_layer_object(JSContext *cx, Layer *layer, JSObject *parent) {
  JsParser *parser = js_get_parser(cx);
  return parser ? parser->layer_object(cx, layer, parent) : nullptr;
}

bool JsParser::own_encoder(JSContext *cx, JSObject *object, VideoEncoder *encoder) {
  auto *execution = static_cast<JsExecutionContext *>(JS_GetRuntimePrivate(JS_GetRuntime(cx)));
  try {
    return execution->bind_encoder(encoder, object);
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
}

JSBool js_own_encoder(JSContext *cx, JSObject *object, VideoEncoder *encoder) {
  JsParser *parser = js_get_parser(cx);
  return parser && parser->own_encoder(cx, object, encoder);
}

bool JsParser::own_audio_collector(JSContext *cx, const std::shared_ptr<AudioCollector> &collector) {
  auto *execution = static_cast<JsExecutionContext *>(JS_GetRuntimePrivate(JS_GetRuntime(cx)));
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
  auto *execution = static_cast<JsExecutionContext *>(JS_GetRuntimePrivate(JS_GetRuntime(cx)));
  const auto &collectors = execution->audio_collectors_;
  auto found = std::find_if(collectors.begin(), collectors.end(),
      [collector](const auto &current) { return current.get() == collector; });
  return found == collectors.end() ? nullptr : *found;
}

void JsParser::gc() {
  if (console_)
    console_->gc();
  JsExecutionContext *ecx = runtimes.begin();
  while (ecx) {
    if (!ecx->retiring_)
      ecx->gc();
    ecx = (JsExecutionContext *)ecx->next;
  }
}

std::size_t JsParser::runtime_count() const {
  std::lock_guard<std::mutex> lock(contexts_mutex_);
  return contexts_.size();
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
  js_runtime = global_runtime->rt; // XXX - for retrocompatibilty

  /* Create a new context. */
  global_context = global_runtime->cx; // XXX - for retrocompatibilty

  global_object = global_runtime->obj;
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

  JsRequestScope request(cx);
  if (!request)
    return 0;
  JSObject *gobj = JS_GetGlobalObject(cx);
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
      JsRequestScope request(new_script->cx);
      if (!request)
        return 0;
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
  return ret;
}

ShowId JsParser::show_id(JSContext *cx) const {
  auto *execution = static_cast<JsExecutionContext *>(JS_GetRuntimePrivate(JS_GetRuntime(cx)));
  return execution && execution->parser == this ? execution->show_id_ : 0;
}

bool JsParser::unload_show(ShowId id) {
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
      if (JS_IsRunning(show->cx))
        show_retirement_pending_ = true;
      else
        delete show;
    }
    show = next;
  }
}

int JsParser::open(JSContext *cx, JSObject *obj, const char* script_file) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  jsval res;
  JSBool eval_res = JS_TRUE;
  FILE *fd;
  char *buf = NULL;
  int len;

  fd = fopen(script_file,"r");
  if(!fd) {
    //error("%s: %s : %s",__func__,script_file,strerror(errno));
    JS_ReportErrorNumber(
      cx, JSFreej_GetErrorMessage, NULL,
      JSSMSG_FJ_WICKED, script_file, strerror(errno)
    );
    return 0;
  }
  buf = readFile(fd, &len);
  fclose(fd);
  if (!buf) {
    JS_ReportErrorNumber(
      cx, JSFreej_GetErrorMessage, NULL,
      JSSMSG_FJ_WICKED, script_file, "No buffer for file .... out of memory?"
    );
    return 0;
  }
  const int result = evaluate(cx, obj, script_file, buf, len);
  free(buf);
  return result;
}

void js_usescript_gc(JSContext *cx, JSObject *obj);
JSClass UseScriptClass = {
  "UseScript", JSCLASS_HAS_PRIVATE,
  JS_PropertyStub,  JS_PropertyStub, JS_PropertyStub, JS_PropertyStub,
  JS_EnumerateStub, JS_ResolveStub, JS_ConvertStub,  js_usescript_gc
};

// compile a script and root it to an object
int JsParser::use(JSContext *cx, JSObject *, const char *script_file) {
  JsRequestScope request(cx);
  if (!request)
    return 0;
  FILE *file = fopen(script_file, "r");
  if (!file) {
    JS_ReportErrorNumber(cx, JSFreej_GetErrorMessage, nullptr,
                         JSSMSG_FJ_WICKED, script_file, strerror(errno));
    return 0;
  }
  fclose(file);
  // The legacy implementation never initialized its script object.
  JS_ReportError(cx, "use cannot create a script object for %s", script_file);
  return 0;
}

JS(ExecScript) {
  void *p = JS_GetInstancePrivate(cx, obj, &UseScriptClass, NULL);
  JSScript *script;
  *rval = JSVAL_FALSE;

  if(!p)
    return JS_TRUE;

  script = (JSScript*)p;
  notice("%s : obj:%p  sc:%p", __PRETTY_FUNCTION__, obj, script);
  if (JS_ExecuteScriptPart(cx, obj, script, JSEXEC_MAIN, rval))
    *rval = JSVAL_TRUE;

  //JS_SetPrivate(cx, obj, NULL);
  return JS_TRUE;
}

void js_usescript_gc(JSContext *cx, JSObject *obj) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JSScript *script;
  void *p = JS_GetInstancePrivate(cx, obj, &UseScriptClass, NULL);
  if(!p)
    return;

  script = (JSScript*)p;
  notice("destroy script %p of %p", script, obj);
  JS_SetPrivate(cx, obj, NULL);
  JS_ClearScope(cx, obj);
  JS_DestroyScript(cx, script);
}

int JsParser::parse(const char *command) {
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
    JsRequestScope request(console_->cx);
    if (!request)
      return 0;
    const auto initial_bindings = console_->binding_generation_;
    eval_res = evaluate(console_->cx, console_->obj, "parsed command", command, strlen(command));
    if (!eval_res) {
      JS_ClearPendingException(console_->cx);
      console_->release_bindings_after(initial_bindings);
    }
  }
  settle_script_changes();

  func("JS parse result: %i", eval_res);
  return eval_res;
}

void JsParser::stop() {
  std::lock_guard<std::mutex> lock(contexts_mutex_);
  stop_requested_ = true;
#if !defined JSOPTION_NATIVE_BRANCH_CALLBACK
  for (auto *cx : contexts_)
    JS_TriggerOperationCallback(cx);
#endif
}

JSBool JsParser::branch_callback(JSContext *, JSScript *) {
  return !stop_requested_.exchange(false);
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
  int i = console_ ? 1 : 0;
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

int JsParser::evaluate(JSContext *cx, JSObject *obj,
		     const char *name, const char *buf, unsigned int len) {
  jsval res;
  JSBool eval_res = JS_TRUE;

  func("JS evaluating script on object %p", __PRETTY_FUNCTION__, obj);
  eval_res = JS_EvaluateScript(cx, obj, buf, len, name, 1, &res);
  // if anything more was wrong, our ErrorReporter was called!
  func("evaluation result: %i", eval_res);
  return(eval_res);
  // TODO: error message in script evaluation, with line number report
}

void js_debug_property(JSContext *cx, jsval value) {
  js_debug_argument(cx, value);
}

void js_debug_argument(JSContext *cx, jsval value) {
  if (JSVAL_IS_INT(value)) {
    func("JavaScript integer: %d", JSVAL_TO_INT(value));
  } else if (JSVAL_IS_DOUBLE(value)) {
    func("JavaScript number: %g", *JSVAL_TO_DOUBLE(value));
  } else if (JSVAL_IS_BOOLEAN(value)) {
    func("JavaScript boolean: %s", JSVAL_TO_BOOLEAN(value) ? "true" : "false");
  } else if (JSVAL_IS_STRING(value)) {
    std::string text;
    if (js_get_string(cx, value, text))
      func("JavaScript string: %s", text.c_str());
  } else if (JSVAL_IS_NULL(value)) {
    func("JavaScript null");
  } else if (JSVAL_IS_VOID(value)) {
    func("JavaScript undefined");
  } else {
    func("JavaScript object");
  }
}
