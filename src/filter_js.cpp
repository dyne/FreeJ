/*  FreeJ - New Freior based Filter class
 *
 *  Copyright (C) 2007-2010 Denis Roio <jaromil@dyne.org>
 *  Copyright (C) 2010    Andrea Guzzo <xant@xant.net>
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

$Id: $

 */


#include <callbacks_js.h>
#include <jsparser_data.h>
#include <filter.h>


DECLARE_CLASS("Filter", filter_class);

JSFunctionSpec filter_methods[] = {
  JS_FN("set_parameter", (js_method<filter_set_parameter, &filter_class>), 4, 0),
  JS_FN("activate", (js_method<filter_activate, &filter_class>), 1, 0),
  ENTRY_METHODS(filter_class)   ,
  JS_FS_END
};

JSPropertySpec filter_properties[] = {
  // ro
  JS_PSG("parameters", (js_property<&filter_class, filter_list_parameters>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("description", (js_property<&filter_class, filter_get_description>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("author", (js_property<&filter_class, filter_get_author>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PS_END
};

JS(filter_constructor) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  int idx;
  std::string name;
  FilterInstance *filter_instance = NULL;
  if(argc < 1)
      JS_ERROR("missing argument");

  Context *owner = js_get_owner(cx);
  if (!owner || !js_get_string(cx, argv[0], name))
    return false;

  Filter *filter = owner->filters.search(name.c_str(), &idx);
  
  if(!filter) {
    error("filter not found: %s",name.c_str());
    rval.set(JS::BooleanValue(false));
    return true;
  } else {
    filter_instance = filter->new_instance();
    // fill with class description
    filter_instance->jsclass = &filter_class;
  }

  if(!js_set_private(obj, (void*)filter_instance))
    JS_ERROR("internal error setting private value");

  rval.set(JS::ObjectOrNullValue(obj));
  return true;
}

JS(filter_activate) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  FilterInstance *filter_instance = (FilterInstance *) js_private(obj);
  if(!filter_instance) {
    error("%u:%s:%s :: Filter core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }
  std::lock_guard<Linklist<Parameter>> lock(filter_instance->parameters);
  rval.set(JS::BooleanValue(filter_instance->active));
  if (argc == 1) {
    bool value;
    value = JS::ToBoolean(argv[0]);
    filter_instance->active = value;
  }
  return true;
}


JS(filter_set_parameter) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  int idx;
  std::string name = "(index)";
  Parameter *param;
  double val[3];

  
  if(argc < 2)
    JS_ERROR("missing arguments: name, values");


  FilterInstance *filter_instance = (FilterInstance*)js_private(obj);
  if(!filter_instance) {
    error("%u:%s:%s :: Filter core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }
  
  std::lock_guard<Linklist<Parameter>> lock(filter_instance->parameters);
  if ((argv[0]).isNumber()) {
    if (!js_get_int(cx, argv[0], idx))
      return false;
    param = filter_instance->parameters.pick(idx);
  } else {
    if (!js_get_string(cx, argv[0], name))
      return false;
    param = filter_instance->parameters.search(name.c_str(), &idx);
  }

  if(!param) { 
    error("parameter %s not found in filter %s", name.c_str(), filter_instance->proto->name);
    return true;
  }
  
  switch(param->type) {
    
  case Parameter::BOOL:
  case Parameter::NUMBER:
    {
      if(!JS::ToNumber(cx, argv[1], &val[0])) {
        error("set parameter called with an invalid value for filter %s",
	      filter_instance->proto->name);
        break;
      }
      func("javascript %s->%s to [%.5f]",
	   filter_instance->proto->name, param->name, val[0]);
      //  filter_instance->proto->set_parameter_value( filter_instance->instance, &val, it->second );
      
      if (param->type == Parameter::BOOL) {
        bool enabled = val[0] != 0.0;
        filter_instance->set_parameter_value(idx, &enabled);
      } else {
        filter_instance->set_parameter_value(idx, &val[0]);
      }
      break; 
    }
  case Parameter::POSITION:
    JS_CHECK_ARGC(3);
    if(!JS::ToNumber(cx, argv[1], &val[0])) {
      error("set parameter called with an invalid value for filter %s",
	    filter_instance->proto->name);
      break;
    }
    if(!JS::ToNumber(cx, argv[2], &val[1])) {
      error("set parameter called with an invalid value for filter %s",
	    filter_instance->proto->name);
      break;
    }
    func("javascript %s->%s to x[%.1f] y[%.1f]",
	 filter_instance->proto->name, param->name, val[0], val[1]);
    //  filter_instance->proto->set_parameter_value( filter_instance->instance, &val, it->second );
    
    filter_instance->set_parameter_value(idx, &val[0]);
    break; 
    
  default:
    error("parameter of unknown type: %s->%s", filter_instance->proto->name, param->name);
    break;
  }
  return true;

}

JSP(filter_list_parameters) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS::RootedObject arr(cx), otmp(cx);
  JSString *str;
  JS::RootedValue val(cx);

  arr = JS::NewArrayObject(cx, 0); //create void array
  if(!arr) {
    return false;
  }

  FilterInstance *filter_instance = (FilterInstance*)js_private(obj);
  if(!filter_instance) {
    error("%u:%s:%s :: Layer core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  // take the prototype (descriptive) and create an array
  Parameter *parm = (Parameter *)filter_instance->parameters.begin();
  int c = 0;
  while(parm) {
    otmp = js_new_wrapper(cx, &parameter_class);
    if (!otmp || !js_set_private(otmp, parm))
      return false;
    parm->jsclass = &parameter_class;
    val = JS::ObjectOrNullValue(otmp);
    if (!JS_SetElement(cx, arr, c, val))
      return false;
    c++;
    parm = (Parameter*)parm->next;
  }

  vp.set(JS::ObjectOrNullValue( arr ));
  return true;
}

JSP(filter_get_description) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JSString *str;


  FilterInstance *instance = (FilterInstance *)js_private(obj);
  if(!instance) {
    error("%u:%s:%s :: Filter core data is NULL", __LINE__, __FILE__, __FUNCTION__);
    return false;
  }

  str = JS_NewStringCopyZ(cx, instance->proto->description());
  if (!str) return false;
  vp.set(JS::StringValue(str));
  
  return true;
}

JSP(filter_get_author) {
  func("%u:%s:%s", __LINE__, __FILE__, __FUNCTION__);

  JSString *str;


  FilterInstance *instance = (FilterInstance *)js_private(obj);
  if(!instance) {
    error("%u:%s:%s :: Filter core data is NULL", __LINE__, __FILE__, __FUNCTION__);
    return false;
  }

  str = JS_NewStringCopyZ(cx, instance->proto->author());
  if (!str) return false;
  vp.set(JS::StringValue(str));
  
  return true;
}

////////////////////////////////////
/// TODO:
// see filter.h and filter.cpp
// methods to be implemented:
// set/get parameter value
// list parameters (return an array)
// description and info
// activate and deactivate filter
