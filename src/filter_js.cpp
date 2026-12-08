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
#include <filter_instance.h>
#include <frei0r_freej.h>
#include <jsparser.h>
#include "editor/project.h"
#include "engine/frame_storage.h"
#include "engine/surface_lock.h"
#include "script_thread.h"
#include <js/JSON.h>
#include <cmath>
#include <cstring>
#include <unordered_map>


DECLARE_CLASS("Filter", filter_class);

namespace {
struct PictureOperation {
  freej_edit::Effect effect;
  std::unique_ptr<FilterInstance> instance;
  unsigned arity=0,width=0,height=0;
  bool disposed=false;
  std::weak_ptr<void> lifetime;
};
void picture_finalize(JS::GCContext *,JSObject *object) {
  delete JS::GetMaybePtrFromReservedSlot<PictureOperation>(object,0);
}
const JSClassOps picture_ops={nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,picture_finalize,nullptr,nullptr,nullptr};
const JSClass picture_class={"PictureOperation",JSCLASS_HAS_RESERVED_SLOTS(2),&picture_ops};
using PictureFrame=freej_engine::Frame;

PictureOperation *operation(JS::Value value) {
  return value.isObject() && JS::GetClass(&value.toObject())==&picture_class ?
    JS::GetMaybePtrFromReservedSlot<PictureOperation>(&value.toObject(),0):nullptr;
}
[[noreturn]] void picture_error(const std::string &message) {
  throw freej_edit::Error("invalid_request","/picture",message);
}
template<class Work> bool picture_call(JSContext *cx,Work work) {
  try {return work();}
  catch(const std::bad_alloc &) {JS_ReportOutOfMemory(cx);return false;}
  catch(const std::exception &e) {JS_ReportErrorUTF8(cx,"%s",e.what());return false;}
}
bool picture_json(JSContext *cx,const freej_edit::Json &value,JS::MutableHandleValue result) {
  auto text=value.dump();
  JS::RootedString json(cx,js_new_utf8_string(cx,text.data(),text.size()));
  return json && JS_ParseJSON(cx,json,result);
}
void check_picture_input(JSContext *cx,JS::Value value) {
  if(auto *node=operation(value)) {
    if(node->disposed || node->lifetime.expired()) picture_error("disposed picture operation; create a new node to re-enter");
    return;
  }
  if(auto *layer=static_cast<Layer *>(js_get_native(cx,value,&layer_class))) {
    std::lock_guard<Layer> lock(*layer);
    if(!layer->screen || !layer->opened) picture_error("detached layer input");
    return;
  }
  if(auto *screen=static_cast<ViewPort *>(js_get_native(cx,value,&screen_class))) {
    if(!screen->initialized) picture_error("uninitialized screen input");
    return;
  }
  picture_error("expected a live layer, picture result or initialized screen");
}
// JS traversal stays on the owning thread. Native surface work runs on the host.
// One evaluation memoizes shared nodes so a temporal placement ticks only once.
std::shared_ptr<PictureFrame> picture_evaluate(JSContext *cx,JS::HandleValue value,double seconds,
    std::unordered_map<const void *,std::shared_ptr<PictureFrame>> &cache,unsigned depth=0) {
  if(depth>64) picture_error("picture graph exceeds 64 operations");
  check_picture_input(cx,value);
  // Native identities remain stable across a moving JS collection and also
  // coalesce different wrappers for the same source.
  const void *key=operation(value);
  if(!key) key=js_get_native(cx,value,&layer_class);
  if(!key) key=js_get_native(cx,value,&screen_class);
  if(auto found=cache.find(key);found!=cache.end()) return found->second;
  auto out=std::make_shared<PictureFrame>();
  if(auto *node=operation(value)) {
    JS::RootedObject inputs(cx,&JS::GetReservedSlot(&value.toObject(),1).toObject());
    std::vector<std::shared_ptr<PictureFrame>> frames;
    std::vector<Frei0rFrame> native;
    for(unsigned n=0;n<node->arity;++n) {
      JS::RootedValue input(cx);
      if(!JS_GetElement(cx,inputs,n,&input)) return {};
      auto frame=picture_evaluate(cx,input,seconds,cache,depth+1);
      if(!frame) return {};
      frames.push_back(frame);
      native.push_back({frame->pixels.data(),frame->layout.width,frame->layout.height});
    }
    const auto layout=frames.front()->layout;
    for(const auto &frame:frames) if(frame->layout.width!=layout.width || frame->layout.height!=layout.height)
      picture_error("picture inputs must have identical geometry");
    if(!node->instance || node->width!=layout.width || node->height!=layout.height) {
      auto instance=freej_edit::effect_instance(node->effect,layout.width,layout.height);
      if(!instance) picture_error("plugin construction failed; geometry must be 8..2048 and a multiple of 8");
      node->instance=std::move(instance);node->width=layout.width;node->height=layout.height;
    }
    freej_edit::effect_parameters(node->effect,*node->instance,{});
    auto *pixels=node->instance->process_frames_at(seconds,native.data(),native.size());
    if(!pixels) picture_error("native frame dispatch failed for "+node->effect.plugin);
    out->layout=layout;out->pixels.assign(pixels,pixels+size_t(layout.width)*layout.height);
  } else if(auto *layer=static_cast<Layer *>(js_get_native(cx,value,&layer_class))) {
    std::lock_guard<Layer> lock(*layer);
    auto frame=freej_engine::FrameAccess::layer(*layer);
    if(!frame) picture_error("layer has no published frame; start it and allow one source tick");
    *out=*frame;
    // Live layers use FreeJ's rchan/gchan/bchan/achan byte layout.
    auto *bytes=reinterpret_cast<unsigned char *>(out->pixels.data());
    for(size_t n=0;n<out->pixels.size();++n) {
      unsigned char bgra[]={bytes[n*4+bchan],bytes[n*4+gchan],bytes[n*4+rchan],bytes[n*4+achan]};
      std::memcpy(bytes+n*4,bgra,4);
    }
  } else {
    auto *screen=static_cast<ViewPort *>(js_get_native(cx,value,&screen_class));
    script_thread::on_host([&] {
      screen->clear();
      {
        const freej_engine::SurfaceLock display(*screen);
        if(!display || !screen->get_surface()) picture_error("screen has no accessible CPU surface");
        // Some viewports inherit a no-op clear(). Start the ordinary stack
        // from blank pixels so an earlier Picture sample cannot feed back.
        auto *pixels=static_cast<unsigned char *>(screen->get_surface());
        for(unsigned y=0;y<screen->geo.h;++y)
          std::memset(pixels+y*screen->geo.bytewidth,0,size_t(screen->geo.w)*4);
      }
      screen->blit_layers(false);
      const freej_engine::SurfaceLock display(*screen);
      if(!display) picture_error("cannot lock screen input");
      out->layout={screen->geo.w,screen->geo.h,size_t(screen->geo.w)*4,freej_engine::FrameFormat::bgra32};
      out->pixels.resize(size_t(screen->geo.w)*screen->geo.h);
      auto *source=static_cast<unsigned char *>(screen->get_surface());
      auto *dest=reinterpret_cast<unsigned char *>(out->pixels.data());
      for(unsigned y=0;y<screen->geo.h;++y) for(unsigned x=0;x<screen->geo.w;++x) {
        auto *pixel=source+y*screen->geo.bytewidth+x*4;auto *target=dest+(y*screen->geo.w+x)*4;
        target[0]=pixel[bchan];target[1]=pixel[gchan];target[2]=pixel[rchan];target[3]=pixel[achan];
      }
    });
  }
  out->layout.format=freej_engine::FrameFormat::bgra32;
  cache.emplace(key,out);return out;
}
}

