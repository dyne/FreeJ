#include "render.h"
#include "beat_control.h"
#include "limiter.h"
#include "frei0r_evaluation.h"
#include "play_progress.h"
#include <config.h>
#include <filter_instance.h>
#include <frei0r_freej.h>
#include <plugger.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <set>
#ifdef FREEJ_FREI0R_BUNDLED
#include <frei0r/bundle.h>
#include <frei0r-inventory.h>
#endif

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &f,const std::string &m) {throw Error("invalid_request",f,m);}
void fields(const Json &v,const std::string &f,std::initializer_list<const char *> keys,
    std::initializer_list<const char *> optional={}) {
  auto o=std::get_if<Json::Object>(&v.value);if(!o) bad(f,"expected object");
  for(auto &[key,value]:*o) if(std::none_of(keys.begin(),keys.end(),[&](auto k){return key==k;}) &&
      std::none_of(optional.begin(),optional.end(),[&](auto k){return key==k;})) bad(f+"/"+key,"unknown field");
  for(auto k:keys) if(!v.has(k)) bad(f+"/"+k,"required field is missing");
}
std::string str(const Json &v,const std::string &f) {
  auto s=std::get_if<std::string>(&v.value);if(!s || s->empty() || s->find('\0')!=std::string::npos) bad(f,"expected nonempty string without NUL");return *s;
}
double real(const Json &v,const std::string &f,double low,double high) {
  double n;
  if(auto d=std::get_if<double>(&v.value)) n=*d;
  else if(auto i=std::get_if<std::int64_t>(&v.value)) n=double(*i);
  else {bad(f,"expected number");}
  if(!std::isfinite(n) || n<low || high<n) bad(f,"number outside supported domain");return n;
}
bool boolean(const Json &v,const std::string &f) {
  auto b=std::get_if<bool>(&v.value);if(!b) bad(f,"expected boolean");return *b;
}
Rational time(const Json &v,const std::string &f) {
  fields(v,f,{"num","den"});
  auto n=std::get_if<std::int64_t>(&v.at("num").value),d=std::get_if<std::int64_t>(&v.at("den").value);
  if(!n || !d || *n<0 || *d<1) bad(f,"expected nonnegative rational time");return {*n,*d};
}
std::string hash_file(const std::string &path) {
  std::ifstream in(path,std::ios::binary);if(!in) throw Error("unavailable_capability","/effects","cannot identify effect build: "+path);
  in.seekg(0,std::ios::end);auto count=in.tellg();
  if(count<0 || count>256*1024*1024) throw Error("unavailable_capability","/effects","effect build exceeds identity limit");
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count));in.seekg(0);
  if(!in.read(reinterpret_cast<char *>(bytes.data()),bytes.size())) throw Error("unavailable_capability","/effects","cannot read complete effect build");
  return digest_bytes(bytes.data(),bytes.size());
}
void typed(const Json &v,const std::string &type,const std::string &f,double low=0,double high=1) {
  if(type=="number") {(void)real(v,f,low,high);return;}
  if(type=="boolean") {(void)boolean(v,f);return;}
  if(type=="string") {
    auto text=std::get_if<std::string>(&v.value);
    if(!text || text->find('\0')!=std::string::npos || text->size()>1024*1024)
      bad(f,"expected string without NUL, at most 1048576 UTF-8 bytes");
    return;
  }
  if(type=="color" || type=="position") {
    auto a=std::get_if<Json::Array>(&v.value);const std::size_t count=type=="color" ? 3:2;
    if(!a || a->size()!=count) bad(f,"expected normalized component array");
    for(auto &c:*a) (void)real(c,f,0,1);return;
  }
  throw Error("unavailable_capability",f,"unknown native parameter type");
}
Automation automation(const Json &v,const std::string &type,const std::string &f,double low=0,double high=1) {
  fields(v,f,{"value","interpolation","keys"});Automation a;
  a.value=v.at("value");typed(a.value,type,f+"/value",low,high);
  a.interpolation=str(v.at("interpolation"),f+"/interpolation");
  if(a.interpolation!="hold" && a.interpolation!="linear" && a.interpolation!="ease-in-out") bad(f+"/interpolation","expected hold, linear or ease-in-out");
  if(a.interpolation!="hold" && type!="number") bad(f+"/interpolation","only numeric controls permit interpolation between keys");
  auto keys=std::get_if<Json::Array>(&v.at("keys").value);if(!keys || keys->size()>4096) bad(f+"/keys","expected at most 4096 keyframes");
  for(std::size_t i=0;i<keys->size();++i) {
    auto field=f+"/keys/"+std::to_string(i);const auto &key=(*keys)[i];fields(key,field,{"at","value"});
    AutomationKey k{time(key.at("at"),field+"/at"),key.at("value")};typed(k.value,type,field+"/value",low,high);
    if(!a.keys.empty() && !(a.keys.back().at<k.at)) bad(field+"/at","keyframes must have strictly increasing times");
    a.keys.push_back(std::move(k));
  }
  return a;
}
Json evaluated(const Automation &a,Rational t) {
  if (a.beat) return a.beat->at(t).value;
  auto next=std::upper_bound(a.keys.begin(),a.keys.end(),t,[](auto time,const auto &key){return time<key.at;});
  if(next==a.keys.begin()) return a.value;
  auto previous=next-1;
  if(next==a.keys.end() || a.interpolation=="hold") return previous->value;
  auto elapsed=t-previous->at,span=next->at-previous->at;
  auto ratio=elapsed*Rational(span.den,span.num);
  auto first=real(previous->value,"/control",-1e9,1e9),last=real(next->value,"/control",-1e9,1e9);
  double progress=double(ratio.num)/ratio.den;
  if (a.interpolation=="ease-in-out") progress=progress*progress*(3-2*progress);
  return first+(last-first)*progress;
}
Json read_parameter(FilterInstance &instance,int index) {
  auto p=instance.parameters.pick(index);
  if(!p || !instance.get_parameter(index)) return nullptr;
  if(p->type==Parameter::BOOL) return *static_cast<bool *>(p->get());
  if(p->type==Parameter::STRING) return static_cast<char *>(p->get());
  auto values=static_cast<double *>(p->get());
  if(p->type==Parameter::NUMBER) return values[0];
  Json::Array out;for(int n=0;n<(p->type==Parameter::COLOR ? 3:2);++n) out.emplace_back(values[n]);return out;
}
void set_parameter(FilterInstance &instance,int index,const Json &v) {
  auto p=instance.parameters.pick(index);bool ok=false;
  if(p->type==Parameter::BOOL) {bool b=std::get<bool>(v.value);ok=instance.set_parameter_value(index,p->type,&b);}
  else if(p->type==Parameter::NUMBER) {double d=real(v,"/effects",0,1);ok=instance.set_parameter_value(index,p->type,&d);}
  else if(p->type==Parameter::STRING) {ok=instance.set_parameter_value(index,p->type,std::get<std::string>(v.value).c_str());}
  else {
    double values[3]{};auto &a=std::get<Json::Array>(v.value);
    for(std::size_t n=0;n<a.size();++n) values[n]=real(a[n],"/effects",0,1);
    ok=instance.set_parameter_value(index,p->type,values);
  }
  if(!ok) throw Error("unavailable_capability","/effects","native parameter setter rejected a validated value");
  p->changed=false;
}
std::unique_ptr<FilterInstance> instance(const std::shared_ptr<Filter> &prototype,unsigned w,unsigned h) {
  auto result=std::make_unique<FilterInstance>(prototype.get());
  if(!result->prepare_frame(w,h)) return nullptr;return result;
}
Json parameters(FilterInstance *instance,Freior &prototype) {
  Json::Array out;
  for(int n=0;n<prototype.info.num_params;++n) {
    auto &info=prototype.param_infos[n];auto type=Parameter::type_name(static_cast<Parameter::Type>(info.type));
    bool supported=info.type>=F0R_PARAM_BOOL && info.type<=F0R_PARAM_STRING;
    out.emplace_back(Json::Object{{"id","p"+std::to_string(n+1)},{"index",n+1},{"display_name",info.name},{"type",type},
      {"domain",info.type==F0R_PARAM_STRING ? Json(Json::Object{{"max_bytes",1048576},{"encoding","UTF-8"}}):
        Json(Json::Object{{"min",0},{"max",1},{"components",info.type==F0R_PARAM_COLOR ? 3:info.type==F0R_PARAM_POSITION ? 2:1}})},
      {"default",instance && supported ? read_parameter(*instance,n+1):Json()},
      {"supported",supported},{"interpolation",info.type==F0R_PARAM_DOUBLE ? Json(Json::Array{"hold","linear","ease-in-out"}):Json(Json::Array{"hold"})},
      {"unavailable_reason",supported ? Json():Json("unknown native parameter type")}});
  }
  return out;
}
struct CatalogEntry {std::shared_ptr<Filter> prototype;Json description;};
Json evaluation_policy(const std::string &identity) {
#ifdef FREEJ_FREI0R_BUNDLED
  static const Json binding=detail::evaluation_binding(Json::parse(freej_inventory_provenance),
    Json::parse(freej_inventory_manifest),FREEJ_INVENTORY_ARCHIVE_SHA256);
#else
  static const Json binding;
#endif
  return detail::evaluation_policy(identity,binding);
}
std::map<std::string,CatalogEntry> catalog(std::map<std::string,std::string> *failures=nullptr) {
  std::map<std::string,CatalogEntry> out;
#ifdef WITH_FREI0R
  Plugger plugger;
#ifdef FREEJ_FREI0R_BUNDLED
  const auto builtin_build=hash_file("/proc/self/exe");
#endif
  for(auto &[identity,prototype]:plugger.catalog()) {
    auto fr=dynamic_cast<Freior *>(prototype.get());if(!fr) continue;
#ifdef FREEJ_FREI0R_BUNDLED
    auto provider="frei0r.builtin";auto id="builtin:"+identity;auto build=builtin_build;auto plugin_key=identity;
#else
    auto provider="frei0r.directory";auto build=hash_file(identity);auto id="directory:"+build;auto plugin_key=build;
#endif
    // These dimensions/defaults have pixel oracles in the native fixtures.
    // Other bundled plugins may require larger geometry or expensive state.
#ifdef FREEJ_FREI0R_BUNDLED
    auto evaluation=evaluation_policy(identity);
    const bool reviewed=!evaluation.at("implementation_binding").null();
    bool probe=identity=="brightness" || identity=="invert0r" || identity=="onecol0r" || identity=="colortap" ||
               identity=="sleid0r_wipe-left" || identity=="RGB" || identity=="delay0r";
    if(identity!="brightness" && identity!="invert0r" && identity!="onecol0r") probe=probe && reviewed;
    unsigned probe_width=(identity=="colortap" || identity=="delay0r") ? 16:(identity=="sleid0r_wipe-left" || identity=="RGB") ? 32:8;
    unsigned probe_height=probe_width==8 ? 8:16;
#else
    auto evaluation=evaluation_policy(identity);
    bool probe=true; // Preserve the established directory-provider contract.
    unsigned probe_width=8,probe_height=8;
#endif
    auto defaults=probe ? instance(prototype,probe_width,probe_height):nullptr;
    Json description=Json::Object{{"id",id},{"provider_id",provider},{"plugin_id",plugin_key},{"registration",identity},
      {"display_name",fr->info.name},{"author",fr->author()},{"description",fr->description()},
      {"plugin_type",fr->info.plugin_type==F0R_PLUGIN_TYPE_FILTER ? "filter":fr->info.plugin_type==F0R_PLUGIN_TYPE_SOURCE ? "source":
        fr->info.plugin_type==F0R_PLUGIN_TYPE_MIXER2 ? "mixer2":"mixer3"},{"color_model",fr->info.color_model},
      {"plugin_version",Json::Array{fr->info.major_version,fr->info.minor_version}}, {"build_sha256",build},
      // This is adapter/kind eligibility, not proof for every canvas size.
      // load_effects always constructs at the requested geometry below.
      {"render_supported",fr->info.plugin_type==F0R_PLUGIN_TYPE_FILTER && (!probe || bool(defaults)) &&
        std::get<bool>(evaluation.at("saved_render_eligible").value)},
      {"render_support_basis","registered one-input filter; requested canvas must pass construction"},
      {"render_requires_geometry_validation",true},
      {"evaluation",evaluation},
      {"default_geometry",defaults ? Json(Json::Object{{"width",int(probe_width)},{"height",int(probe_height)}}):Json()},
      {"parameters",parameters(defaults.get(),*fr)}};
    out.emplace(id,CatalogEntry{prototype,std::move(description)});
  }
#ifdef FREEJ_FREI0R_BUNDLED
  if(failures) for(std::size_t n=0;n<f0r_bundle_plugin_count();++n) {
    auto d=f0r_bundle_plugin_by_index(n);
    if(d && d->id) failures->emplace(d->id,plugger.registration_failure(d->id));
  }
#endif
#endif
  return out;
}
Json plugin_inventory(const std::map<std::string,CatalogEntry> &registered,const std::map<std::string,std::string> &failures) {
  Json::Array plugins;
  Json bundle;
#ifdef FREEJ_FREI0R_BUNDLED
  auto producer=Json::parse(freej_inventory_plugins);
  std::map<std::string,Json> facts;
  if(!producer.null()) for(auto &row:std::get<Json::Array>(producer.at("plugins").value)) {
    auto id=str(row.at("id"),"/inventory");
    if(!facts.emplace(id,row).second) throw Error("inventory_mismatch","/inventory", "duplicate producer ID: "+id);
  }
  std::set<std::string> seen;
  for(std::size_t n=0;n<f0r_bundle_plugin_count();++n) {
    auto d=f0r_bundle_plugin_by_index(n);
    if(!d || d->descriptor_version!=F0R_PLUGIN_DESCRIPTOR_VERSION || d->descriptor_size<F0R_PLUGIN_DESCRIPTOR_SIZE ||
        !d->id || !*d->id || f0r_bundle_plugin_by_id(d->id)!=d || !seen.insert(d->id).second)
      throw Error("inventory_mismatch","/inventory","invalid or duplicate runtime descriptor at index "+std::to_string(n));
    auto identity=std::string("builtin:")+d->id;
    auto found=registered.find(identity);
    Freior *fr=found==registered.end() ? nullptr:static_cast<Freior *>(found->second.prototype.get());
    auto source=facts.find(d->id);
    if(!producer.null() && source==facts.end()) throw Error("inventory_mismatch","/inventory","runtime ID absent from producer: "+std::string(d->id));
    Json::Object row{{"id",identity},{"canonical_id",d->id},{"provider_id","frei0r.builtin"},
      {"descriptor_index",std::int64_t(n)},{"descriptor_version",int(d->descriptor_version)},
      {"descriptor_size",int(d->descriptor_size)},{"registered",bool(fr)},
      {"registration_failure",fr ? Json():Json(failures.at(d->id))},
      {"display_name",nullptr},{"author",nullptr},{"explanation",nullptr},{"color_model",nullptr},
      {"frei0r_version",nullptr},{"plugin_version",nullptr},{"default_geometry",nullptr},
      {"parameter_count",nullptr},{"parameters_known",false},
      {"callbacks",Json::Object{{"init",bool(d->init)},{"deinit",bool(d->deinit)},{"get_plugin_info",bool(d->get_plugin_info)},
        {"get_param_info",bool(d->get_param_info)},{"construct",bool(d->construct)},{"destruct",bool(d->destruct)},
        {"set_param_value",bool(d->set_param_value)},{"get_param_value",bool(d->get_param_value)},
        {"update",bool(d->update)},{"update2",bool(d->update2)}}}};
    Json::Array controls;
    int kind=fr ? fr->info.plugin_type:-1;
    if(fr) {
      row["parameter_count"]=fr->info.num_params;row["parameters_known"]=true;
      row["display_name"]=fr->info.name;row["author"]=fr->info.author;row["explanation"]=fr->info.explanation;
      row["color_model"]=fr->info.color_model;row["frei0r_version"]=fr->info.frei0r_version;
      row["plugin_version"]=Json::Array{fr->info.major_version,fr->info.minor_version};
      auto &legacy=found->second.description;
      for(int p=0;p<fr->info.num_params;++p) {
        auto &info=fr->param_infos[p];auto control=std::get<Json::Object>(std::get<Json::Array>(legacy.at("parameters").value)[p].value);
        control["abi_index"]=p;control["abi_type"]=info.type;control["explanation"]=info.explanation;
        control["default_verified"]=!control.at("default").null();
        control["default_unknown_reason"]=control.at("default").null() ? Json("no verified safe discovery geometry"):Json();
        controls.emplace_back(std::move(control));
      }
      row["default_geometry"]=legacy.at("default_geometry");
    } else if(source!=facts.end()) {
      // Rejected registrations still belong to the archive. Producer facts
      // require no unsafe construction or second init/deinit lifecycle.
      auto &fact=source->second;
      row["parameter_count"]=fact.at("num_params");row["parameters_known"]=true;
      row["display_name"]=fact.at("name");row["author"]=fact.at("author");row["explanation"]=fact.at("explanation");
      row["color_model"]=fact.at("color_model");row["frei0r_version"]=fact.at("frei0r_version");
      row["plugin_version"]=Json::Array{fact.at("major_version"),fact.at("minor_version")};
      kind=int(std::get<std::int64_t>(fact.at("plugin_type").value));
      for(auto &p:std::get<Json::Array>(fact.at("parameters").value)) {
        int index=int(std::get<std::int64_t>(p.at("index").value));int type=int(std::get<std::int64_t>(p.at("type").value));
        controls.emplace_back(Json::Object{{"id","p"+std::to_string(index+1)},{"index",index+1},{"abi_index",index},{"abi_type",type},
          {"display_name",p.at("name")},{"type",Parameter::type_name(static_cast<Parameter::Type>(type))},{"explanation",p.at("explanation")},
          {"default",nullptr},{"default_verified",false},{"default_unknown_reason","plugin not registered"},{"supported",false},
          {"unavailable_reason","plugin not registered"}});
      }
      row["default_geometry"]=nullptr;
    }
    row["kind"]=kind==0 ? "filter":kind==1 ? "source":kind==2 ? "mixer2":kind==3 ? "mixer3":"unknown";
    row["arity"]=kind==0 ? Json(1):kind==1 ? Json(0):kind==2 ? Json(2):kind==3 ? Json(3):Json();
    row["parameters"]=controls;
    row["evaluation"]=evaluation_policy(d->id);
    row["geometry"]=Json::Object{{"operation","saved_filter"},{"min",8},{"max",2048},{"multiple",8},{"verified",!row["default_geometry"].null()},
      {"verification_reason",!fr ? Json("plugin not registered; geometry is unverified"):
        row["default_geometry"].null() ? Json("not constructed during discovery; validate at requested geometry"):Json()}};
    auto operation=[&](bool supported,const char *reason) {return Json(Json::Object{{"supported",supported},{"failure_reason",supported ? Json():Json(reason)}});};
    const bool saved_eligible=fr && std::get<bool>(found->second.description.at("render_supported").value);
    row["operations"]=Json::Object{{"saved_filter",operation(saved_eligible,"saved edits require a registered one-input filter and any discovery probe must succeed")},
      {"live_filter",operation(fr && kind==0,"live filters support registered one-input filters only")},
      {"live_source",operation(fr && kind==1,"live generators support registered sources only")},
      {"mixer",operation(fr && (kind==2 || kind==3),"native multi-input invocation requires a registered mixer2 or mixer3")},
      {"saved_mixer",operation(fr && (kind==2 || kind==3) && std::get<bool>(row["evaluation"].at("saved_render_eligible").value),
        "saved sequences require explicit ordered clip inputs, a constructible canvas and eligible evaluation")},
      {"seek_replay",operation(fr && kind!=1 && std::get<bool>(row["evaluation"].at("seek_replay_verified").value),
        "no verified repeatable frame-effect evaluation; see evaluation limitations")}};
    auto &mixer=std::get<Json::Object>(std::get<Json::Object>(row["operations"].value).at("mixer").value);
    mixer["support_basis"]="native process_frames_at and saved sequence transitions/composites; JavaScript Picture operations use the same adapter";
    mixer["requires_geometry_validation"]=true;
    auto &saved_operation=std::get<Json::Object>(std::get<Json::Object>(row["operations"].value).at("saved_filter").value);
    if(fr && kind==0 && !std::get<bool>(row["evaluation"].at("saved_render_eligible").value))
      saved_operation["failure_reason"]=row["evaluation"].at("limitation");
    auto &saved=std::get<Json::Object>(std::get<Json::Object>(row["operations"].value).at("saved_filter").value);
    saved["support_basis"]="native adapter kind and registration; requested canvas must pass construction";
    saved["requires_geometry_validation"]=true;
    row["metadata_source"]=fr ? "runtime":source!=facts.end() ? "producer":"unavailable";
    row["metadata_unavailable_reason"]=!fr && source==facts.end() ? Json("registration failed and no producer catalog is available"):Json();
    if(source!=facts.end()) {
      auto &fact=source->second;
      auto same=[&](const char *key,const Json &value) {if(fact.at(key).dump()!=value.dump()) throw Error("inventory_mismatch","/inventory",std::string(d->id)+": producer/runtime mismatch in "+key);};
      same("index",std::int64_t(n));same("descriptor_version",int(d->descriptor_version));same("descriptor_size",int(d->descriptor_size));
      same("update",bool(d->update));same("update2",bool(d->update2));
      if(fr) {
        same("name",row["display_name"]);same("author",row["author"]);same("explanation",row["explanation"]);
        same("plugin_type",kind);same("color_model",row["color_model"]);same("frei0r_version",row["frei0r_version"]);
        same("major_version",fr->info.major_version);same("minor_version",fr->info.minor_version);same("num_params",fr->info.num_params);
        auto &params=std::get<Json::Array>(fact.at("parameters").value);
        if(params.size()!=controls.size()) throw Error("inventory_mismatch","/inventory",std::string(d->id)+": parameter count mismatch");
        for(std::size_t p=0;p<params.size();++p) {
          Json actual=Json::Object{{"index",std::int64_t(p)},{"type",fr->param_infos[p].type},{"name",fr->param_infos[p].name},{"explanation",fr->param_infos[p].explanation}};
          if(actual.dump()!=params[p].dump()) throw Error("inventory_mismatch","/inventory",std::string(d->id)+": parameter metadata mismatch");
        }
      }
    }
    plugins.emplace_back(std::move(row));
  }
  if(!producer.null() && facts.size()!=seen.size()) throw Error("inventory_mismatch","/inventory","producer contains IDs absent from runtime");
  bundle=Json::Object{{"archive_sha256",FREEJ_INVENTORY_ARCHIVE_SHA256},{"manifest",Json::parse(freej_inventory_manifest)},
    {"provenance",Json::parse(freej_inventory_provenance)},{"omissions",Json::parse(freej_inventory_omissions)},
    {"producer_catalog_present",!producer.null()}};
#endif
  return Json::Object{{"version",1},{"membership",bundle.null() ? "no embedded bundle":"descriptor registry"},
    {"bundle",std::move(bundle)},{"plugins",std::move(plugins)}};
}
void apply_parameters(const Effect &effect,FilterInstance &inst,Rational t) {
  for(const auto &[id,control]:effect.parameters) set_parameter(inst,std::stoi(id.substr(1)),evaluated(control,t));
}
}

