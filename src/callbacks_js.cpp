/*  FreeJ
 *
 *  Copyright (C) 2004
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
 * "$Id: jsparser.cpp 658 2005-08-19 11:59:42Z jaromil $"
 *
 */

#include <signal.h>
#include <config.h>
#include <jutils.h>
#include <errno.h>
#include <math.h>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <new>

#include <jsapi.h> // spidermonkey header

// include exception messags
#include <callbacks_js.h>

#include <jsparser.h>
#include <jsparser_data.h>
#include <jsstr.h>

JSErrorFormatString jsFreej_ErrorFormatString[JSFreejErr_Limit] = {
#if JS_HAS_DFLT_MSG_STRINGS
#define MSG_DEF(name, number, count, exception, format) \
    { format, count } ,
#else
#define MSG_DEF(name, number, count, exception, format) \
    { NULL, count } ,
#endif
#include "jsfreej.msg"
#undef MSG_DEF
};

const JSErrorFormatString *
JSFreej_GetErrorMessage(void *userRef, const char *locale, const uintN errorNumber)
{
    if ((errorNumber > 0) && (errorNumber < JSFreejErr_Limit))
        return &jsFreej_ErrorFormatString[errorNumber];
    else
        return NULL;
}

// Retain the old signal entry points for native callers. Script interruption
// is owned by JsParser::stop(), which targets the parser's execution contexts.
bool stop_script;
void js_sigint_handler(int) { stop_script = true; }

#if defined JSOPTION_NATIVE_BRANCH_CALLBACK
JSBool js_static_branch_callback(JSContext *cx, JSScript *script)
#else
JSBool js_static_branch_callback(JSContext *cx)
#endif
{
  auto *parser = static_cast<JsParser *>(JS_GetContextPrivate(cx));
#if defined JSOPTION_NATIVE_BRANCH_CALLBACK
  return !parser || parser->branch_callback(cx, script);
#else
  return !parser || parser->branch_callback(cx, nullptr);
#endif
}

JsRequestScope::JsRequestScope(JSContext *cx)
    : cx_(cx), attached_(cx && JS_GetContextThread(cx) == 0) {
  if (attached_ && JS_SetContextThread(cx_) == -1)
    cx_ = nullptr;
  if (cx_)
    JS_BeginRequest(cx_);
}

JsRequestScope::~JsRequestScope() {
  if (cx_) {
    JS_EndRequest(cx_);
    if (attached_)
      JS_ClearContextThread(cx_);
  }
}

JsParser *js_get_parser(JSContext *cx) {
  auto *parser = static_cast<JsParser *>(JS_GetContextPrivate(cx));
  if (!parser)
    JS_ReportError(cx, "FreeJ callback has no script parser");
  return parser;
}

Context *js_get_owner(JSContext *cx) {
  JsParser *parser = js_get_parser(cx);
  if (!parser)
    return nullptr;
  Context *owner = parser->owner();
  if (!owner)
    JS_ReportError(cx, "FreeJ callback has no owning engine");
  return owner;
}

bool js_get_int(JSContext *cx, jsval value, jsint &result) {
  jsdouble number;
  if (!js_get_double(cx, value, number))
    return false;

  // Match JS_ValueToInt32's rounding, checking the rounded value before casting.
  const jsdouble rounded = floor(number + 0.5);
  if (!(rounded >= std::numeric_limits<jsint>::min() &&
        rounded <= std::numeric_limits<jsint>::max())) {
    JS_ReportError(cx, "number is outside the integer range");
    return false;
  }
  result = static_cast<jsint>(rounded);
  return true;
}

bool js_get_double(JSContext *cx, jsval value, jsdouble &result) {
  if (!JSVAL_IS_NUMBER(value)) {
    JS_ReportError(cx, "argument is not a number");
    return false;
  }
  if (!JS_ValueToNumber(cx, value, &result))
    return false;
  if (!std::isfinite(result)) {
    JS_ReportError(cx, "argument must be a finite number");
    return false;
  }
  return true;
}

