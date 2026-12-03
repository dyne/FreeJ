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

#include <impl_layers.h>
#include <linklist.h>

Context *global_environment;

JsExecutionContext::JsExecutionContext(JsParser *jsParser)
  : parser(jsParser), cx(NULL), rt(NULL), obj(NULL)
{
  /* Create a new runtime environment. */
  rt = JS_NewRuntime(8L * 1024L * 1024L);
  if (!rt) {
    error("JsParser :: error creating runtime");
    return; /* XXX should return int or ptr! */
  }
  JS_SetRuntimePrivate(rt, this);

  /* Create a new context. */
  cx = JS_NewContext(rt, STACK_CHUNK_SIZE);
  /* if global_context does not have a value, end the program here */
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
    // A startup script can fail after starting a server. Retire its native
    // receivers while their JS context is still valid.
    while (!osc_receivers_.empty()) {
      auto *receiver = osc_receivers_.back();
      receiver->unbind_receiver();
      receiver->env->rem_controller(receiver);
    }
    while (!controller_listeners_.empty())
      delete controller_listeners_.back();
    if (obj) {
      JsRequestScope request(cx);
      if (request)
        JS_ClearScope(cx, obj);
    }
    JS_DestroyContext(cx);
  }
  if (rt)
    JS_DestroyRuntime(rt);
}

void JsExecutionContext::gc()
{
  JsRequestScope request(cx);
  if (request)
    JS_MaybeGC(cx);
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

JsParser::JsParser(Context *env) : owner_(env) {
  if (!init())
    throw FreejError("Could not initialize the JavaScript interpreter");
  if (owner_)
    global_environment = owner_;
  act("javascript parser initialized");
}

JsParser::~JsParser() {
  release_bindings();
  reset();
  delete global_runtime;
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

void JsParser::gc() {
  JsExecutionContext *ecx = runtimes.begin();
  while (ecx) {
    ecx->gc();
    ecx = (JsExecutionContext *)ecx->next;
  }
}

bool JsParser::init() {
  notice("Initializing %s", JS_GetImplementationVersion());

  // create a global execution context (used to evaluate commands on the fly
  // and for other internal operations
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

/* return lines read, or 0 on error */
int JsParser::open(const char* script_file) {
  auto new_script = std::make_unique<JsExecutionContext>(this);
  if (!new_script->obj)
    return 0;
  int ret;
  {
    JsRequestScope request(new_script->cx);
    if (!request)
      return 0;
    ret = open(new_script->cx, new_script->obj, script_file);
  }
  if (ret) {
    new_script->set_name(script_file);
    runtimes.append(new_script.release());
  }
  return ret;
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

  auto new_script = std::make_unique<JsExecutionContext>(this);
  if (!new_script->obj)
    return 0;
  {
    JsRequestScope request(new_script->cx);
    if (!request)
      return 0;
    eval_res = evaluate(new_script->cx, new_script->obj, "parsed command", command, strlen(command));
  }
  if (eval_res)
    runtimes.append(new_script.release());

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
  JSContext *cx = NULL;
  int i = 0;

  JsExecutionContext *ecx = runtimes.begin();
  while (ecx) {
    delete ecx;
    ecx = runtimes.begin();
    i++;
  }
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
