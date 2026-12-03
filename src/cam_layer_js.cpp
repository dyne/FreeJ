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

DECLARE_CLASS("CamLayer",cam_layer_class,cam_layer_constructor);

////////////////////////////////
// CamLayer methods
JSFunctionSpec cam_layer_methods[] = {
  ENTRY_METHODS  ,
  //    name		native		        nargs
  {     "open",         cam_layer_open,            1},


  //  {     "chan",         v4l_layer_chan,         1},
  //  {     "band",         v4l_layer_band,         1},
  //  {     "freq",         v4l_layer_freq,         1},
  {0}
};

JSPropertySpec cam_layer_properties[] = {
  {0}
};


JS(cam_layer_constructor) {
  std::string type;
  if (argc && !js_get_string(cx, argv[0], type))
    return JS_FALSE;
  Layer *cam = argc ? Factory<Layer>::new_instance("CamLayer", type.c_str())
                    : Factory<Layer>::new_instance("CamLayer");
  if (!cam)
    JS_ERROR("could not create CamLayer");
  if (!JS_SetPrivate(cx, obj, cam)) {
    delete cam;
    return JS_FALSE;
  }
  if (!js_own_layer(cx, obj, cam))
    return JS_FALSE;
  *rval = OBJECT_TO_JSVAL(obj);
  return JS_TRUE;
}




JS(cam_layer_open) {
  JS_CHECK_ARGC(1);
  GET_LAYER(Layer);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return JS_FALSE;
  lay->open(file.c_str());
  return JS_TRUE;
}
