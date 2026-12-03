/*  FreeJ
 *  (c) Copyright 2001-2009 Denis Roio <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 3 of the License,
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
 */



#include <callbacks_js.h>
#include <jsparser_data.h>
#include <screen.h>
#include <blitter.h>
#include <factory.h>

DECLARE_CLASS("Screen",screen_class,screen_constructor);

JSFunctionSpec screen_methods[] = {
  ENTRY_METHODS,
  {"init",              screen_init,            2},
  {"add_layer",         screen_add_layer,       1},
  {"rem_layer",         screen_rem_layer,       1},
  {"save_frame",        screen_save_frame,      1},
  {0}
};

JSPropertySpec screen_properties[] = {
  // ro
  { "w",           0, JSPROP_ENUMERATE | JSPROP_PERMANENT | JSPROP_READONLY, screen_get_width, NULL },
  { "h",           1, JSPROP_ENUMERATE | JSPROP_PERMANENT | JSPROP_READONLY, screen_get_height, NULL },
  { "layers",      2, JSPROP_ENUMERATE | JSPROP_PERMANENT | JSPROP_READONLY, screen_list_layers, NULL },
  { "initialized", 3, JSPROP_ENUMERATE | JSPROP_PERMANENT | JSPROP_READONLY, screen_initialized, NULL },
  {0}
};

JS(screen_constructor) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return JS_FALSE;
  std::string type;
  if (argc && !js_get_string(cx, argv[0], type))
    return JS_FALSE;
  ViewPort *screen;
  try {
    screen = owner->script_screen(argc ? type.c_str() : nullptr);
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return JS_FALSE;
  }
  if (!screen)
    JS_ERROR("could not create Screen");
  if (!JS_SetPrivate(cx, obj, screen))
    return JS_FALSE;
  *rval = OBJECT_TO_JSVAL(obj);
  return JS_TRUE;
}

JS(screen_init) {
  func("%s",__PRETTY_FUNCTION__);
    
  JS_CHECK_ARGC(2);
  
  jsint w, h;
  if (!js_get_int(cx, argv[0], w) || !js_get_int(cx, argv[1], h))
    return JS_FALSE;
  if (w <= 0 || h <= 0)
    JS_ERROR("Screen dimensions must be positive");
    
  ViewPort *screen = (ViewPort*)JS_GetPrivate(cx,obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return JS_FALSE;
  }
  
  screen->init(w, h, 32); // hardcoded at 32bit bpp

  return JS_TRUE;
}


JS(screen_save_frame) {
  func("%s",__PRETTY_FUNCTION__);

#ifndef WITH_GD
  error("libGD support not compiled, cannot save frame screenshot");
#else
  JS_CHECK_ARGC(1);

  ViewPort *screen = (ViewPort*)JS_GetPrivate(cx,obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return JS_FALSE;
  }

  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return JS_FALSE;
  screen->save_frame(file.data());
#endif

  return JS_TRUE;
}


JS(screen_add_layer) {
  func("%s",__PRETTY_FUNCTION__);

  JS_CHECK_ARGC(1);
  auto *lay = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
  if(!lay)
      JS_ERROR("Layer is NULL");

  ViewPort *screen = (ViewPort *)JS_GetPrivate(cx,obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return JS_TRUE;
  }

  screen->add_layer(lay);
  if (!lay->is_running())
      lay->start();

  return JS_TRUE;
}

JS(screen_rem_layer) {
  func("%s",__PRETTY_FUNCTION__);

  JS_CHECK_ARGC(1);
  auto *lay = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
  if(!lay)
    JS_ERROR("Layer is NULL");

  ViewPort *screen = (ViewPort*)JS_GetPrivate(cx,obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return JS_TRUE;
  }

  screen->rem_layer(lay);

  return JS_TRUE;
}


////////////////////////////////////////////////
/////// Properties

JSP(screen_get_width) {
  ViewPort *screen = (ViewPort*)JS_GetPrivate(cx,obj);
  if(!screen)
      JS_ERROR("Screen core data is NULL");
  else
      JS_NewNumberValue(cx, (jsint)screen->geo.w, vp);
  return JS_TRUE;
}

JSP(screen_get_height) {
  ViewPort *screen = (ViewPort*)JS_GetPrivate(cx,obj);
  if(!screen)
      JS_ERROR("Screen core data is NULL");
  else
      JS_NewNumberValue(cx, (jsint)screen->geo.h, vp);
  return JS_TRUE;
}

JSP(screen_initialized) {
  func("%s",__PRETTY_FUNCTION__);
  ViewPort *screen = (ViewPort*)JS_GetPrivate(cx,obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return JS_FALSE;
  }
  *vp = BOOLEAN_TO_JSVAL(screen->initialized?JS_TRUE:JS_FALSE);
  return JS_TRUE;
}


JSP(screen_list_layers) {
  func("%s",__PRETTY_FUNCTION__);
  ViewPort *screen = (ViewPort*)JS_GetPrivate(cx,obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return JS_TRUE;
  }

  JSObject *array = JS_NewArrayObject(cx, 0, nullptr);
  if (!array)
    return JS_FALSE;
  *vp = OBJECT_TO_JSVAL(array);
  int index = 0;
  for (auto *layer = screen->layers.begin(); layer; layer = static_cast<Layer *>(layer->next)) {
    JSObject *wrapper = js_layer_object(cx, layer, obj);
    if (!wrapper)
      return JS_FALSE;
    jsval value = OBJECT_TO_JSVAL(wrapper);
    if (!JS_SetElement(cx, array, index++, &value))
      return JS_FALSE;
  }
  return JS_TRUE;
}