Json edit_capabilities() {
  std::map<std::string,std::string> failures;
  auto installed=catalog(&failures);
  Json::Array effects;for(auto &[id,entry]:installed) effects.push_back(entry.description);
  return Json::Object{{"ok",true},{"version",1},{"profile",FREEJ_NATIVE_PROFILE},{"host_version",VERSION},
    {"executable_sha256",hash_file("/proc/self/exe")},{"effects",std::move(effects)},
    {"frei0r_inventory",plugin_inventory(installed,failures)},
    {"delivery",delivery_capabilities()},
    {"dialogue_limiter",limiter_capability()},
    {"effect_scope","ordered post-composition filters after titles"},
    {"effect_placements",Json::Array{"clip","track","before_titles","after_titles","legacy_post_title"}},
    {"saved_picture_operations",Json::Object{{"mixers",Json::Array{"transition","composite"}},
      {"inputs","distinct video clip occurrence IDs on one track; mixer2=2, mixer3=3; no implicit matte"},
      {"transition_progress","explicit numeric pN and distinct normalized endpoints; one sampled frame cuts to incoming"},
      {"filter_chain_limit",64},{"project_filter_limit",1024},{"replay_frame_limit",100000},
      {"directory_module_lifetime","loaded executable modules must remain immutable during evaluation; atomic pathname replacement is checked before publication"},
      {"repeatability","per-plugin evaluation metadata; reset/replay does not prove unclassified implementations repeatable"}}},
    {"effect_geometry",Json::Object{{"min",8},{"max",2048},{"multiple",8}}},
    {"frei0r_frame_adapter",Json::Object{{"input_format","packed top-first BGRA8888, straight alpha"},
      {"output_ownership","instance-owned until next evaluation or resize"},{"input_ownership","borrowed; copied before dispatch"},
      {"kinds",Json::Array{"filter","mixer2","mixer3"}},{"sources","legacy generator path"},
      {"seeking","reset and replay from frame zero at the same cadence with the same inputs and controls; repeatability is reported per plugin"}}},
    {"clip_controls",Json::Object{{"opacity",Json::Object{{"min",0},{"max",1},{"default",1}}},
      {"x",Json::Object{{"min",-32768},{"max",32768},{"default",0}}},{"y",Json::Object{{"min",-32768},{"max",32768},{"default",0}}},
      {"scale",Json::Object{{"min",0.0625},{"max",16},{"default",1}}}}}};
}
std::map<std::string,Automation> load_clip_controls(const Json &v,const std::string &field) {
  auto object=std::get_if<Json::Object>(&v.value);if(!object) bad(field,"expected clip control object");
  std::map<std::string,Automation> result;
  for(auto &[name,value]:*object) {
    if(name!="opacity" && name!="x" && name!="y" && name!="scale") bad(field+"/"+name,"unknown clip control");
    double low=name=="scale" ? 0.0625:name=="opacity" ? 0:-32768,high=name=="scale" ? 16:name=="opacity" ? 1:32768;
    result.emplace(name,automation(value,"number",field+"/"+name,low,high));
  }
  return result;
}
double clip_control(const SequenceClip &c,const std::string &name,Rational t,double fallback) {
  auto it=c.controls.find(name);return it==c.controls.end() ? fallback:real(evaluated(it->second,t),"/controls",-32768,32768);
}
std::unique_ptr<FilterInstance> effect_instance(const Effect &effect,int width,int height) {
  return instance(effect.prototype,width,height);
}
Effect script_effect(const std::string &plugin,const Json &parameters,unsigned arity) {
  auto installed=catalog();auto entry=installed.find(plugin);
  if(entry==installed.end()) throw Error("unavailable_effect","/picture/plugin","unknown stable plugin ID: "+plugin);
  Effect effect;effect.plugin=plugin;effect.prototype=entry->second.prototype;effect.descriptor=entry->second.description;
  auto *native=dynamic_cast<Freior *>(effect.prototype.get());
  if(!native || native->info.plugin_type==F0R_PLUGIN_TYPE_SOURCE || native->input_count()!=arity)
    bad("/picture/inputs","wrong arity or kind for "+plugin);
  script_parameters(effect,parameters);
  return effect;
}
void script_parameters(Effect &effect,const Json &parameters) {
  auto supplied=std::get_if<Json::Object>(&parameters.value);
  if(!supplied) bad("/picture/parameters","expected pN parameter object");
  const auto &descriptors=std::get<Json::Array>(effect.descriptor.at("parameters").value);
  std::map<std::string,Automation> validated;
  for(const auto &[id,value]:*supplied) {
    auto found=std::find_if(descriptors.begin(),descriptors.end(),[&](const auto &d){return str(d.at("id"),"/picture")==id;});
    if(found==descriptors.end()) bad("/picture/parameters/"+id,"unknown stable parameter ID");
    typed(value,str(found->at("type"),"/picture"),"/picture/parameters/"+id);
    validated.emplace(id,Automation{value,"hold",{}});
  }
  effect.parameters=std::move(validated);
}
void effect_parameters(const Effect &effect,FilterInstance &inst,Rational t) {
  apply_parameters(effect,inst,t);
}
EffectInstances effect_instances(const std::vector<Effect> &effects,int width,int height) {
  EffectInstances instances;
  for(const auto &effect:effects) {
    auto inst=instance(effect.prototype,width,height);
    if(!inst) throw Error("unavailable_capability","/effects","filter construction failed");
    instances.push_back(std::move(inst));
  }
  return instances;
}
void process_effects(const std::vector<Effect> &effects,EffectInstances &instances,
    freej_engine::Frame &frame,Rational project_time,Rational local_time,const std::function<void()> &check) {
  for(std::size_t n=0;n<effects.size();++n) {
    const auto &effect=effects[n];if(effect.bypass) continue;if(check) check();
    const auto time=effect.clock=="local" ? local_time:project_time;
    apply_parameters(effect,*instances[n],time);
    const Frei0rFrame input{frame.pixels.data(),frame.layout.width,frame.layout.height};
    PlayProgress::Phase progress("processing effect "+effect.id);
    progress.work("effects",1);
    auto pixels=instances[n]->process_frames_at(double(time.num)/time.den,&input,1);
    if(!pixels) throw Error("unavailable_capability","/effects/"+effect.id,"filter frame dispatch failed");
    std::copy(pixels,pixels+frame.pixels.size(),frame.pixels.begin());
    progress.update(1);
  }
}
Effect load_mixer_effect(const Project &p,const Json &v,const std::string &f) {
  Effect effect;effect.id=str(v.at("id"),f+"/id");effect.plugin=str(v.at("plugin"),f+"/plugin");
  auto installed=catalog();auto entry=installed.find(effect.plugin);
  if(entry==installed.end()) throw Error("unavailable_effect",f+"/plugin","stable plugin ID is not installed");
  effect.prototype=entry->second.prototype;effect.descriptor=entry->second.description;
  const auto kind=str(effect.descriptor.at("plugin_type"),f);
  if(kind!="mixer2" && kind!="mixer3") bad(f+"/plugin","expected mixer2 or mixer3; filters belong in effects");
  const auto &policy=effect.descriptor.at("evaluation");
  if(!std::get<bool>(policy.at("saved_render_eligible").value))
    throw Error("unavailable_capability",f+"/plugin",str(policy.at("limitation"),f));
  Json actual;
  for(const auto &layout:p.layouts) {
    auto prepared=instance(effect.prototype,layout.width,layout.height);
    if(!prepared) throw Error("unavailable_capability",f+"/plugin","mixer construction failed; every layout must be 8..2048 and a multiple of 8");
    auto descriptors=parameters(prepared.get(),*static_cast<Freior *>(effect.prototype.get()));
    if(actual.null()) actual=std::move(descriptors);
  }
  std::get<Json::Object>(effect.descriptor.value)["parameters"]=actual;
  auto supplied=std::get_if<Json::Object>(&v.at("parameters").value);
  if(!supplied) bad(f+"/parameters","expected parameter IDs mapped to controls");
  const auto &descriptors=std::get<Json::Array>(actual.value);
  for(const auto &[id,value]:*supplied) {
    auto found=std::find_if(descriptors.begin(),descriptors.end(),[&](const auto &d){return str(d.at("id"),f)==id;});
    if(found==descriptors.end()) bad(f+"/parameters/"+id,"unknown stable parameter ID");
    auto control=automation(value,str(found->at("type"),f),f+"/parameters/"+id);
    for(const auto &key:control.keys) if(p.finish<key.at) bad(f+"/parameters/"+id,"keyframe exceeds project duration");
    effect.parameters.emplace(id,std::move(control));
  }
  auto prepared=instance(effect.prototype,p.width,p.height);apply_parameters(effect,*prepared,{});
  return effect;
}
void load_effects(Project &p) {
  for(std::size_t n=0;n<p.clips.size();++n) for(auto &[name,control]:p.clips[n].controls) for(auto &key:control.keys)
    if(p.finish<key.at) bad("/clips/"+std::to_string(n)+"/transform/controls/"+name,"keyframe exceeds project duration");
  std::map<std::string,CatalogEntry> installed;bool discovered=false;std::size_t total=0;
  std::set<std::string> ids;
  ids.insert(str(p.document.at("id"),"/id"));
  for(auto name:{"assets","tracks","clips","titles","geometry_cues","subtitle_attachments"}) if(p.document.has(name))
    for(auto &v:std::get<Json::Array>(p.document.at(name).value)) ids.insert(str(v.at("id"),"/id"));
  for(const auto &layout:p.layouts) {ids.insert(layout.id);for(const auto &title:layout.titles) ids.insert(title.id);}
  for(const auto &m:p.mixers) ids.insert(m.effect.id);
  auto load=[&](const Json &value,const std::string &field,std::vector<Effect> &chain,const SequenceClip *clip=nullptr) {
    auto list=std::get_if<Json::Array>(&value.value);
    if(!list || list->size()>64 || (total+=list->size())>1024) bad(field,"expected at most 64 ordered filters per chain and 1024 per project");
    if(!list->empty() && !discovered) {installed=catalog();discovered=true;}
    for(std::size_t n=0;n<list->size();++n) {
    auto f=field+"/"+std::to_string(n);const auto &v=(*list)[n];
    fields(v,f,{"id","plugin","bypass","parameters"},clip ? std::initializer_list<const char *>{"clock"}:std::initializer_list<const char *>{});
    Effect effect;effect.id=str(v.at("id"),f+"/id");if(!ids.insert(effect.id).second) bad(f+"/id","IDs must be globally unique");
    if(clip) {
      effect.clock=v.has("clock") ? str(v.at("clock"),f+"/clock"):"local";
      if(effect.clock!="local" && effect.clock!="project") bad(f+"/clock","expected local or project");
    }
    effect.plugin=str(v.at("plugin"),f+"/plugin");effect.bypass=boolean(v.at("bypass"),f+"/bypass");
    auto entry=installed.find(effect.plugin);
    if(entry==installed.end()) throw Error("unavailable_effect",f+"/plugin","stable plugin ID is not installed");
    effect.prototype=entry->second.prototype;effect.descriptor=entry->second.description;
    if(!std::get<bool>(effect.descriptor.at("render_supported").value)) {
      auto &policy=effect.descriptor.at("evaluation");
      auto reason=std::get<bool>(policy.at("saved_render_eligible").value) ? "only constructible one-input filters are supported":
        std::get<std::string>(policy.at("limitation").value);
      throw Error("unavailable_capability",f+"/plugin",reason);
    }
    auto prepared=instance(effect.prototype,p.width,p.height);
    if(!prepared) throw Error("unavailable_capability",f+"/plugin","filter construction failed; canvas must be 8..2048 and a multiple of 8");
    for(const auto &layout:p.layouts) if(!instance(effect.prototype,layout.width,layout.height))
      throw Error("unavailable_capability",f+"/plugin","filter construction failed for a saved layout");
    auto actual=parameters(prepared.get(),*static_cast<Freior *>(effect.prototype.get()));
    std::get<Json::Object>(effect.descriptor.value)["parameters"]=actual;
    std::get<Json::Object>(effect.descriptor.value)["default_geometry"]=Json::Object{{"width",p.width},{"height",p.height}};
    auto supplied=std::get_if<Json::Object>(&v.at("parameters").value);if(!supplied) bad(f+"/parameters","expected parameter IDs mapped to controls");
    for(auto &[id,value]:*supplied) {
      auto &descriptors=std::get<Json::Array>(actual.value);
      auto found=std::find_if(descriptors.begin(),descriptors.end(),[&](auto &d){return str(d.at("id"),f)==id;});
      if(found==descriptors.end()) bad(f+"/parameters/"+id,"unknown stable parameter ID");
      auto control=automation(value,str(found->at("type"),f),f+"/parameters/"+id);
      const auto limit=effect.clock=="local" ? clip->end-clip->begin:p.finish;
      for(auto &key:control.keys) if(limit<key.at) bad(f+"/parameters/"+id,"keyframe exceeds its clock duration");
      effect.parameters.emplace(id,std::move(control));
    }
    apply_parameters(effect,*prepared,{});chain.push_back(std::move(effect));
    }
  };
  if(p.document.has("effects")) load(p.document.at("effects"),"/effects",p.effects);
  if(!p.sequence) return;
  const auto &clips=std::get<Json::Array>(p.document.at("clips").value);
  for(std::size_t n=0;n<clips.size();++n) if(clips[n].has("effects")) {
    auto found=std::find_if(p.clips.begin(),p.clips.end(),[&](const auto &c){return c.id==str(clips[n].at("id"),"/clips");});
    const auto f="/clips/"+std::to_string(n)+"/effects";
    if(found->kind!="video") bad(f,"clip filters require a video occurrence");
    load(clips[n].at("effects"),f,found->effects,&*found);
  }
  const auto &tracks=std::get<Json::Array>(p.document.at("tracks").value);
  for(std::size_t n=0;n<tracks.size();++n) if(tracks[n].has("effects")) {
    const auto f="/tracks/"+std::to_string(n)+"/effects";
    if(str(tracks[n].at("kind"),f)!="video") bad(f,"track filters require a video track");
    load(tracks[n].at("effects"),f,p.track_effects[str(tracks[n].at("id"),f)]);
  }
  if(p.document.has("master_effects")) {
    const auto &master=p.document.at("master_effects");fields(master,"/master_effects",{}, {"before_titles","after_titles"});
    if(master.has("before_titles")) load(master.at("before_titles"),"/master_effects/before_titles",p.before_titles);
    if(master.has("after_titles")) load(master.at("after_titles"),"/master_effects/after_titles",p.after_titles);
  }
}
std::vector<const Effect *> picture_effects(const Project &p) {
  std::vector<const Effect *> result;
  const auto append=[&](const std::vector<Effect> &chain) {for(const auto &effect:chain) result.push_back(&effect);};
  append(p.effects);
  for(const auto &clip:p.clips) append(clip.effects);
  for(const auto &[track,chain]:p.track_effects) append(chain);
  append(p.before_titles);append(p.after_titles);
  for(const auto &mixer:p.mixers) result.push_back(&mixer.effect);
  return result;
}
Json effect_explain(const Project &p,Rational t) {
  Json::Array result;
  for(auto &effect:p.effects) {
    auto inst=instance(effect.prototype,p.width,p.height);
    if(!inst) throw Error("unavailable_capability","/effects","could not reconstruct effect instance");
    apply_parameters(effect,*inst,t);Json::Object values;
    for(int n=1;n<=int(inst->parameters.len());++n) values["p"+std::to_string(n)]=read_parameter(*inst,n);
    result.emplace_back(Json::Object{{"id",effect.id},{"plugin",effect.plugin},{"bypass",effect.bypass},
      {"time",t.json()},{"parameters",std::move(values)},{"descriptor",effect.descriptor}});
  }
  return result;
}
Json scoped_effect_explain(const Project &p,Rational t) {
  Json::Array result;
  auto report=[&](const std::vector<Effect> &chain,const std::string &placement,const std::string &target,Rational local) {
    if(chain.empty()) return;
    Json::Array effects;
    for(const auto &effect:chain) {
      auto inst=instance(effect.prototype,p.width,p.height);const auto time=effect.clock=="local" ? local:t;
      if(!inst) throw Error("unavailable_capability","/effects","could not reconstruct effect instance");
      apply_parameters(effect,*inst,time);Json::Object values;
      for(int n=1;n<=int(inst->parameters.len());++n) values["p"+std::to_string(n)]=read_parameter(*inst,n);
      effects.emplace_back(Json::Object{{"id",effect.id},{"plugin",effect.plugin},{"bypass",effect.bypass},
        {"clock",effect.clock},{"time",time.json()},{"parameters",std::move(values)},{"descriptor",effect.descriptor}});
    }
    result.emplace_back(Json::Object{{"placement",placement},{"target",target},{"effects",std::move(effects)}});
  };
  for(const auto &clip:p.clips) report(clip.effects,"clip",clip.id,std::max(Rational(),t-clip.at));
  for(const auto &[track,chain]:p.track_effects) report(chain,"track",track,t);
  report(p.before_titles,"before_titles","master",t);report(p.after_titles,"after_titles","master",t);
  return result;
}

