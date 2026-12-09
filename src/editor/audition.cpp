#include "render.h"
#include "local_write.h"
#include "project_yaml.h"
#include "cue_bindings.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <set>
#include <sys/syscall.h>
#include <linux/fs.h>
#include <unistd.h>

namespace freej_edit {
namespace {
[[noreturn]] void invalid(const std::string &field,const std::string &message) {throw Error("invalid_request",field,message);}
[[noreturn]] void io(const std::string &operation) {throw Error("output_error","/output",operation+": "+std::strerror(errno));}
void fields(const Json &v,const std::string &path,std::initializer_list<const char *> keys,
    std::initializer_list<const char *> optional={}) {
  const auto *obj=std::get_if<Json::Object>(&v.value);
  if (!obj) invalid(path,"expected an object");
  for (const auto &[key,value]:*obj) {
    (void)value;
    if(std::none_of(keys.begin(),keys.end(),[&](const char *k){return key==k;}) &&
        std::none_of(optional.begin(),optional.end(),[&](const char *k){return key==k;})) invalid(path+"/"+key,"unknown field");
  }
  for(auto *key:keys) if(!v.has(key)) invalid(path+"/"+key,"required field is missing");
}
std::string str(const Json &v,const std::string &field) {
  auto *s=std::get_if<std::string>(&v.value);
  if(!s || s->empty() || s->find('\0')!=std::string::npos) invalid(field,"expected a nonempty string without NUL");
  return *s;
}
std::int64_t number(const Json &v,const std::string &field) {
  auto *n=std::get_if<std::int64_t>(&v.value); if(!n || *n<1) invalid(field,"expected a positive integer"); return *n;
}
Rational time(const Json &v,const std::string &field) {
  fields(v,field,{"num","den"}); auto *n=std::get_if<std::int64_t>(&v.at("num").value);
  if(!n || *n<0) invalid(field+"/num","expected nonnegative time");
  return {*n,number(v.at("den"),field+"/den")};
}
Json read_patch_file(const std::filesystem::path &path) {
  std::ifstream in(path,std::ios::binary); if(!in) invalid("/patch","cannot open patch file");
  std::string data; char c;
  while(in.get(c)) {if(data.size()>=4*1024*1024) invalid("/patch","patch exceeds 4 MiB"); data+=c;}
  if(!in.eof()) invalid("/patch","cannot read complete patch file");
  if (is_yaml_project(path)) {
    try { return parse_project_yaml(data); }
    catch (const Error &error) { throw Error(error.code,"/patch",error.message); }
  }
  return Json::parse(data);
}
void cancelled(const std::function<bool()> &test) {
  if(test && test()) throw Error("interrupted","/output","preview interrupted; bundle not published");
}
const SequenceClip &clip(const Project &p,const std::string &id) {
  auto found=std::find_if(p.clips.begin(),p.clips.end(),[&](const auto &c){return c.id==id;});
  if(found==p.clips.end()) invalid("/clip","unknown stable clip ID"); return *found;
}
// Every operation changes only a typed field or one stable-ID entry. The normal
// sequence loader validates the complete intermediate document before proceeding.
std::optional<Json> design_patch(Json &document,const Json &op,const std::string &name,const std::string &field) {
  auto &root=std::get<Json::Object>(document.value);
  auto entry_by_id=[&](Json::Array &entries,const std::string &key,const std::string &id) {
    return std::find_if(entries.begin(),entries.end(),[&](const Json &entry) {
      return str(entry.at(key),field+"/"+key)==id;
    });
  };
  if(name=="set_effect_chain") {
    fields(op,field,{"op","id","placement","value"},{"drop_master"});
    const auto id=str(op.at("id"),field+"/id"),placement=str(op.at("placement"),field+"/placement");
    const bool master=placement=="before_titles" || placement=="after_titles";
    Json::Object *owner=nullptr;bool parent_absent=false;
    const auto collection=master ? placement:std::string("effects");
    if(master) {
      if(id!="master") invalid(field+"/id","master placements require id master");
      parent_absent=!root.contains("master_effects");
      owner=&std::get<Json::Object>(root.try_emplace("master_effects",Json::Object{}).first->second.value);
    } else if(placement=="clip" || placement=="track") {
      auto &entries=std::get<Json::Array>(root.at(placement=="clip" ? "clips":"tracks").value);
      auto found=entry_by_id(entries,"id",id);
      if(found==entries.end()) invalid(field+"/id","unknown placement target ID");
      if(placement=="track" && str(found->at("kind"),field)!="video") invalid(field+"/id","expected a video track");
      owner=&std::get<Json::Object>(found->value);
    } else invalid(field+"/placement","expected clip, track, before_titles or after_titles");
    if(op.has("drop_master") && !master) invalid(field+"/drop_master","generated field requires a master placement");
    Json::Object undo{{"op",name},{"id",id},{"placement",placement},
        {"value",owner->contains(collection) ? owner->at(collection):Json()}};
    if(master && parent_absent) undo["drop_master"]=true;
    if(op.at("value").null()) owner->erase(collection);
    else (*owner)[collection]=op.at("value");
    bool drop=false;
    if(op.has("drop_master")) {
      auto flag=std::get_if<bool>(&op.at("drop_master").value);
      if(!flag) invalid(field+"/drop_master","expected a boolean");
      drop=*flag;
      if(drop && (!op.at("value").null() || !owner->empty())) invalid(field+"/drop_master","generated inverse requires the empty master container");
    }
    if(master && owner->empty() && (drop || (parent_absent && op.at("value").null()))) root.erase("master_effects");
    return Json(std::move(undo));
  }
  if (name=="set_track_mix") {
    fields(op,field,{"op","track","value"});
    const auto id=str(op.at("track"),field+"/track");
    auto &tracks=std::get<Json::Array>(root.at("tracks").value);
    auto found=entry_by_id(tracks,"id",id);
    if (found==tracks.end() || str(found->at("kind"),field)!="audio")
      invalid(field+"/track","expected a known audio track ID");
    auto &track=std::get<Json::Object>(found->value);
    Json undo=Json::Object{{"op",name},{"track",id},{"value",found->has("mix") ? track.at("mix") : Json()}};
    if (op.at("value").null()) track.erase("mix");
    else track["mix"]=op.at("value");
    return undo;
  }
  const auto separator=name.find('_');
  if (separator==std::string::npos) return std::nullopt;
  const auto action=name.substr(0,separator),kind=name.substr(separator+1);
  if (action!="add" && action!="update" && action!="remove") return std::nullopt;
  const bool placement=kind=="title_placement" || kind=="clip_placement";
  std::string collection,key,target;
  if (kind=="title") {collection="titles";key="id";target="title";}
  else if (kind=="effect") {collection="effects";key="id";target="effect";}
  else if (kind=="transition") {collection="transitions";key="id";target="transition";}
  else if (kind=="composite") {collection="composites";key="id";target="composite";}
  else if (kind=="clip") {collection="clips";key="id";target="clip";}
  else if (kind=="reaction") {collection="audio_reactions";key="id";target="reaction";}
  else if (placement) {
    target=kind=="title_placement" ? "title" : "clip";
    collection=target+"_placements";key=target;
  } else return std::nullopt;
  // Validate exact operation shape before looking up or creating any collection.
  if (placement) {
    if (action=="add") fields(op,field,{"op","layout","id","value"},{"before"});
    else if (action=="update") fields(op,field,{"op","layout","id","value"});
    else fields(op,field,{"op","layout","id"},{"drop_empty"});
  } else {
    if (action=="add") fields(op,field,{"op","id","value"},{"before"});
    else if (action=="update") fields(op,field,{"op","id","value"});
    else fields(op,field,{"op","id"},{"drop_empty"});
  }
  const auto id=str(op.at("id"),field+"/id");
  Json::Object *owner=&root;
  if (placement) {
    const auto layout=str(op.at("layout"),field+"/layout");
    if (!document.has("layouts")) invalid(field+"/layout","placements require a named layout");
    auto &layouts=std::get<Json::Array>(root.at("layouts").value);
    auto found=entry_by_id(layouts,"id",layout);
    if (found==layouts.end()) invalid(field+"/layout","unknown layout ID");
    owner=&std::get<Json::Object>(found->value);
  }
  const bool absent=!owner->contains(collection);
  if (absent && action!="add") invalid(field+"/id","unknown stable ID");
  auto &entries=std::get<Json::Array>(owner->try_emplace(collection,Json::Array{}).first->second.value);
  auto found=entry_by_id(entries,key,id);
  if ((action=="add")!=(found==entries.end()))
    invalid(field+"/id",action=="add" ? "stable ID already exists" : "unknown stable ID");
  Json::Object undo{{"id",id}};
  if (placement) undo["layout"]=op.at("layout");
  if (action=="remove") {
    bool drop=false;
    if (op.has("drop_empty")) {
      const auto *flag=std::get_if<bool>(&op.at("drop_empty").value);
      if (!flag) invalid(field+"/drop_empty","expected a boolean");
      drop=*flag;
    }
    if (drop && entries.size()!=1) invalid(field+"/drop_empty","generated inverse requires the only remaining entry");
    undo["op"]="add_"+kind;undo["value"]=*found;
    undo["before"]=found+1==entries.end() ? Json() : (found+1)->at(key);
    entries.erase(found);
    if (drop) owner->erase(collection);
  } else {
    const auto &value=op.at("value");
    if (str(value.at(key),field+"/value/"+key)!=id) invalid(field+"/value/"+key,"replacement must preserve the stable ID");
    if (action=="update") {
      undo["op"]=name;undo["value"]=*found;*found=value;
    } else {
      auto position=entries.end();
      if (op.has("before") && !op.at("before").null()) {
        position=entry_by_id(entries,key,str(op.at("before"),field+"/before"));
        if (position==entries.end()) invalid(field+"/before","unknown insertion anchor ID");
      }
      entries.insert(position,value);
      undo["op"]="remove_"+kind;
      if (absent) undo["drop_empty"]=true;
    }
  }
  return Json(std::move(undo));
}
Json set_caption(const Project &current,Json &document,const Json &op,const std::string &field,Json::Array &affected) {
  fields(op,field,{"op","attachment","sha256","cue","text","hidden"});
  const auto id=str(op.at("attachment"),field+"/attachment");
  const auto digest=str(op.at("sha256"),field+"/sha256");
  const auto cue_id=str(op.at("cue"),field+"/cue");
  const auto *hidden=std::get_if<bool>(&op.at("hidden").value);
  if (!hidden) invalid(field+"/hidden","expected a boolean");
  const auto &replacement=op.at("text");
  if (!replacement.null()) str(replacement,field+"/text");
  const auto attachment=std::find_if(current.subtitles.begin(),current.subtitles.end(),[&](const auto &entry) {
    return entry.id==id;
  });
  if (attachment==current.subtitles.end())
    invalid(field+"/attachment","unknown subtitle attachment; inspect with edit validate");
  if (digest!=attachment->srt.digest)
    throw Error("subtitle_digest_mismatch",field+"/sha256","patch targets a different SRT; inspect the current digest and cue IDs with edit validate");
  const auto cue=std::find_if(attachment->srt.cues.begin(),attachment->srt.cues.end(),[&](const auto &entry) {
    return entry.id==cue_id;
  });
  if (cue==attachment->srt.cues.end()) invalid(field+"/cue","unknown cue ID; inspect with edit validate");

  auto &attachments=std::get<Json::Array>(std::get<Json::Object>(document.value).at("subtitle_attachments").value);
  auto &entry=std::get<Json::Object>(attachments[attachment-current.subtitles.begin()].value);
  auto &edits=std::get<Json::Object>(entry.try_emplace("caption_overrides",Json::Object{}).first->second.value);
  auto undo=std::get<Json::Object>(op.value);
  const auto prior=edits.find(cue_id);
  undo["text"]=prior==edits.end() ? Json() : prior->second.at("text");
  undo["hidden"]=prior==edits.end() ? Json(false) : prior->second.at("hidden");
  if (replacement.null() && !*hidden) edits.erase(cue_id);
  else edits[cue_id]=Json::Object{{"sha256",digest},{"text",replacement},{"hidden",*hidden}};
  if (edits.empty()) entry.erase("caption_overrides");

  affected.emplace_back(Json::Object{{"attachment",id},{"sha256",digest},{"cue",cue->json()},
      {"before",Json::Object{{"text",undo.at("text").null() ? Json(cue->text) : undo.at("text")},{"hidden",undo.at("hidden")}}},
      {"after",Json::Object{{"text",replacement.null() ? Json(cue->text) : replacement},{"hidden",*hidden}}}});
  return undo;
}
void split_layout_placements(Json &document,const std::string &left,const std::string &right,
    bool restore,const std::string &field) {
  if (!document.has("layouts")) return;
  auto &layouts=std::get<Json::Array>(std::get<Json::Object>(document.value).at("layouts").value);
  for (auto &layout:layouts) {
    if (!layout.has("clip_placements")) continue;
    auto &list=std::get<Json::Array>(std::get<Json::Object>(layout.value).at("clip_placements").value);
    auto placement=[&](const std::string &id) {
      return std::find_if(list.begin(),list.end(),[&](const Json &value) {
        return std::get<std::string>(value.at("clip").value)==id;
      });
    };
    const auto original=placement(left);
    const auto sibling=placement(right);
    if (original==list.end()) {
      if (restore && sibling!=list.end()) invalid(field,"inverse split requires matching layout placements");
      continue;
    }
    auto copy=std::get<Json::Object>(original->value);
    copy["clip"]=right;
    if (restore) {
      if (sibling==list.end() || sibling->dump()!=Json(std::move(copy)).dump())
        invalid(field,"inverse split requires matching layout placements");
      list.erase(sibling);
    } else list.emplace_back(std::move(copy));
  }
}
Rational placement(const Project &p,const SequenceClip &c) {
  if(c.kind=="audio") {
    auto track=std::find_if(p.audio_tracks.begin(),p.audio_tracks.end(),[&](auto &t){return t.id==c.track;});
    if(track!=p.audio_tracks.end()) return c.at+track->delay;
  }
  return c.at;
}
Json span(const Project &p,const SequenceClip &c) {
  auto begin=placement(p,c);
  return Json::Object{{"clip",c.id},{"begin",begin.json()},{"end",(begin+c.end-c.begin).json()}};
}
void write_file(const std::filesystem::path &path,const std::string &data) {
  std::ofstream out(path,std::ios::binary); if(!out) io("open preview artifact");
  out.write(data.data(),data.size()); out.close(); if(!out) io("write preview artifact");
}
struct Directory {
  std::filesystem::path path;
  explicit Directory(const std::filesystem::path &final) {
    auto text=(final.parent_path()/("."+final.filename().string()+".freej-preview-XXXXXX")).string();
    std::vector<char> name(text.begin(),text.end()); name.push_back(0);
    if(!mkdtemp(name.data())) io("create preview staging directory"); path=name.data();
  }
  ~Directory() {if(!path.empty()) {std::error_code ec;std::filesystem::remove_all(path,ec);}}
};
std::string escape(const std::string &text) {
  std::string out;
  for(char c:text) switch(c) {case '&':out+="&amp;";break;case '<':out+="&lt;";break;case '>':out+="&gt;";break;
    case '"':out+="&quot;";break;default:out+=c;}
  return out;
}
std::string bmp(const freej_engine::Frame &frame) {
  const auto w=frame.layout.width,h=frame.layout.height;
  const std::size_t row=(std::size_t(w)*3+3)&~std::size_t(3),size=54+row*h;
  std::string bytes(size,0);
  auto put=[&](std::size_t at,std::uint32_t value,int count) {for(int i=0;i<count;++i) bytes[at+i]=char(value>>(8*i));};
  bytes[0]='B';bytes[1]='M'; put(2,size,4);put(10,54,4);put(14,40,4);put(18,w,4);put(22,h,4);put(26,1,2);put(28,24,2);
  for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
    auto pixel=frame.pixels[std::size_t(y)*w+x]; auto at=54+std::size_t(h-1-y)*row+x*3;
    bytes[at]=char(pixel);bytes[at+1]=char(pixel>>8);bytes[at+2]=char(pixel>>16);
  }
  return bytes;
}
}

