/*  FreeJ
 *  (c) Copyright 2006 Denis Roio aka jaromil <jaromil@dyne.org>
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

 * Virtual controller class to be inherited by other controllers

 */

#include <controller.h>
#include <linklist.h>
#include <jsparser.h>
#include <jsparser_data.h>
#include <callbacks_js.h>
#include <algorithm>
#include <cstring>
#include <memory>

Controller::Controller() {
    func("%s this=%p",__PRETTY_FUNCTION__, this);
    initialized = active = false;
    indestructible = false;
    javascript = false;
    jsenv = NULL;
    jsobj = NULL;
}

Controller::~Controller() {
  func("%s %s (%p)",__PRETTY_FUNCTION__, name, this);
  ControllerListener *listener = listeners.begin();
  while (listener) {
    delete listener;
    listener = listeners.begin();
  }
}

bool Controller::init(Context *freej) {
  func("%s",__PRETTY_FUNCTION__);
  env = freej;

  if(freej->js) {
      // the object is set to global, but should be overwritten
      // in every specific object constructor with the "obj" from JS
      // XXX - set initial value to NULL instead of creating a fake useless object
      jsenv = freej->js->global_context;
      jsobj = freej->js->global_object;
  }
  
  initialized = true;
  return(true);
}

// other functions are pure virtual
JS(js_ctrl_constructor);
DECLARE_CLASS("Controller", js_ctrl_class, NULL);

JSFunctionSpec js_ctrl_methods[] = { 
  {"activate", controller_activate, 0},
  {0} 
};

JS(controller_activate) {
  Controller *ctrl = (Controller *) JS_GetPrivate(cx, obj);
  if(!ctrl) {
    error("%u:%s:%s :: Controller core data is NULL",    \
      __LINE__,__FILE__,__FUNCTION__);        \
    return JS_FALSE;                    \
  }
  
  *rval = BOOLEAN_TO_JSVAL(ctrl->active);
  if (argc == 1) {
    JSBool active;
    if (!JS_ValueToBoolean(cx, argv[0], &active))
        return JS_FALSE;
    ctrl->active = active;
  }
  return JS_TRUE;
}

bool Controller::add_listener(JSContext *cx, JSObject *obj)
{
    JsRequestScope request(cx);
    if (!request)
        return false;
    try {
        auto listener = std::make_unique<ControllerListener>(cx, obj);
        if (!JS_AddNamedRoot(cx, &listener->jsObject, "FreeJ controller listener"))
            return false;
        listener->rooted_ = true;
        listeners.append(listener.release());
        return true;
    } catch (const std::bad_alloc &) {
        JS_ReportOutOfMemory(cx);
        return false;
    }
}

bool Controller::bind_script_object(JSContext *cx, JSObject *obj) {
    if (!JS_SetPrivate(cx, obj, this))
        return false;
    if (!add_listener(cx, obj)) {
        JS_SetPrivate(cx, obj, nullptr);
        return false;
    }
    auto *listener = listeners.end();
    listener->controller_ = this;
    auto *execution = static_cast<JsExecutionContext *>(JS_GetRuntimePrivate(JS_GetRuntime(cx)));
    if (execution) {
        try {
            execution->controller_listeners_.push_back({listener, ++execution->binding_generation_});
            listener->execution_ = execution;
        } catch (const std::bad_alloc &) {
            delete listener;
            JS_ReportOutOfMemory(cx);
            return false;
        }
    }
    jsenv = cx;
    jsobj = obj;
    javascript = true;
    return true;
}

JSBool js_bind_shared_controller(JSContext *cx, JSObject *obj, const char *category, jsval *rval) {
    JsParser *parser = js_get_parser(cx);
    if (!parser)
        return JS_FALSE;
    try {
        auto *controller = parser->shared_controller(category);
        if (!controller) {
            JS_ReportError(cx, "could not initialize %s", category);
            return JS_FALSE;
        }
        if (!controller->bind_script_object(cx, obj))
            return JS_FALSE;
        *rval = OBJECT_TO_JSVAL(obj);
        return JS_TRUE;
    } catch (const std::bad_alloc &) {
        JS_ReportOutOfMemory(cx);
        return JS_FALSE;
    }
}

void Controller::reset()
{
    active = false;
    ControllerListener *listener = listeners.begin();
    while (listener) {
        delete listener;
        listener = listeners.begin();
    }
}

int Controller::JSCall(const char *funcname, int argc, jsval *argv)
{
    int res = 0;
    ControllerListener *listener = listeners.begin();
    while (listener) {
        // TODO - unregister listener if returns false
        if (listener->call(funcname, argc, argv))
            res++;
        listener = (ControllerListener *)listener->next;
    }
    return res;
}

int Controller::JSCall(const char *funcname, int argc, const char *format, ...)
{
    int handled = 0;
    va_list args;
    va_start(args, format);
    for (auto *listener = listeners.begin(); listener;
         listener = static_cast<ControllerListener *>(listener->next))
        if (listener->call_formatted(funcname, argc, format, args))
            ++handled;
    va_end(args);
    return handled;
}

// ControllerListener

ControllerListener::ControllerListener(JSContext *cx, JSObject *obj)
{
    jsContext = cx;
    jsObject = obj;
}