namespace {
class EffectSource final : public freej_engine::CompositionSource {
  const Project &p_;
  std::vector<Effect> effects_;
  bool final_;
  std::shared_ptr<freej_engine::CompositionSource> source_;
  const int width_,height_;
  std::vector<std::unique_ptr<FilterInstance>> instances_;
  void initialize() {
    instances_=effect_instances(effects_,width_,height_);
  }
  freej_engine::FrameLease process(const freej_engine::CompositionRequest &r,freej_engine::FrameLease input,const std::function<void()> &check) {
    const auto gain=final_ ? p_.picture_gain(r.begin):Rational(1);
    if (effects_.empty() && gain==Rational(1)) return input;
    auto out=std::make_shared<freej_engine::Frame>(*input);
    process_effects(effects_,instances_,*out,r.begin,r.begin,check);
    if (gain<Rational(1)) {
      // Fade the completed RGB raster, with the same half-up rounding as clip blends.
      std::array<std::uint32_t,256> intensity;
      for (unsigned value=0;value<intensity.size();++value)
        intensity[value]=std::uint32_t((__int128(value)*gain.num+gain.den/2)/gain.den);
      for (std::size_t i=0;i<out->pixels.size();++i) {
        if (check && i%65536==0) check();
        auto &v=out->pixels[i];
        v=(v&0xff000000u)|(intensity[(v>>16)&255]<<16)|(intensity[(v>>8)&255]<<8)|intensity[v&255];
      }
    }
    return out;
  }
public:
  EffectSource(const Project &p,std::vector<Effect> effects,bool final,std::shared_ptr<freej_engine::CompositionSource> source,int width,int height)
    :p_(p),effects_(std::move(effects)),final_(final),source_(std::move(source)),width_(width),height_(height) {initialize();}
  freej_engine::SourceSnapshot resolve(const freej_engine::CompositionRequest &r) override {return source_->resolve(r);}
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &s) override {return process(r,source_->prepare(r,s),{});}
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &s,const freej_engine::Preparation &c) override {
    c.checkpoint();auto result=process(r,source_->prepare(r,s,c),[&]{c.checkpoint();});c.checkpoint();return result;
  }
  freej_engine::PreparedAudio audio(const freej_engine::CompositionRequest &r,const freej_engine::SourceSnapshot &s,const freej_engine::Preparation &c) override {return source_->audio(r,s,c);}
  bool stateful() const override {return !effects_.empty() || source_->stateful();}
  void reset(const freej_engine::Preparation &c) override {c.checkpoint();source_->reset(c);initialize();c.checkpoint();}
};
}
std::shared_ptr<freej_engine::CompositionSource> effect_source(const Project &p,std::shared_ptr<freej_engine::CompositionSource> source) {
  return effect_source(p,std::move(source),p.width,p.height);
}
std::shared_ptr<freej_engine::CompositionSource> effect_source(const Project &p,
    std::shared_ptr<freej_engine::CompositionSource> source,int width,int height) {
  if(p.effects.empty() && p.after_titles.empty() && !p.picture_fade_out.num) return source;
  auto effects=p.after_titles;effects.insert(effects.end(),p.effects.begin(),p.effects.end());
  return std::make_shared<EffectSource>(p,std::move(effects),true,std::move(source),width,height);
}
std::shared_ptr<freej_engine::CompositionSource> pre_title_effect_source(const Project &p,
    std::shared_ptr<freej_engine::CompositionSource> source,int width,int height) {
  if(p.before_titles.empty()) return source;
  return std::make_shared<EffectSource>(p,p.before_titles,false,std::move(source),width,height);
}
}
