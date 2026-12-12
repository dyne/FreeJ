#include "blender_layer_js.h"
#include <blender_layer.h>
#include <callbacks_js.h>
#include <factory.h>
#include <cmath>
#include <new>

using namespace freej::blender;
namespace {
template<BindingMethod method> JS(guard) {
    try { return method(cx,obj,argc,argv,rval); }
    catch(const std::bad_alloc&) { JS_ReportOutOfMemory(cx); return false; }
    catch(const std::exception& e) { JS_ReportErrorUTF8(cx,"BlenderLayer: %s",e.what()); return false; }
}
bool failure(JSContext* cx, BlenderLayer& layer) {
    JS_ReportErrorUTF8(cx,"BlenderLayer: %s",layer.lastError().c_str()); return false;
}
bool require_open(JSContext* cx, BlenderLayer& layer) {
    if(layer.opened) return true;
    JS_ReportErrorASCII(cx,"BlenderLayer is closed; open a supported embedded GLB first"); return false;
}
std::string key(Handle id) {
    return "@"+std::to_string(id.generation)+":"+std::to_string(id.index)+":"+
        (id.kind==Handle::Kind::part?"part":"clip");
}
bool typed_token(const std::string& value) {
    if(value.empty()||value[0]!='@')return false;
    size_t cursor=1;
    for(unsigned field=0;field<2;++field) {
        const auto begin=cursor;
        while(cursor<value.size()&&value[cursor]>='0'&&value[cursor]<='9')++cursor;
        if(cursor==begin||cursor==value.size()||value[cursor++]!=':')return false;
    }
    return value.compare(cursor,std::string::npos,"part")==0||value.compare(cursor,std::string::npos,"clip")==0;
}
bool string_property(JSContext* cx,JS::HandleObject obj,const char* name,const std::string& text) {
    JS::RootedString string(cx,js_new_utf8_string(cx,text.data(),text.size()));
    if(!string) return false;
    JS::RootedValue value(cx,JS::StringValue(string));
    return JS_DefineProperty(cx,obj,name,value,JSPROP_ENUMERATE);
}
bool number_property(JSContext* cx,JS::HandleObject obj,const char* name,double number) {
    JS::RootedValue value(cx,JS::DoubleValue(number));
    return JS_DefineProperty(cx,obj,name,value,JSPROP_ENUMERATE);
}
struct Item { Handle id; std::string name; double duration{}; };
enum class Inventory { parts, clips, cameras };
std::vector<Item> inventory(BlenderLayer& layer,Inventory which) {
    std::vector<Item> result;
    if(which==Inventory::parts) for(auto& p:layer.parts()) result.push_back({p.id,p.name});
    if(which==Inventory::clips) for(auto& c:layer.clips()) result.push_back({c.id,c.name,c.duration});
    if(which==Inventory::cameras) {
        const auto parts=layer.parts();
        for(auto& c:layer.cameras()) for(auto& p:parts) if(p.id==c.node) result.push_back({c.node,p.name});
    }
    return result;
}
bool lookup(JSContext* cx,BlenderLayer& layer,JS::HandleValue value,Inventory which,Handle& id) {
    if(!require_open(cx,layer)) return false;
    std::string name;
    if(!js_get_string(cx,value,name)) return false;
    const auto items=inventory(layer,which);
    for(auto& item:items) if(key(item.id)==name) {id=item.id;return true;}
    // Reserve our typed ID grammar. An old ID must never become an author
    // name after reopening a scene; ID-shaped names use fresh inventory IDs.
    if(typed_token(name)) {
        JS_ReportErrorUTF8(cx,"BlenderLayer: invalid or stale handle: %s",name.c_str());return false;
    }
    std::vector<Handle> matches;
    for(auto& item:items) if(item.name==name) matches.push_back(item.id);
    if(matches.size()==1) {id=matches[0];return true;}
    std::string message=matches.empty()?"missing name or stale handle: ":"ambiguous name: ";
    message+=name;
    for(auto candidate:matches) message+=" "+key(candidate);
    JS_ReportErrorUTF8(cx,"BlenderLayer: %s",message.c_str());return false;
}
JS(construct) {
    if(!js_get_owner(cx)) return false;
    JS_CHECK_ARGC(2);
    double w,h;
    if(!js_get_double(cx,argv[0],w)||!js_get_double(cx,argv[1],h)) return false;
    if(!std::isfinite(w)||!std::isfinite(h)||w<1||h<1||w>8192||h>8192||w!=std::floor(w)||h!=std::floor(h))
        JS_ERROR("BlenderLayer dimensions must be integers in 1..8192");
    std::unique_ptr<Layer> layer(Factory<Layer>::new_instance("BlenderLayer"));
    auto* native=dynamic_cast<BlenderLayer*>(layer.get());
    if(!native||!native->init(static_cast<int>(w),static_cast<int>(h))) JS_ERROR("cannot initialize BlenderLayer dimensions");
    js_set_private(obj,native);
    return js_own_layer(cx,obj,layer.release());
}
JS(open) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(1);
    std::string path;if(!js_get_string(cx,argv[0],path)) return false;
    if(path.find('\0')!=std::string::npos) JS_ERROR("GLB path contains a null character");
    if(!lay->open(path.c_str())) return failure(cx,*lay);
    rval.setBoolean(true);return true;
}
JS(close) { GET_LAYER(BlenderLayer);lay->close();return true; }
template<Inventory which> JS(list) {
    GET_LAYER(BlenderLayer);if(!require_open(cx,*lay)) return false;
    JS::RootedObject array(cx,JS::NewArrayObject(cx,0));if(!array) return false;
    unsigned index=0;
    for(auto& item:inventory(*lay,which)) {
        JS::RootedObject row(cx,JS_NewPlainObject(cx));if(!row) return false;
        if(!string_property(cx,row,"id",key(item.id))||!string_property(cx,row,"name",item.name)||
           !number_property(cx,row,"index",item.id.index)) return false;
        if constexpr(which==Inventory::clips) if(!number_property(cx,row,"duration",item.duration)) return false;
        JS::RootedValue value(cx,JS::ObjectValue(*row));
        if(!JS_SetElement(cx,array,index++,value)) return false;
    }
    rval.setObject(*array);return true;
}
JS(select_clip) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(1);Handle id;
    if(!lookup(cx,*lay,argv[0],Inventory::clips,id)) return false;
    if(!lay->selectClip(id)) return failure(cx,*lay);
    rval.setBoolean(true);return true;
}
JS(select_camera) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(1);std::optional<Handle> selected;
    if(!require_open(cx,*lay)) return false;
    if(!argv[0].isNull()) {Handle id;if(!lookup(cx,*lay,argv[0],Inventory::cameras,id))return false;selected=id;}
    if(!lay->selectCamera(selected)) return failure(cx,*lay);
    rval.setBoolean(true);return true;
}
JS(seek) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(1);double time;
    if(!require_open(cx,*lay)||!js_get_double(cx,argv[0],time))return false;
    if(!lay->seek(time))return failure(cx,*lay);
    rval.setBoolean(true);return true;
}
JS(play) {GET_LAYER(BlenderLayer);if(!require_open(cx,*lay))return false;lay->play();return true;}
JS(pause) {GET_LAYER(BlenderLayer);if(!require_open(cx,*lay))return false;lay->pause();return true;}
JS(loop) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(1);if(!require_open(cx,*lay))return false;
    if(!argv[0].isBoolean())JS_ERROR("setLoop requires a boolean");
    lay->setLoop(argv[0].toBoolean());return true;
}
bool read_axes(JSContext* cx,JS::HandleObject object,const char* name,std::array<std::optional<double>,3>& axes) {
    JS::RootedValue value(cx);if(!JS_GetProperty(cx,object,name,&value))return false;
    if(value.isUndefined())return true;
    bool array=false;if(!JS::IsArrayObject(cx,value,&array))return false;
    if(!array) {JS_ReportErrorASCII(cx,"part axes require an array of three numbers or nulls");return false;}
    JS::RootedObject values(cx,&value.toObject());uint32_t length;
    if(!JS::GetArrayLength(cx,values,&length))return false;
    if(length!=3) {JS_ReportErrorASCII(cx,"part axes require exactly three values");return false;}
    for(unsigned i=0;i<3;++i) {
        if(!JS_GetElement(cx,values,i,&value))return false;
        if(value.isNull())continue;
        double number;if(!js_get_double(cx,value,number))return false;axes[i]=number;
    }
    return true;
}
JS(set_part) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(2);Handle id;
    if(!lookup(cx,*lay,argv[0],Inventory::parts,id))return false;
    if(!argv[1].isObject())JS_ERROR("setPart requires a controls object");
    JS::RootedObject controls(cx,&argv[1].toObject());PartControls result;
    if(!read_axes(cx,controls,"position",result.position)||!read_axes(cx,controls,"rotation",result.rotation)||
       !read_axes(cx,controls,"scale",result.scale))return false;
    JS::RootedValue visible(cx);if(!JS_GetProperty(cx,controls,"visible",&visible))return false;
    if(!visible.isUndefined()&&!visible.isNull()) {
        if(!visible.isBoolean())JS_ERROR("visible requires boolean or null");result.visible=visible.toBoolean();
    }
    if(!lay->setControls(id,result))return failure(cx,*lay);
    rval.setBoolean(true);return true;
}
bool write_axes(JSContext* cx,JS::HandleObject object,const char* name,const std::array<std::optional<double>,3>& axes) {
    JS::RootedObject array(cx,JS::NewArrayObject(cx,3));if(!array)return false;
    for(unsigned i=0;i<3;++i) {JS::RootedValue value(cx,axes[i]?JS::DoubleValue(*axes[i]):JS::NullValue());if(!JS_SetElement(cx,array,i,value))return false;}
    JS::RootedValue value(cx,JS::ObjectValue(*array));return JS_DefineProperty(cx,object,name,value,JSPROP_ENUMERATE);
}
JS(get_part) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(1);Handle id;
    if(!lookup(cx,*lay,argv[0],Inventory::parts,id))return false;
    const auto controls=lay->controls(id);if(!controls)JS_ERROR("invalid or stale part handle");
    JS::RootedObject result(cx,JS_NewPlainObject(cx));if(!result)return false;
    if(!write_axes(cx,result,"position",controls->position)||!write_axes(cx,result,"rotation",controls->rotation)||
       !write_axes(cx,result,"scale",controls->scale))return false;
    JS::RootedValue visible(cx,controls->visible?JS::BooleanValue(*controls->visible):JS::NullValue());
    if(!JS_DefineProperty(cx,result,"visible",visible,JSPROP_ENUMERATE))return false;
    rval.setObject(*result);return true;
}
JS(clear_part) {
    GET_LAYER(BlenderLayer);JS_CHECK_ARGC(1);Handle id;
    if(!lookup(cx,*lay,argv[0],Inventory::parts,id))return false;
    if(!lay->clearControls(id))return failure(cx,*lay);rval.setBoolean(true);return true;
}
JSP(playing) {GET_LAYER(BlenderLayer);vp.setBoolean(lay->playing());return true;}
JSP(seconds) {GET_LAYER(BlenderLayer);vp.setNumber(lay->playhead());return true;}
JSP(frame_seconds) {GET_LAYER(BlenderLayer);vp.setNumber(lay->frameInfo().seconds);return true;}
#define METHOD(name, function, count) JS_FN(name,(js_method<guard<function>, &blender_layer_class>),count,0)
JSFunctionSpec methods[]={
    METHOD("open",open,1),METHOD("close",close,0),METHOD("parts",list<Inventory::parts>,0),
    METHOD("clips",list<Inventory::clips>,0),METHOD("cameras",list<Inventory::cameras>,0),
    METHOD("selectClip",select_clip,1),METHOD("selectCamera",select_camera,1),
    METHOD("seek",seek,1),METHOD("sample",seek,1),METHOD("play",play,0),METHOD("pause",pause,0),
    METHOD("setLoop",loop,1),METHOD("setPart",set_part,2),METHOD("getPart",get_part,1),METHOD("clearPart",clear_part,1),JS_FS_END
};
JSPropertySpec properties[]={
    JS_PSG("playing",(js_property<&blender_layer_class,playing>),JSPROP_ENUMERATE),
    JS_PSG("seconds",(js_property<&blender_layer_class,seconds>),JSPROP_ENUMERATE),
    JS_PSG("frameSeconds",(js_property<&blender_layer_class,frame_seconds>),JSPROP_ENUMERATE),JS_PS_END
};
}
JSClass blender_layer_class={"BlenderLayer",JSCLASS_HAS_RESERVED_SLOTS(1),&freej_wrapper_ops};
bool register_blender_layer_js(JSContext* cx,JS::HandleObject global,JS::HandleObject parent) {
    return JS_InitClass(cx,global,&blender_layer_class,parent,"BlenderLayer",
        js_construct<&blender_layer_class,guard<construct>>,2,properties,methods,nullptr,nullptr)!=nullptr;
}
