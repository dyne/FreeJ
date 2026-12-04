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

DECLARE_CLASS("ImageLayer", image_layer_class);

////////////////////////////////
// Image Layer methods
JSFunctionSpec image_layer_methods[] = {
  ENTRY_METHODS(image_layer_class)  ,
  JS_FN("open", (js_method<image_layer_open, &image_layer_class>), 1, 0),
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
