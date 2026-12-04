/*  FreeJ javascript application protocol interface
 *
 *  Copyright (C) 2004-2006
 *  Silvano Galliani aka kysucix <kysucix@dyne.org>
 *  Denis Rojo aka jaromil <jaromil@dyne.org>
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
 * "$Id: jsparser.h 652 2005-08-17 19:52:40Z jaromil $"
 *
 */

#ifndef __CALLBACKS_JS_H__
#define __CALLBACKS_JS_H__


#include <config.h>
#include <context.h>
#include <jsapi.h>
#include <js/Array.h>
#include <js/CallAndConstruct.h>
#include <js/CharacterEncoding.h>
#include <js/Conversions.h>
#include <js/Exception.h>
#include <js/GlobalObject.h>
#include <js/Object.h>
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>
#include <js/Realm.h>
#include <js/ValueArray.h>
#include <string>

class JsExecutionContext;
JsExecutionContext *js_execution(JSContext *cx);
JsParser *js_get_parser(JSContext *cx);
Context *js_get_owner(JSContext *cx);
bool js_get_int(JSContext *cx, JS::Value value, int32_t &result);
bool js_get_double(JSContext *cx, JS::Value value, double &result);
bool js_get_string(JSContext *cx, JS::Value value, std::string &result);
JSString *js_new_utf8_string(JSContext *cx, const char *text, size_t length);
void js_report_exception(JSContext *cx);
void *js_get_native(JSContext *cx, JS::Value value, const JSClass *base);
extern const JSClassOps freej_wrapper_ops;
JSObject *js_new_wrapper(JSContext *cx, const JSClass *clasp);

inline void *js_private(JSObject *object) {
    if (!object || JS::GetClass(object)->cOps != &freej_wrapper_ops)
        return nullptr;
    return JS::GetMaybePtrFromReservedSlot<void>(object, 0);
}

inline bool js_set_private(JSObject *object, void *native) {
    if (!object || JS::GetClass(object)->cOps != &freej_wrapper_ops)
        return false;
    JS::SetReservedSlot(object, 0, native ? JS::PrivateValue(native) : JS::UndefinedValue());
    return true;
}

#define JS(fun) bool fun(JSContext *cx, JS::HandleObject obj, unsigned argc, \
                         const JS::HandleValueArray &argv, JS::MutableHandleValue rval)
#define JSP(fun) bool fun(JSContext *cx, JS::HandleObject obj, JS::MutableHandleValue vp)
using BindingMethod = bool (*)(JSContext *, JS::HandleObject, unsigned,
                               const JS::HandleValueArray &, JS::MutableHandleValue);
using BindingProperty = bool (*)(JSContext *, JS::HandleObject, JS::MutableHandleValue);

template<BindingMethod method, const JSClass *expected = nullptr>
bool js_method(JSContext *cx, unsigned argc, JS::Value *frame) {
    auto args = JS::CallArgsFromVp(argc, frame);
    JS::RootedObject receiver(cx, args.thisv().isObject() ? &args.thisv().toObject() : JS::CurrentGlobalOrNull(cx));
    if constexpr (expected != nullptr) {
        if (!js_get_native(cx, args.thisv(), expected)) {
            JS_ReportErrorASCII(cx, "Method requires an instance of %s", expected->name);
            return false;
        }
    }
    args.rval().setUndefined();
    return method(cx, receiver, argc, args, args.rval());
}

template<const JSClass *clasp, BindingMethod construct>
bool js_construct(JSContext *cx, unsigned argc, JS::Value *frame) {
    auto args = JS::CallArgsFromVp(argc, frame);
    JS::RootedObject receiver(cx, args.isConstructing() ? JS_NewObjectForConstructor(cx, clasp, args)
                                                        : js_new_wrapper(cx, clasp));
    if (!receiver)
        return false;
    args.rval().setObject(*receiver);
    return construct(cx, receiver, argc, args, args.rval());
}

template<const JSClass *expected, BindingProperty property, bool setter = false>
bool js_property(JSContext *cx, unsigned argc, JS::Value *frame) {
    auto args = JS::CallArgsFromVp(argc, frame);
    if (!js_get_native(cx, args.thisv(), expected)) {
        JS_ReportErrorASCII(cx, "Property requires an instance of %s", expected->name);
        return false;
    }
    JS::RootedObject receiver(cx, &args.thisv().toObject());
    if constexpr (setter) {
        if (!argc || !property(cx, receiver, args[0]))
            return false;
        args.rval().setUndefined();
        return true;
    }
    args.rval().setUndefined();
    return property(cx, receiver, args.rval());
}

#define JS_ERROR(str) do { JS_ReportErrorUTF8(cx, "in function '%s': '%s'", __func__, str); return false; } while (0)
#define JS_CHECK_ARGC(num) if (argc < num) { \
    JS_ReportErrorASCII(cx, "%s requires at least %u arguments", __func__, unsigned(num)); return false; }
#define JS_PROP_DOUBLE(variable, value) double variable; if (!js_get_double(cx, value, variable)) return false
#define JS_PROP_INT(variable, value) int32_t variable; if (!js_get_int(cx, value, variable)) return false
#define JS_RETURN_STRING(text) do { \
    JSString *s = JS_NewStringCopyZ(cx, text); if (!s) return false; rval.setString(s); } while (0)

// FreeJ's logical execution owns the native object. The slot is a borrowed pointer.
#define DECLARE_CLASS(class_name, class_struct) \
    JSClass class_struct = {class_name, JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};

#define REGISTER_CLASS(name, clasp, ctor, properties, methods, parent) \
    layer_object = JS_InitClass(cx, obj, &clasp, parent, name, ctor, 0, properties, methods, nullptr, nullptr); \
    if (!layer_object) { ::error("Could not register %s", name); return false; }

bool js_bind_shared_controller(JSContext *cx, JS::HandleObject obj, const char *category, JS::MutableHandleValue rval);
bool js_own_layer(JSContext *cx, JS::HandleObject object, Layer *layer);
JSObject *js_layer_object(JSContext *cx, Layer *layer, JSObject *parent);
bool js_own_encoder(JSContext *cx, JSObject *object, VideoEncoder *encoder);

#define JS_CONSTRUCTOR(name, function, type) \
JS(function) { \
    auto *owner = js_get_owner(cx); \
    if (!owner) return false; \
    auto *layer = static_cast<type *>(Factory<Layer>::new_instance(name)); \
    if (!layer) { JS_ReportErrorASCII(cx, "cannot create %s", name); return false; } \
    char message[MAX_ERR_MSG + 1] = {}; \
    if (!layer->js_constructor(owner, cx, obj, argc, argv, message)) { \
        delete layer; \
        if (!JS_IsExceptionPending(cx)) JS_ReportErrorUTF8(cx, "cannot create %s: %s", name, message); \
        return false; \
    } \
    return js_own_layer(cx, obj, layer); \
}

#define GET_LAYER(type) \
    type *lay = static_cast<type *>(js_private(obj)); \
    if (!lay) { JS_ReportErrorASCII(cx, "%s: invalid layer", __func__); return false; }

extern Context *global_environment;
extern bool stop_script;
void js_sigint_handler(int sig);
bool js_static_branch_callback(JSContext *cx);
#endif