Json preview(const Project &p,const std::filesystem::path &output,const std::string &cut,std::int64_t context,
             const std::function<bool()> &stop) {
  return preview_edge(p,output,cut,context,stop,"start");
}
Json preview_edge(const Project &p,const std::filesystem::path &output,const std::string &cut,std::int64_t context,
                  const std::function<bool()> &stop,const std::string &edge) {
  if(!p.sequence) throw Error("unavailable_capability","/around","cut previews require a version-2 sequence");
  if(edge!="start" && edge!="end") invalid("/around","expected start or end boundary");
  if(context<1 || context>250) invalid("/context_frames","expected 1..250 frames");
  const auto &selected=clip(p,cut);
  Rational selected_time=placement(p,selected);
  if(edge=="end") selected_time=selected_time+selected.end-selected.begin;
  const auto boundary=ceiling(selected_time*p.cadence);
  if(boundary<1 || p.output_count()<boundary || (edge=="start" && boundary==p.output_count()))
    invalid("/around","cut must be after the first tick and within the project; only end previews accept EOS");
  auto first=std::max<std::int64_t>(0,boundary-context),end=std::min(p.output_count(),boundary+context+1);
  Json::Array boundaries{Json::Object{{"clip",cut},{"kind",selected.kind},{"edge",edge},{"time",selected_time.json()}}};
  std::set<std::int64_t> pairs{boundary-1};if(boundary<p.output_count()) pairs.insert(boundary);
  auto low=boundary,high=boundary;
  for(const auto &c:p.clips) if(c.kind=="audio") {
    for(bool finish:{false,true}) {
      auto at=placement(p,c)+(finish ? c.end-c.begin : Rational());
      auto n=ceiling(at*p.cadence);
      if(first<=n && n<end) {
        if(boundaries.size()>=64) throw Error("unavailable_capability","/around","too many audio boundaries in preview window");
        boundaries.emplace_back(Json::Object{{"clip",c.id},{"kind","audio"},{"edge",finish ? "end" : "start"},{"time",at.json()}});
        low=std::min(low,n);high=std::max(high,n);
        if(n>0) pairs.insert(n-1);if(n<p.output_count()) pairs.insert(n);
      }
    }
  }
  first=std::max<std::int64_t>(0,low-context);end=std::min(p.output_count(),high+context+1);
  if(output.empty() || output.filename().empty()) invalid("/output","expected a new preview directory");
  auto final=std::filesystem::absolute(output);
  if(!std::filesystem::is_directory(final.parent_path())) invalid("/output","preview parent directory does not exist");
  final=std::filesystem::canonical(final.parent_path())/final.filename();
  if(std::filesystem::exists(std::filesystem::symlink_status(final))) invalid("/output","preview directory already exists; choose a new A/B destination");
  cancelled(stop); Directory staging(final);
  auto media=render_range(p,staging.path/"preview.mkv",first,end,stop);
  std::get<Json::Object>(media.value)["output"]=(final/"preview.mkv").string();
  freej_engine::CompositionOptions options;options.interrupted=stop;
  options.request_at=[&](std::int64_t n,const auto &r){return p.request(n,r.epoch);};
  freej_engine::CompositionClock clock({project_source(p)},{{unsigned(p.width),unsigned(p.height),{0}}},options);
  Json::Array snapshots;
  std::string html="<!doctype html><meta charset=\"utf-8\"><title>Cut preview</title><h1>"+escape(cut)+"</h1><p>Project revision "+
      std::to_string(number(p.document.at("revision"),"/revision"))+"; absolute project times in seconds.</p>";
  for(auto n:pairs) {
    cancelled(stop);auto tick=clock.evaluate(p.request(n));
    auto filename="frame-"+std::to_string(n)+".bmp";
    write_file(staging.path/filename,bmp(*tick->views.front()));
    auto timestamp=std::to_string(tick->request.begin.num)+"/"+std::to_string(tick->request.begin.den);
    html+="<figure><img style=\"max-width:320px\" src=\""+filename+"\"><figcaption>Frame "+std::to_string(n)+
        " at "+timestamp+" s</figcaption></figure>";
    snapshots.emplace_back(Json::Object{{"frame",n},{"time",tick->request.begin.json()},{"file",filename},{"explain",p.explain(n)}});
  }
  write_file(staging.path/"contact-sheet.html",html);
  Json report=Json::Object{{"ok",true},{"version",2},{"command","preview"},{"scheduler","timeline"},{"cut",cut},
      {"view",p.picture_view()},
      {"revision",p.document.at("revision")},{"output",final.string()},{"media",std::move(media)},
      {"boundaries",std::move(boundaries)},{"frames",std::move(snapshots)},{"contact_sheet","contact-sheet.html"}};
  if (!p.geometry_cues.empty()) std::get<Json::Object>(report.value)["geometry_cues"]=geometry_cue_report(p);
  write_file(staging.path/"preview.json",report.dump()+"\n");
  for(const auto &c:p.clips) if(inspect(c.source.path).digest!=c.source.digest)
    throw Error("media_error","/assets","source changed during preview; bundle not published");
  check_geometry_cue_inputs(p);
  cancelled(stop);
  // An immutable bundle becomes visible in one no-replace directory rename.
  if(syscall(SYS_renameat2,AT_FDCWD,staging.path.c_str(),AT_FDCWD,final.c_str(),RENAME_NOREPLACE)<0) io("publish preview bundle");
  staging.path.clear();return report;
}

