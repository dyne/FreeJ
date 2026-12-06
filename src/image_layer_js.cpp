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
#include <image_layer.h>
#include <js/JSON.h>
#include "editor/layout.h"

DECLARE_CLASS("ImageLayer", image_layer_class);

////////////////////////////////
// Image Layer methods
JSFunctionSpec image_layer_methods[] = {
  ENTRY_METHODS(image_layer_class)  ,
  JS_FN("open", (js_method<image_layer_open, &image_layer_class>), 1, 0),
  JS_FN("layout", (js_method<image_layer_layout, &image_layer_class>), 1, 0),
  JS_FS_END
};

JS_CONSTRUCTOR("ImageLayer",image_layer_constructor,ImageLayer);
JS(image_layer_open) {
  JS_CHECK_ARGC(1);
  GET_LAYER(ImageLayer);
  JSString *input = JS::ToString(cx, argv[0]);
  std::string file;
  if (!input || !js_get_string(cx, JS::StringValue(input), file))
    return false;
  lay->open(file.c_str());
  return true;
}

static bool script_layout(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv,
                          JS::MutableHandleValue rval, ImageLayer *lay) {
  JS_CHECK_ARGC(1);
  JS::RootedValue input(cx,argv[0]);
  JS::RootedString encoded(cx);
  struct Writer { JSContext *cx; JS::RootedString &out; } writer{cx,encoded};
  auto write=[](const char16_t *chars, uint32_t len, void *data) {
    auto &w=*static_cast<Writer *>(data);
    if (len>4*1024*1024) { JS_ReportErrorASCII(w.cx,"layout exceeds 4 MiB"); return false; }
    w.out=JS_NewUCStringCopyN(w.cx,chars,len);
    return bool(w.out);
  };
  if (!JS_Stringify(cx,&input,nullptr,JS::UndefinedHandleValue,write,&writer)) return false;
  std::string json, output;
  if (!js_get_string(cx,JS::StringValue(encoded),json)) return false;
  if (lay && argc>1 && !js_get_string(cx,argv[1],output)) return false;
  try {
    auto frame=freej_edit::shape_layout(freej_edit::Json::parse(json),".",lay != nullptr);
    auto report=frame.report.dump();
    JS::RootedString result(cx,js_new_utf8_string(cx,report.data(),report.size()));
    if (!result || !JS_ParseJSON(cx,result,rval)) return false;
    if (!lay) return true;
    if (argc>1) freej_edit::save_layout(frame,output);
    if (!lay->set_surface(frame.surface.get(),"layout")) {
      JS_ReportErrorASCII(cx,"could not install layout surface"); return false;
    }
    return true;
  } catch (const freej_edit::Error &e) {
    JS_ReportErrorUTF8(cx,"%s: %s",e.field.c_str(),e.what());
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  } catch (const std::exception &e) {
    JS_ReportErrorUTF8(cx,"%s",e.what());
  }
  return false;
}

JS(measure_layout) {
  return script_layout(cx,argc,argv,rval,nullptr);
}

JS(image_layer_layout) {
  GET_LAYER(ImageLayer);
  return script_layout(cx,argc,argv,rval,lay);
}