ControllerListener::~ControllerListener()
{
    if (execution_) {
        auto &bound = execution_->controller_listeners_;
        bound.erase(std::remove_if(bound.begin(), bound.end(), [this](const auto &binding) {
            return binding.object == this;
        }), bound.end());
    }
    if (!rooted_)
        return;
    if (controller_ && controller_->jsobj == jsObject) {
        auto *replacement = controller_->listeners.end();
        if (replacement == this)
            replacement = static_cast<ControllerListener *>(prev);
        controller_->jsenv = replacement ? replacement->jsContext : nullptr;
        controller_->jsobj = replacement ? replacement->jsObject : nullptr;
    }
    JsRequestScope request(jsContext);
    if (!request)
        return;
    if (controller_ && JS_GetPrivate(jsContext, jsObject) == controller_)
        JS_SetPrivate(jsContext, jsObject, nullptr);
    JS_RemoveRoot(jsContext, &jsObject);
}

bool ControllerListener::frame()
{
    if (!can_dispatch())
        return true;
    if (call("frame", 0, static_cast<jsval *>(nullptr)))
        return true;
    error("trigger call frame() failed");
    return false;
}

bool ControllerListener::can_dispatch() const
{
    return !execution_ || !execution_->retiring_;
}

namespace {
bool get_callback(JSContext *cx, JSObject *object, const char *name, jsval *value) {
    const size_t length = std::strlen(name);
    if (std::all_of(name, name + length, [](unsigned char c) { return c < 0x80; }))
        return JS_GetProperty(cx, object, name, value);

    JSString *property = js_new_utf8_string(cx, name, length);
    if (!property || !JS_AddNamedRoot(cx, &property, "controller callback name"))
        return false;
    const bool found = JS_GetUCProperty(cx, object, JS_GetStringChars(property),
                                        JS_GetStringLength(property), value);
    JS_RemoveRoot(cx, &property);
    return found;
}

void report_callback_exception(JSContext *cx) {
    if (JS_IsExceptionPending(cx)) {
        JS_ReportPendingException(cx);
        JS_ClearPendingException(cx);
    }
}
}

/* JSCall function by name, cvalues will be converted
 *
 * deactivates controller if any script errors!
 *
 * format values:
 * case 'b': BOOLEAN_TO_JSVAL((JSBool) va_arg(ap, int));
 * case 'c': INT_TO_JSVAL((uint16) va_arg(ap, unsigned int));
 * case 'i':
 * case 'j': js_NewNumberValue(cx, (jsdouble) va_arg(ap, int32), sp)
 * case 'u': js_NewNumberValue(cx, (jsdouble) va_arg(ap, uint32), sp)
 * case 'd':
 * case 'I': js_NewDoubleValue(cx, va_arg(ap, jsdouble), sp)
 * case 's': JS_NewStringCopyZ(cx, va_arg(ap, char *))
 * case 'W': JS_NewUCStringCopyZ(cx, va_arg(ap, jschar *))
 * case 'S': va_arg(ap, JSString *)
 * case 'o': OBJECT_TO_JSVAL(va_arg(ap, JSObject *)
 * case 'f':
 * fun = va_arg(ap, JSFunction *);
 *       fun ? OBJECT_TO_JSVAL(fun->object) : JSVAL_NULL;
 * case 'v': va_arg(ap, jsval);
 */
bool ControllerListener::call(const char *funcname, int argc, const char *format, ...) {
    va_list args;
    va_start(args, format);
    const bool handled = call_formatted(funcname, argc, format, args);
    va_end(args);
    return handled;
}

bool ControllerListener::call_formatted(const char *funcname, int argc,
                                         const char *format, va_list args) {
    if (!can_dispatch())
        return false;
    JsRequestScope request(jsContext);
    if (!request)
        return false;
    JSBool handled = JS_FALSE;
    jsval function = JSVAL_VOID;
    if (get_callback(jsContext, jsObject, funcname, &function) &&
        !JSVAL_IS_VOID(function) && can_dispatch()) {
        void *mark = nullptr;
        va_list copy;
        va_copy(copy, args);
        jsval *argv = JS_PushArgumentsVA(jsContext, &mark, format, copy);
        va_end(copy);
        if (argv) {
            jsval result = JSVAL_VOID;
            if (JS_CallFunctionValue(jsContext, jsObject, function, argc, argv, &result))
                JS_ValueToBoolean(jsContext, result, &handled);
            JS_PopArguments(jsContext, mark);
        }
    }
    report_callback_exception(jsContext);
    return handled;
}

/* less bloat but this only works with 4 byte argv values
 */
bool ControllerListener::call(const char *funcname, int argc, jsval *argv) {
    if (!can_dispatch())
        return false;
    jsval fval = JSVAL_VOID;
    jsval ret = JSVAL_VOID;
    JSBool res;
    
    func("calling js %s.%s()", name, funcname);
    JsRequestScope request(jsContext);
    if (!request)
        return false;
    res = get_callback(jsContext, jsObject, funcname, &fval);
    if(!res || JSVAL_IS_VOID(fval)) {
        // using func() instead of error() because this is not a real error condition.
        // controller could ask for unregistered functions ...
        // for instance in the case of a keyboardcontroller which propagates keystrokes 
        // for unregistered keys 
        func("method %s not found in %s controller", funcname, name);
        report_callback_exception(jsContext);
        return(false);
    }
    
    if (!can_dispatch())
        return false;
    res = JS_CallFunctionValue(jsContext, jsObject, fval, argc, argv, &ret);
    if(res == JS_FALSE) {
        report_callback_exception(jsContext);
        error("%s : failed call", __PRETTY_FUNCTION__);
        return(false);
    }
    
    return(true);
}

JSContext *ControllerListener::context()
{
    return jsContext;
}

JSObject *ControllerListener::object()
{
    return jsObject;
}