Json swatch(const Project &p,const std::filesystem::path &output,std::int64_t frame) {
  const auto request=p.request(frame);
  if(output.empty() || output.filename().empty()) invalid("/output","expected a new swatch directory");
  auto final=std::filesystem::absolute(output);
  if(!std::filesystem::is_directory(final.parent_path())) invalid("/output","swatch parent directory does not exist");
  final=std::filesystem::canonical(final.parent_path())/final.filename();
  if(std::filesystem::exists(std::filesystem::symlink_status(final))) invalid("/output","swatch destination already exists");
  Directory staging(final);
  Project before=p;before.effects.clear();before.picture_fade_out={};
  before.before_titles.clear();before.after_titles.clear();before.track_effects.clear();
  for(auto &clip:before.clips) clip.effects.clear();
  Json::Array images;
  for(bool after:{false,true}) {
    const auto &project=after ? p:before;
    freej_engine::CompositionOptions options;
    options.request_at=[&](std::int64_t n,const auto &r){return project.request(n,r.epoch);};
    freej_engine::CompositionClock clock({project_source(project)},{{unsigned(p.width),unsigned(p.height),{0}}},options);
    auto tick=clock.evaluate(request);const auto &source=*tick->views.front();
    const unsigned edge=std::max(source.layout.width,source.layout.height);
    const unsigned w=edge<=256 ? source.layout.width:std::max(1u,source.layout.width*256/edge);
    const unsigned h=edge<=256 ? source.layout.height:std::max(1u,source.layout.height*256/edge);
    freej_engine::Frame reduced;reduced.layout={w,h,std::size_t(w)*4,freej_engine::FrameFormat::rgba32};
    reduced.pixels.resize(std::size_t(w)*h);
    for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x)
      reduced.pixels[std::size_t(y)*w+x]=source.pixels[std::size_t((2*y+1)*source.layout.height/(2*h))*source.layout.width+
          (2*x+1)*source.layout.width/(2*w)];
    auto name=after ? "after.bmp":"before.bmp";write_file(staging.path/name,bmp(reduced));
    images.emplace_back(Json::Object{{"file",name},{"width",int(w)},{"height",int(h)}});
  }
  Json report=Json::Object{{"ok",true},{"command","swatch"},{"frame",frame},{"time",request.begin.json()},
      {"output",final.string()},{"images",std::move(images)},{"explain",p.explain(frame)},{"view",p.picture_view()}};
  write_file(staging.path/"swatch.json",report.dump()+"\n");
  for(const auto &c:p.clips) if(inspect(c.source.path).digest!=c.source.digest)
    throw Error("media_error","/assets","source changed during swatch; bundle not published");
  if(syscall(SYS_renameat2,AT_FDCWD,staging.path.c_str(),AT_FDCWD,final.c_str(),RENAME_NOREPLACE)<0) io("publish swatch bundle");
  staging.path.clear();return report;
}

