/*
 *  kbd_ctrl_js.cpp
 *  freej
 *
 *  Created by xant on 8/22/09.
 *  Copyright 2009 __MyCompanyName__. All rights reserved.
 *
 */

#include <callbacks_js.h>
#include <jsparser_data.h>
#include <kbd_ctrl.h>
#include <config.h>

JSFunctionSpec js_kbd_ctrl_methods[] = {
// idee: dis/enable repeat
{0}
};

/////// Javascript KeyboardController
JS(js_kbd_ctrl_constructor);

DECLARE_CLASS("KeyboardController",js_kbd_ctrl_class, js_kbd_ctrl_constructor);

/* XXX - this is exactly the same code we have in trigger_ctrl.cpp ... 
         we should try to avoid duplicating code around */
JS(js_kbd_ctrl_constructor) {
  return js_bind_shared_controller(cx, obj, "KeyboardController", rval);
}
