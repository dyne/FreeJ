/*  FreeJ
 *  (c) Copyright 2001-2005 Denis Roio aka jaromil <jaromil@dyne.org>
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
 * "$Id: freej.cpp 654 2005-08-18 16:52:47Z jaromil $"
 *
 */

#include <callbacks_js.h>
#include <jsparser_data.h>
#include <config.h>

#if defined WITH_TEXTLAYER
#include <text_layer.h>
#include "text_caption.h"
#include <js/JSON.h>

DECLARE_CLASS("TextLayer", txt_layer_class);

namespace {

JS(txt_layer_set_caption);
JS(txt_layer_caption_at);

bool caption_json(JSContext *cx, JS::HandleValue value, freej_edit::Json &result) {
  JS::RootedValue input(cx, value);
  JS::RootedString encoded(cx);
  struct Writer { JSContext *cx; JS::RootedString &out; } writer{cx, encoded};
  auto write = [](const char16_t *chars, uint32_t length, void *data) {
    auto &writer = *static_cast<Writer *>(data);
    if (length > 128 * 1024) {
      JS_ReportErrorASCII(writer.cx, "TextLayer caption input exceeds 128 KiB");
      return false;
    }
    writer.out = JS_NewUCStringCopyN(writer.cx, chars, length);
    return bool(writer.out);
  };
  if (!JS_Stringify(cx, &input, nullptr, JS::UndefinedHandleValue, write, &writer)) return false;
  if (!encoded) JS_ERROR("TextLayer caption expects JSON-compatible data");
  std::string source;
  if (!js_get_string(cx, JS::StringValue(encoded), source)) return false;
  result = freej_edit::Json::parse(source);
  return true;
}

JS(txt_layer_set_caption) {
  GET_LAYER(TextLayer);
  if (argc < 1 || argc > 2 || !argv[0].isObject())
    JS_ERROR("setCaption requires an array of timed words and optional styling");
  try {
    freej_edit::Json words, style = freej_edit::Json::Object{};
    if (!caption_json(cx, argv[0], words) ||
        (argc == 2 && !argv[1].isUndefined() && !caption_json(cx, argv[1], style)))
      return false;

    JS::RootedObject result(cx, JS::NewArrayObject(cx, 2));
    if (!result) return false;
    const auto [width, height] = lay->set_caption(words, style);
    JS::RootedValue w(cx, JS::Int32Value(width)), h(cx, JS::Int32Value(height));
    if (!JS_SetElement(cx, result, 0, w) || !JS_SetElement(cx, result, 1, h)) return false;
    rval.setObject(*result);
    return true;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
  }
  return false;
}

JS(txt_layer_caption_at) {
  GET_LAYER(TextLayer);
  if (argc != 1 || !(argv[0].isNumber() || argv[0].isObject()))
    JS_ERROR("captionAt requires a time in seconds or a rational time");
  try {
    freej_edit::Json time;
    if (argv[0].isNumber())
      time = argv[0].toNumber();
    else if (!caption_json(cx, argv[0], time))
      return false;
    rval.setInt32(lay->caption_at(freej_text::caption_time(time)));
    return true;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
  }
  return false;
}

} // namespace


////////////////////////////////
// Txt Layer methods
JSFunctionSpec txt_layer_methods[] = {
  ENTRY_METHODS(txt_layer_class)  ,
  //   name            native                  nargs
  JS_FN("print", (js_method<txt_layer_print, &txt_layer_class>), 1, 0),
  JS_FN("setCaption", (js_method<txt_layer_set_caption, &txt_layer_class>), 1, 0),
  JS_FN("captionAt", (js_method<txt_layer_caption_at, &txt_layer_class>), 1, 0),
  JS_FN("color", (js_method<txt_layer_color, &txt_layer_class>), 3, 0),
  JS_FN("font", (js_method<txt_layer_font, &txt_layer_class>), 1, 0),
  JS_FN("size", (js_method<txt_layer_size, &txt_layer_class>), 1, 0),
  JS_FN("calculate_size", (js_method<txt_layer_calculate_size, &txt_layer_class>), 1, 0),
  JS_FS_END
};


JS_CONSTRUCTOR("TextLayer",txt_layer_constructor,TextLayer);

JS(txt_layer_color) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(1);

  GET_LAYER(TextLayer);

  // color accepts arguments in many ways
  // R,G,B,A or R,G,B or the whole 32bit value
  //  uint32_t r,g,b,a;
  
  if((argv[0]).isDouble()) {
    
    
    warning("TODO: assign colors to text layer in hex form");
    //    lay->color = (uint32_t)*hex;
    
  } else {
    
    JS_CHECK_ARGC(3);
    JS_PROP_INT(r, argv[0]);
    JS_PROP_INT(g, argv[1]);
    JS_PROP_INT(b, argv[2]);
    lay->set_fgcolor(r, g, b);
    
    //    lay->color = 0x0|(r<<8)|(g<<16)|(b<<24);
  }
  return true;
}

JS(txt_layer_print) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS_CHECK_ARGC(1);

  GET_LAYER(TextLayer);

  std::string text;
  if (!js_get_string(cx, argv[0], text))
    return false;
  lay->write(text.c_str());

  return true;
}
JS(txt_layer_size) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(1);
  GET_LAYER(TextLayer);
  JS_PROP_INT(size, argv[0]);

  lay->set_fontsize(size);

  return true;
}
JS(txt_layer_font) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(1);
  GET_LAYER(TextLayer);

  std::string font;
  if (!js_get_string(cx, argv[0], font))
    return false;
  // try full path to .ttf file
  if (lay->set_font(font.c_str()))
    rval.set(JS::BooleanValue(true));
  else
    rval.set(JS::BooleanValue(false));

  return true;
}

JS(txt_layer_calculate_size) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(1);
  GET_LAYER(TextLayer);

  int w, h;
  std::string text;
  JS::RootedObject arr(cx);
  double num;
  JS::RootedValue val(cx);

  if (!js_get_string(cx, argv[0], text))
    return false;
  
  lay->calculate_string_size(text.data(), &w, &h);

  arr = JS::NewArrayObject(cx, 0); // create a void array
  if(!arr) { error("error generating array"); return false; }
  
  // fill the array with [0]w [1]h
  val.setInt32(w);
  if (!JS_SetElement(cx, arr, 0, val))
    return false;
  val.setInt32(h);
  if (!JS_SetElement(cx, arr, 1, val))
    return false;
    
  rval.set(JS::ObjectOrNullValue( arr));
  return true;
}

#endif
