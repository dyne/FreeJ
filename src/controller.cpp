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

#include "script_thread.h"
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

}

Controller::~Controller() {
  func("%s %s (%p)",__PRETTY_FUNCTION__, name, this);
  if (jsobj.initialized() || listeners.begin())
    script_thread::on_owner([&] { reset(); jsobj.reset(); });
}

bool Controller::init(Context *freej) {
  func("%s",__PRETTY_FUNCTION__);
  env = freej;

  if(freej->js) {
      // the object is set to global, but should be overwritten
      // in every specific object constructor with the "obj" from JS
      // XXX - set initial value to NULL instead of creating a fake useless object
      freej->js->with_owner([&] {
        jsenv = freej->js->global_context;
        if (!jsobj.initialized()) jsobj.init(jsenv);
        jsobj = freej->js->global_object;
      });
  }
  
  initialized = true;
  return(true);
}

// other functions are pure virtual
JS(js_ctrl_constructor);
DECLARE_CLASS("Controller", js_ctrl_class);

JSFunctionSpec js_ctrl_methods[] = { 
  JS_FN("activate", (js_method<controller_activate, &js_ctrl_class>), 0, 0),
  JS_FS_END
};

JS(controller_activate) {
  Controller *ctrl = (Controller *) js_private(obj);
  if(!ctrl) {
    error("%u:%s:%s :: Controller core data is NULL",    \
      __LINE__,__FILE__,__FUNCTION__);        \
    return false;                    \
  }
  
  rval.set(JS::BooleanValue(ctrl->active));
  if (argc == 1) {
    bool active;
    active = JS::ToBoolean(argv[0]);
    ctrl->active = active;
  }
  return true;
}

bool Controller::add_listener(JSContext *cx, JSObject *obj)
{
    try {
        auto listener = std::make_unique<ControllerListener>(cx, obj);
        listeners.append(listener.release());
        return true;
    } catch (const std::bad_alloc &) {
        JS_ReportOutOfMemory(cx);
        return false;
    }
}

bool Controller::bind_script_object(JSContext *cx, JSObject *obj) {
    if (!js_set_private(obj, this))
        return false;
    if (!add_listener(cx, obj)) {
        js_set_private(obj, nullptr);
        return false;
    }
    auto *listener = listeners.end();
    listener->controller_ = this;
    auto *execution = static_cast<JsExecutionContext *>(js_execution(cx));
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
    if (!jsobj.initialized()) jsobj.init(cx);
    jsobj = obj;
    javascript = true;
    return true;
}

bool js_bind_shared_controller(JSContext *cx, JS::HandleObject obj, const char *category, JS::MutableHandleValue rval) {
    JsParser *parser = js_get_parser(cx);
    if (!parser)
        return false;
    try {
        auto *controller = parser->shared_controller(category);
        if (!controller) {
            JS_ReportErrorUTF8(cx, "could not initialize %s", category);
            return false;
        }
        if (!controller->bind_script_object(cx, obj))
            return false;
        rval.set(JS::ObjectOrNullValue(obj));
        return true;
    } catch (const std::bad_alloc &) {
        JS_ReportOutOfMemory(cx);
        return false;
    }
}

void Controller::reset()
{
    if (!script_thread::is_owner())
        return script_thread::on_owner([&] { reset(); });
    active = false;
    ControllerListener *listener = listeners.begin();
    while (listener) {
        delete listener;
        listener = listeners.begin();
    }
}

int Controller::JSCall(const char *funcname, int argc, JS::Value *argv)
{
    if (!script_thread::is_owner())
        return script_thread::from_owner([&] { return JSCall(funcname, argc, argv); });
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
    script_thread::on_owner([&] {
        for (auto *listener = listeners.begin(); listener;
             listener = static_cast<ControllerListener *>(listener->next))
            if (listener->call_formatted(funcname, argc, format, args))
                ++handled;
    });
    va_end(args);
    return handled;
}

// ControllerListener

ControllerListener::ControllerListener(JSContext *cx, JSObject *obj)
    : jsContext(cx), jsObject(cx, obj), execution_(js_execution(cx)) {}