Json patch_project(const std::filesystem::path &path,const std::filesystem::path &patch_path,bool dry_run) {
  return apply_project_patch(path,read_patch_file(patch_path),dry_run);
}

Json apply_project_patch(const std::filesystem::path &path,const Json &request,bool dry_run) {
  fields(request,"/patch",{"format","version","expected_revision","operations"});
  if(str(request.at("format"),"/patch/format")!="freej-edit-patch" || number(request.at("version"),"/patch/version")!=1)
    invalid("/patch","expected freej-edit-patch version 1");
  auto expected=number(request.at("expected_revision"),"/patch/expected_revision");
  if(expected==INT64_MAX) invalid("/patch/expected_revision","revision is exhausted");
  auto *operations=std::get_if<Json::Array>(&request.at("operations").value);
  if(!operations || operations->empty() || operations->size()>256) invalid("/patch/operations","expected 1..256 operations");
  auto project=std::filesystem::absolute(path);
  if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(project))) invalid("/project","patch requires a regular project without a symlink");
  project=std::filesystem::canonical(project);
  std::optional<LocalWriteLock> lock;
  if (!dry_run) lock.emplace(project,"/project","/output","project");
  const auto mode=dry_run ? ProjectLoadMode::read_only : ProjectLoadMode::regular;
  auto current=load_project(project,mode);
  if(!current.sequence) throw Error("unavailable_capability","/project","patch requires a version-2 sequence");
  if(number(current.document.at("revision"),"/revision")!=expected)
    throw Error("stale_revision","/patch/expected_revision","saved revision changed; retry is not applied twice");
  auto document=current.document;
  Json::Array inverse,affected;
  for(std::size_t n=0;n<operations->size();++n) {
    const auto &op=(*operations)[n]; const auto f="/patch/operations/"+std::to_string(n);
    auto name=str(op.at("op"),f+"/op");
    if (auto undo=design_patch(document,op,name,f)) {
      auto next=load_sequence(document,project,mode);
      const auto end=std::max(current.finish,next.finish);
      affected.emplace_back(Json::Object{{"operation",name},{"id",op.at(name=="set_track_mix" ? "track" : "id")},
          {"begin",Rational().json()},{"end",end.json()},{"first_frame",0},{"end_frame",ceiling(end*current.cadence)},
          {"first_sample",0},{"end_sample",ceiling(end*Rational(current.sample_rate))}});
      inverse.insert(inverse.begin(),std::move(*undo));current=std::move(next);
      continue;
    }
    if (name=="append" || name=="remove_appended") {
      fields(op,f,{"op","clip","asset"});
      const auto &entry=op.at("clip");
      const auto id=str(entry.at("id"),f+"/clip/id");
      const auto &asset=op.at("asset");
      if (!asset.null()) {
        fields(asset,f+"/asset",{"id","path"});
        if (str(asset.at("id"),f+"/asset/id")!=str(entry.at("asset"),f+"/clip/asset"))
          invalid(f+"/asset","new asset must belong to the appended clip");
      }
      auto &values=std::get<Json::Object>(document.value);
      auto &clips=std::get<Json::Array>(values.at("clips").value);
      auto &assets=std::get<Json::Array>(values.at("assets").value);
      const bool adding=name=="append";
      if (adding) {
        if (!asset.null()) assets.push_back(asset);
        clips.push_back(entry);
      } else {
        // Generated inverses remove exactly the appended last entries. A
        // changed identity/geometry or intervening use is never discarded.
        if (clips.back().dump()!=entry.dump()) invalid(f+"/clip","inverse append requires the exact last clip");
        clips.pop_back();
        if (!asset.null()) {
          if (assets.back().dump()!=asset.dump()) invalid(f+"/asset","inverse append requires the exact last asset");
          assets.pop_back();
        }
      }
      auto next=load_sequence(document,project,mode);
      const auto &state=adding ? next : current;
      const auto &changed=clip(state,id);
      const auto begin=placement(state,changed),end=begin+changed.end-changed.begin;
      const auto grid=begin*current.cadence;
      affected.emplace_back(Json::Object{{"clip",id},{"kind",changed.kind},
          {"before",adding ? Json() : span(current,changed)},{"after",adding ? span(next,changed) : Json()},
          {"begin",begin.json()},{"end",end.json()},{"first_frame",grid.num/grid.den},{"end_frame",ceiling(end*current.cadence)},
          {"first_sample",ceiling(begin*Rational(current.sample_rate))},{"end_sample",ceiling(end*Rational(current.sample_rate))}});
      auto undo=std::get<Json::Object>(op.value);
      undo["op"]=adding ? "remove_appended" : "append";
      inverse.insert(inverse.begin(),Json(std::move(undo)));
      current=std::move(next);
      continue;
    }
    if (name=="set_caption") {
      auto undo=set_caption(current,document,op,f,affected);
      current=load_sequence(document,project,mode);
      inverse.insert(inverse.begin(),std::move(undo));
      continue;
    }
    if (name!="move" && name!="trim" && name!="split" && name!="restore_split")
      invalid(f+"/op","unknown patch operation; inspect edit schema patch for typed operations");
    auto id=str(op.at("clip"),f+"/clip");
    const auto before=clip(current,id);
    auto &list=std::get<Json::Array>(std::get<Json::Object>(document.value).at("clips").value);
    auto found=std::find_if(list.begin(),list.end(),[&](const auto &v){return str(v.at("id"),f)==id;});
    const auto position=std::size_t(found-list.begin());
    const auto original=*found;
    auto &value=std::get<Json::Object>(found->value);
    Json undo;
    if(name=="move") {
      fields(op,f,{"op","clip","at"}); time(op.at("at"),f+"/at");
      undo=Json::Object{{"op","move"},{"clip",id},{"at",value.at("at")}};value["at"]=op.at("at");
    } else if(name=="trim") {
      fields(op,f,{"op","clip","range"});
      undo=Json::Object{{"op","trim"},{"clip",id},{"range",value.at("range")}};value["range"]=op.at("range");
    } else if(name=="split") {
      fields(op,f,{"op","clip","time","new_clip"});
      auto at=time(op.at("time"),f+"/time");auto new_id=str(op.at("new_clip"),f+"/new_clip");
      auto source=before.begin+at-before.at;
      if(!(before.at<at) || !(source<before.end)) invalid(f+"/time","split must be strictly inside the clip");
      auto right=original;auto &r=std::get<Json::Object>(right.value);
      value["range"]=Json::Object{{"unit","time"},{"start",before.begin.json()},{"end",source.json()}};
      value["fade_out"]=Rational().json();
      r["id"]=new_id;r["at"]=at.json();r["fade_in"]=Rational().json();
      r["range"]=Json::Object{{"unit","time"},{"start",source.json()},{"end",before.end.json()}};
      undo=Json::Object{{"op","restore_split"},{"clip",id},{"right",new_id},{"original",original}};
      list.insert(list.begin()+position+1,std::move(right));
      split_layout_placements(document,id,new_id,false,f);
    } else {
      fields(op,f,{"op","clip","right","original"});auto right=str(op.at("right"),f+"/right");
      if(position+1>=list.size() || str(list[position+1].at("id"),f)!=right || str(op.at("original").at("id"),f)!=id)
        invalid(f,"inverse split requires adjacent matching stable IDs");
      const auto &right_clip=clip(current,right);
      if(before.asset!=right_clip.asset || before.track!=right_clip.track || before.stream!=right_clip.stream ||
          !(before.end==right_clip.begin) || !(before.at+before.end-before.begin==right_clip.at))
        invalid(f,"inverse split requires contiguous source and timeline handles");
      for(const char *key:{"asset","track","stream","at","transform","fade_in"})
        if(op.at("original").at(key).dump()!=original.at(key).dump()) invalid(f,"inverse split must preserve the left clip identity and geometry");
      if(op.at("original").at("fade_out").dump()!=list[position+1].at("fade_out").dump())
        invalid(f,"inverse split must preserve the right outer fade");
      const auto effects=[](const Json &v) {return v.has("effects") ? v.at("effects").dump():std::string();};
      if(effects(op.at("original"))!=effects(original) || effects(op.at("original"))!=effects(list[position+1]))
        invalid(f,"inverse split must preserve scoped filter occurrences on both halves");
      undo=Json::Object{{"op","split"},{"clip",id},{"time",right_clip.at.json()},{"new_clip",right}};
      list[position]=op.at("original");list.erase(list.begin()+position+1);
      split_layout_placements(document,id,right,true,f);
    }
    auto next=load_sequence(document,project,mode);
    const auto &after=clip(next,id);
    if(name=="restore_split") {
      const auto &right=clip(current,str(op.at("right"),f));
      if(!(after.begin==before.begin) || !(after.end==right.end)) invalid(f,"inverse split must restore the union of source handles");
    }
    auto before_at=placement(current,before),after_at=placement(next,after);
    auto begin=std::min(before_at,after_at),end=std::max(before_at+before.end-before.begin,after_at+after.end-after.begin);
    auto grid=begin*current.cadence;
    affected.emplace_back(Json::Object{{"clip",id},{"kind",before.kind},{"before",span(current,before)},{"after",span(next,after)},
        {"begin",begin.json()},{"end",end.json()},{"first_frame",grid.num/grid.den},{"end_frame",ceiling(end*current.cadence)},
        {"first_sample",ceiling(begin*Rational(current.sample_rate))},{"end_sample",ceiling(end*Rational(current.sample_rate))}});
    inverse.insert(inverse.begin(),std::move(undo));current=std::move(next);
  }
  std::get<Json::Object>(document.value)["revision"]=expected+1;
  const auto bytes=project_document_text(project,document);
  if (bytes.size()>4*1024*1024) invalid("/project","patched project exceeds 4 MiB");
  auto result=load_sequence(document,project,mode);
  validate_subtitle_rasters(result);
  Json report=Json::Object{{"ok",true},{"version",1},{"dry_run",dry_run},{"applied",!dry_run},
      {"previous_revision",expected},{"revision",expected+1},{"project",document},{"affected",std::move(affected)},
      {"inverse",Json::Object{{"format","freej-edit-patch"},{"version",1},{"expected_revision",expected+1},{"operations",std::move(inverse)}}},
      {"resolved",result.report().at("resolved")}};
  if(!dry_run) publish_local_file(project,bytes,"/output","project revision");
  return report;
}
}
