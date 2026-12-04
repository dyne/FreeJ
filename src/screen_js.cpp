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



#include "script_thread.h"
#include <callbacks_js.h>
#include <jsparser_data.h>
#include <screen.h>
#include <blitter.h>
#include <factory.h>

DECLARE_CLASS("Screen", screen_class);

JSFunctionSpec screen_methods[] = {
  ENTRY_METHODS(screen_class),
  JS_FN("init", (js_method<screen_init, &screen_class>), 2, 0),
  JS_FN("add_layer", (js_method<screen_add_layer, &screen_class>), 1, 0),
  JS_FN("rem_layer", (js_method<screen_rem_layer, &screen_class>), 1, 0),
  JS_FN("save_frame", (js_method<screen_save_frame, &screen_class>), 1, 0),
  JS_FS_END
};

JSPropertySpec screen_properties[] = {
  // ro
  JS_PSG("w", (js_property<&screen_class, screen_get_width>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("h", (js_property<&screen_class, screen_get_height>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("layers", (js_property<&screen_class, screen_list_layers>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("initialized", (js_property<&screen_class, screen_initialized>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PS_END
};

JS(screen_constructor) {
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  std::string type;
  if (argc && !js_get_string(cx, argv[0], type))
    return false;
  ViewPort *screen;
  try {
    screen = owner->script_screen(argc ? type.c_str() : nullptr);
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  if (!screen)
    JS_ERROR("could not create Screen");
  if (!js_set_private(obj, screen))
    return false;
  rval.set(JS::ObjectOrNullValue(obj));
  return true;
}

JS(screen_init) {
  func("%s",__PRETTY_FUNCTION__);
    
  JS_CHECK_ARGC(2);
  
  int32_t w, h;
  if (!js_get_int(cx, argv[0], w) || !js_get_int(cx, argv[1], h))
    return false;
  if (w <= 0 || h <= 0)
    JS_ERROR("Screen dimensions must be positive");
    
  ViewPort *screen = (ViewPort*)js_private(obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return false;
  }
  
  script_thread::on_host([&] { screen->init(w, h, 32); }); // hardcoded at 32bit bpp

  return true;
}


JS(screen_save_frame) {
  func("%s",__PRETTY_FUNCTION__);

#ifndef WITH_GD
  error("libGD support not compiled, cannot save frame screenshot");
#else
  JS_CHECK_ARGC(1);

  ViewPort *screen = (ViewPort*)js_private(obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return false;
  }

  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return false;
  screen->save_frame(file.data());
#endif

  return true;
}


JS(screen_add_layer) {
  func("%s",__PRETTY_FUNCTION__);

  JS_CHECK_ARGC(1);
  auto *lay = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
  if(!lay)
      JS_ERROR("Layer is NULL");

  ViewPort *screen = (ViewPort *)js_private(obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return true;
  }

  screen->add_layer(lay);
  if (!lay->is_running())
      lay->start();

  return true;
}

JS(screen_rem_layer) {
  func("%s",__PRETTY_FUNCTION__);

  JS_CHECK_ARGC(1);
  auto *lay = static_cast<Layer *>(js_get_native(cx, argv[0], &layer_class));
  if(!lay)
    JS_ERROR("Layer is NULL");

  ViewPort *screen = (ViewPort*)js_private(obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return true;
  }

  screen->rem_layer(lay);

  return true;
}


////////////////////////////////////////////////
/////// Properties

JSP(screen_get_width) {
  ViewPort *screen = (ViewPort*)js_private(obj);
  if(!screen)
      JS_ERROR("Screen core data is NULL");
  else
      vp.setNumber((int32_t)screen->geo.w);
  return true;
}

JSP(screen_get_height) {
  ViewPort *screen = (ViewPort*)js_private(obj);
  if(!screen)
      JS_ERROR("Screen core data is NULL");
  else
      vp.setNumber((int32_t)screen->geo.h);
  return true;
}

JSP(screen_initialized) {
  func("%s",__PRETTY_FUNCTION__);
  ViewPort *screen = (ViewPort*)js_private(obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return false;
  }
  vp.set(JS::BooleanValue(screen->initialized?true:false));
  return true;
}


JSP(screen_list_layers) {
  func("%s",__PRETTY_FUNCTION__);
  ViewPort *screen = (ViewPort*)js_private(obj);
  if(!screen) {
    JS_ERROR("Screen core data is NULL");
    return true;
  }

  JS::RootedObject array(cx, JS::NewArrayObject(cx, 0));
  if (!array)
    return false;
  vp.set(JS::ObjectOrNullValue(array));
  int index = 0;
  for (auto *layer = screen->layers.begin(); layer; layer = static_cast<Layer *>(layer->next)) {
    JS::RootedObject wrapper(cx, js_layer_object(cx, layer, obj));
    if (!wrapper)
      return false;
    JS::RootedValue value(cx, JS::ObjectOrNullValue(wrapper));
    if (!JS_SetElement(cx, array, index++, value))
      return false;
  }
  return true;
}
