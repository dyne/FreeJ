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

DECLARE_CLASS("TextLayer", txt_layer_class);


////////////////////////////////
// Txt Layer methods
JSFunctionSpec txt_layer_methods[] = {
  ENTRY_METHODS(txt_layer_class)  ,
  //   name            native                  nargs
  JS_FN("print", (js_method<txt_layer_print, &txt_layer_class>), 1, 0),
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