bool js_get_string(JSContext *cx, jsval value, std::string &result) {
  if (!JSVAL_IS_STRING(value)) {
    JS_ReportError(cx, "argument is not a string");
    return false;
  }
  JSString *str = JSVAL_TO_STRING(value);
  const jschar *chars = JS_UndependString(cx, str);
  if (!chars)
    return false;
  const size_t length = JS_GetStringLength(str);

  // Encode locally without changing how the bundled engine reads C strings.
  try {
    result.clear();
    result.reserve(length);
    for (size_t i = 0; i < length; ++i) {
      uint32 codepoint = chars[i];
      if (codepoint >= 0xD800 && codepoint <= 0xDFFF) {
        if (codepoint >= 0xDC00 || i + 1 == length ||
            chars[i + 1] < 0xDC00 || chars[i + 1] > 0xDFFF) {
          JS_ReportError(cx, "string contains an unpaired UTF-16 surrogate");
          return false;
        }
        codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (chars[++i] - 0xDC00);
      }
      uint8 bytes[6];
      const int count = js_OneUcs4ToUtf8Char(bytes, codepoint);
      result.append(reinterpret_cast<const char *>(bytes), count);
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  return true;
}

JSString *js_new_utf8_string(JSContext *cx, const char *text, size_t length) {
  if (!text || length == 0)
    return JS_NewStringCopyN(cx, "", 0);
  try {
    std::vector<jschar> chars;
    chars.reserve(length);
    while (length) {
      uint32_t codepoint = SDL_StepUTF8(&text, &length);
      if (codepoint == 0) {
        ++text;
        --length;
      }
      if (codepoint > 0xFFFF) {
        codepoint -= 0x10000;
        chars.push_back(static_cast<jschar>(0xD800 + (codepoint >> 10)));
        codepoint = 0xDC00 + (codepoint & 0x3FF);
      }
      chars.push_back(static_cast<jschar>(codepoint));
    }
    return JS_NewUCStringCopyN(cx, chars.data(), chars.size());
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return nullptr;
  }
}

char *js_get_string(jsval val) {
  if (JSVAL_IS_STRING(val))
    return JS_GetStringBytes(JSVAL_TO_STRING(val));
  error("argument is not a string");
  return nullptr;
}

jsint js_get_int(jsval val) {
  if (JSVAL_IS_NUMBER(val)) {
    jsdouble rounded = floor(js_get_double(val) + 0.5);
    if (rounded >= std::numeric_limits<jsint>::min() &&
        rounded <= std::numeric_limits<jsint>::max())
      return static_cast<jsint>(rounded);
  }
  error("argument is not an integer");
  return 0;
}

jsdouble js_get_double(jsval val) {
  if (JSVAL_IS_INT(val))
    return JSVAL_TO_INT(val);
  if (JSVAL_IS_DOUBLE(val))
    return *JSVAL_TO_DOUBLE(val);
  error("argument is not a number");
  return 0.0;
}

void js_error_reporter(JSContext* Context, const char *Message, JSErrorReport *Report) {
::func("JS Error Reporter called");
  if(Report->filename)
    ::error("script error in %s:%i flag: %i",Report->filename, Report->lineno + 1, Report->flags);
  else
    ::error("script error %i  flags: %i while parsing", Report->errorNumber, Report->flags);

  // this doesn't prints out the line reporting error :/
  if(Report->linebuf)
    ::error("%u: %s",(uint32_t)Report->lineno, Report->linebuf);

  if(Message) ::error("JS Error Message: %s flag: %i",(char *)Message, Report->flags);
}

JSBool _js_is_instanceOf(JSContext *cx, JSClass *clasp, jsval value, const char *caller) {
  JsRequestScope request(cx);
  if (!request)
    return JS_FALSE;
  if (JSVAL_IS_PRIMITIVE(value)) {
    JS_ReportError(cx, "%s requires an object", caller);
    return JS_FALSE;
  }
  return JS_InstanceOf(cx, JSVAL_TO_OBJECT(value), clasp, nullptr);
}

void *js_get_native(JSContext *cx, jsval value, JSClass *base) {
  if (JSVAL_IS_PRIMITIVE(value))
    return nullptr;
  JSObject *object = JSVAL_TO_OBJECT(value);
  const JSClass *actual = JS_GET_CLASS(cx, object);
  if (!(actual->flags & JSCLASS_HAS_PRIVATE))
    return nullptr;
  if (actual == base)
    return JS_GetPrivate(cx, object);

  // The actual JSClass determines the native type stored in the private slot.
  static const struct {
    const JSClass *wrapper;
    const JSClass *family;
  } derived[] = {
    {&geometry_layer_class, &layer_class},
    {&generator_layer_class, &layer_class},
    {&image_layer_class, &layer_class},
    {&cam_layer_class, &layer_class},
#ifdef WITH_FLASH
    {&flash_layer_class, &layer_class},
#endif
#ifdef WITH_FFMPEG
    {&video_layer_class, &layer_class},
#endif
#ifdef WITH_TEXTLAYER
    {&txt_layer_class, &layer_class},
#endif
#ifdef WITH_XGRAB
    {&js_xgrab_class, &layer_class},
#endif
#ifdef WITH_CAIRO
    {&vector_layer_class, &layer_class},
#endif
    {&js_kbd_ctrl_class, &js_ctrl_class},
    {&js_mouse_ctrl_class, &js_ctrl_class},
    {&js_joy_ctrl_class, &js_ctrl_class},
    {&js_trigger_ctrl_class, &js_ctrl_class},
    {&js_vimo_ctrl_class, &js_ctrl_class},
    {&js_osc_ctrl_class, &js_ctrl_class},
#ifdef WITH_MIDI
    {&js_midi_ctrl_class, &js_ctrl_class},
#endif
#ifdef WITH_CWIID
    {&js_wii_ctrl_class, &js_ctrl_class},
#endif
  };
  const bool match = std::any_of(std::begin(derived), std::end(derived),
      [actual, base](const auto &entry) {
        return entry.wrapper == actual && entry.family == base;
      });
  return match ? JS_GetPrivate(cx, object) : nullptr;
}