ControllerListener::~ControllerListener()
{
    if (execution_) {
        auto &bound = execution_->controller_listeners_;
        bound.erase(std::remove_if(bound.begin(), bound.end(), [this](const auto &binding) {
            return binding.object == this;
        }), bound.end());
    }
    if (controller_ && controller_->jsobj == jsObject) {
        auto *replacement = controller_->listeners.end();
        if (replacement == this)
            replacement = static_cast<ControllerListener *>(prev);
        controller_->jsenv = replacement ? replacement->jsContext : nullptr;
        controller_->jsobj = replacement ? replacement->jsObject.get() : nullptr;
    }
    if (controller_ && js_private(jsObject) == controller_)
        js_set_private(jsObject, nullptr);
}

bool ControllerListener::frame()
{
    if (!script_thread::is_owner())
        return script_thread::from_owner([&] { return frame(); });
    if (!can_dispatch())
        return true;
    if (call("frame", 0, static_cast<JS::Value *>(nullptr)))
        return true;
    error("trigger call frame() failed");
    return false;
}

bool ControllerListener::can_dispatch() const
{
    return !execution_ || !execution_->retiring_;
}

namespace {
bool get_callback(JSContext *cx, JS::HandleObject object, const char *name, JS::MutableHandleValue value) {
    JS::RootedString key(cx, js_new_utf8_string(cx, name, std::strlen(name)));
    JS::RootedId id(cx);
    return key && JS_StringToId(cx, key, &id) && JS_GetPropertyById(cx, object, id, value);
}
}

bool ControllerListener::call(const char *funcname, int argc, const char *format, ...) {
    va_list args;
    va_start(args, format);
    const bool handled = script_thread::from_owner([&] { return call_formatted(funcname, argc, format, args); });
    va_end(args);
    return handled;
}

bool ControllerListener::call_formatted(const char *funcname, int argc, const char *format, va_list args) {
    if (!can_dispatch() || !execution_) return false;
    JsRealmScope realm(*execution_);
    JS::RootedValue function(jsContext), result(jsContext);
    if (!get_callback(jsContext, jsObject, funcname, &function) || function.isUndefined() || !can_dispatch()) {
        js_report_exception(jsContext);
        return false;
    }
    JS::RootedValueVector values(jsContext);
    if (!values.resize(argc)) return false;
    va_list copy;
    va_copy(copy, args);
    bool ok = true;
    for (int i = 0; i < argc && ok; ++i) {
        switch (format[i]) {
        case 'b': values[i].setBoolean(va_arg(copy, int) != 0); break;
        case 'i': case 'c': values[i].setInt32(va_arg(copy, int)); break;
        case 'u': values[i].setNumber(va_arg(copy, unsigned)); break;
        case 'd': values[i].setDouble(va_arg(copy, double)); break;
        case 's': {
            const char *s = va_arg(copy, const char *);
            JSString *str = js_new_utf8_string(jsContext, s, std::strlen(s));
            if (str) values[i].setString(str); else ok = false;
            break;
        }
        case 'W': {
            const auto *s = va_arg(copy, const char16_t *);
            JSString *str = JS_NewUCStringCopyZ(jsContext, s);
            if (str) values[i].setString(str); else ok = false;
            break;
        }
        default: ok = false;
        }
    }
    va_end(copy);
    if (!ok || !JS::Call(jsContext, jsObject, function, values, &result)) {
        js_report_exception(jsContext);
        return false;
    }
    return JS::ToBoolean(result);
}

bool ControllerListener::call(const char *funcname, int argc, JS::Value *argv) {
    if (!script_thread::is_owner())
        return script_thread::from_owner([&] { return call(funcname, argc, argv); });
    if (!can_dispatch() || !execution_) return false;
    JsRealmScope realm(*execution_);
    JS::RootedValue function(jsContext), result(jsContext);
    if (!get_callback(jsContext, jsObject, funcname, &function) || function.isUndefined() || !can_dispatch()) {
        js_report_exception(jsContext);
        return false;
    }
    // Callers hold GC values in a RootedValueVector or pass only primitives.
    if (!JS::Call(jsContext, jsObject, function, JS::HandleValueArray::fromMarkedLocation(argc, argv), &result)) {
        js_report_exception(jsContext);
        return false;
    }
    return true;
}

JSContext *ControllerListener::context()
{
    return jsContext;
}

JSObject *ControllerListener::object()
{
    return jsObject;
}
