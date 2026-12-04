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
#include <layer.h>
#include <config.h>

DECLARE_CLASS("CamLayer", cam_layer_class);

////////////////////////////////
// CamLayer methods
JSFunctionSpec cam_layer_methods[] = {
  ENTRY_METHODS(cam_layer_class)  ,
  //    name		native		        nargs
  JS_FN("open", (js_method<cam_layer_open, &cam_layer_class>), 1, 0),


  //  JS_FN("chan", (js_method<v4l_layer_chan, &cam_layer_class>), 1, 0),
  //  JS_FN("band", (js_method<v4l_layer_band, &cam_layer_class>), 1, 0),
  //  JS_FN("freq", (js_method<v4l_layer_freq, &cam_layer_class>), 1, 0),
  JS_FS_END
};

JSPropertySpec cam_layer_properties[] = {
  JS_PS_END
};


JS(cam_layer_constructor) {
  std::string type;
  if (argc && !js_get_string(cx, argv[0], type))
    return false;
  Layer *cam = argc ? Factory<Layer>::new_instance("CamLayer", type.c_str())
                    : Factory<Layer>::new_instance("CamLayer");
  if (!cam)
    JS_ERROR("could not create CamLayer");
  if (!js_set_private(obj, cam)) {
    delete cam;
    return false;
  }
  if (!js_own_layer(cx, obj, cam))
    return false;
  rval.set(JS::ObjectOrNullValue(obj));
  return true;
}




JS(cam_layer_open) {
  JS_CHECK_ARGC(1);
  GET_LAYER(Layer);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return false;
  lay->open(file.c_str());
  return true;
}