JS(picture_catalog) {
  return picture_call(cx,[&] {return picture_json(cx,freej_edit::edit_capabilities(),rval);});
}
JS(picture_create) {
  JS_CHECK_ARGC(3);
  return picture_call(cx,[&] {
    std::string id,parameters;
    if(!js_get_string(cx,argv[0],id) || !js_get_string(cx,argv[1],parameters)) return false;
    if(!argv[2].isObject()) picture_error("expected explicit ordered inputs array");
    JS::RootedObject source(cx,&argv[2].toObject());bool array=false;uint32_t count=0;
    if(!JS::IsArrayObject(cx,source,&array) || !array || !JS::GetArrayLength(cx,source,&count))
      picture_error("expected explicit ordered inputs array");
    if(count<1 || count>3) picture_error("wrong arity: expected one to three inputs");
    auto node=std::make_unique<PictureOperation>();
    auto *execution=js_execution(cx);if(!execution) picture_error("picture requires an active show");
    node->lifetime=execution->picture_lifetime();
    node->effect=freej_edit::script_effect(id,freej_edit::Json::parse(parameters),count);node->arity=count;
    JS::RootedObject inputs(cx,JS::NewArrayObject(cx,count));
    if(!inputs) return false;
    for(uint32_t n=0;n<count;++n) {
      JS::RootedValue input(cx);
      if(!JS_GetElement(cx,source,n,&input)) return false;
      check_picture_input(cx,input);
      if(!JS_SetElement(cx,inputs,n,input)) return false;
    }
    JS::RootedObject result(cx,JS_NewObject(cx,&picture_class));
    if(!result) return false;
    JS::SetReservedSlot(result,0,JS::PrivateValue(node.release()));
    JS::SetReservedSlot(result,1,JS::ObjectValue(*inputs));
    rval.setObject(*result);return true;
  });
}
JS(picture_update) {
  JS_CHECK_ARGC(2);
  return picture_call(cx,[&] {
    auto *node=operation(argv[0]);
    if(!node) picture_error("expected picture operation");
    if(argv[1].isNull()) {
      node->instance.reset();node->disposed=true;
      JS::SetReservedSlot(&argv[0].toObject(),1,JS::UndefinedValue());return true;
    }
    if(node->disposed) picture_error("disposed picture operation; create a new node to re-enter");
    if(argv[1].isUndefined()) {node->instance.reset();return true;}
    std::string parameters;if(!js_get_string(cx,argv[1],parameters)) return false;
    auto old=node->effect.parameters;
    freej_edit::script_parameters(node->effect,freej_edit::Json::parse(parameters));
    // Omitted overrides return to descriptor defaults rather than stale values.
    for(const auto &[id,control]:old) if(!node->effect.parameters.count(id)) {node->instance.reset();break;}
    return true;
  });
}
JS(picture_sample) {
  JS_CHECK_ARGC(2);
  return picture_call(cx,[&] {
    double seconds;if(!js_get_double(cx,argv[1],seconds)) return false;
    if(!std::isfinite(seconds) || seconds<0) picture_error("clock must be finite nonnegative seconds");
    std::unordered_map<const void *,std::shared_ptr<PictureFrame>> cache;
    auto frame=picture_evaluate(cx,argv[0],seconds,cache);if(!frame) return false;
    if(argc>2 && !argv[2].isUndefined()) {
      auto *screen=static_cast<ViewPort *>(js_get_native(cx,argv[2],&screen_class));
      if(!screen || !screen->initialized) picture_error("expected initialized output screen");
      auto pixels=frame->pixels;auto *bytes=reinterpret_cast<unsigned char *>(pixels.data());
      for(size_t n=0;n<pixels.size();++n) {
        unsigned char bgra[4];std::memcpy(bgra,bytes+n*4,4);
        bytes[n*4+bchan]=bgra[0];bytes[n*4+gchan]=bgra[1];bytes[n*4+rchan]=bgra[2];bytes[n*4+achan]=bgra[3];
      }
      auto *node=operation(argv[0]);
      bool ok=false;script_thread::on_host([&] {
        ok=screen->picture_frame(std::move(pixels),frame->layout.width,frame->layout.height,node,
          node ? node->lifetime:std::weak_ptr<void>{});
        if(ok) screen->blit_layers();
      });
      if(!ok) picture_error("output screen geometry differs from picture");
      rval.setBoolean(true);return true;
    }
    freej_edit::Json::Array pixels;for(auto pixel:frame->pixels) pixels.emplace_back(std::int64_t(pixel));
    return picture_json(cx,freej_edit::Json::Object{{"width",int(frame->layout.width)},
      {"height",int(frame->layout.height)},{"pixels",std::move(pixels)}},rval);
  });
}
JS(picture_clear) {
  JS_CHECK_ARGC(1);
  auto *screen=static_cast<ViewPort *>(js_get_native(cx,argv[0],&screen_class));
  if(!screen) JS_ERROR("expected initialized output screen");
  auto *node=argc>1 ? operation(argv[1]):nullptr;
  script_thread::on_host([&] {
    if(node) screen->clear_picture_frame(node);
    else screen->picture_frame({},0,0);
  });return true;
}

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
