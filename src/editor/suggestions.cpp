#include "suggestions.h"
#include "boundaries.h"
#include "analysis.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &field,const std::string &message) {throw Error("invalid_request",field,message);}
void fields(const Json &v,const std::string &field,std::initializer_list<const char *> keys) {
  auto o=std::get_if<Json::Object>(&v.value);if(!o) bad(field,"expected object");
  for(auto &[key,value]:*o) if(std::none_of(keys.begin(),keys.end(),[&](auto n){return key==n;})) bad(field+"/"+key,"unknown field");
}
std::string str(const Json &v,const std::string &f) {
  auto s=std::get_if<std::string>(&v.value);if(!s || s->empty() || s->find('\0')!=std::string::npos) bad(f,"expected nonempty string without NUL");return *s;
}
bool boolean(const Json &v,const std::string &f) {auto b=std::get_if<bool>(&v.value);if(!b) bad(f,"expected boolean");return *b;}
Rational time(const Json &v,const std::string &f) {
  fields(v,f,{"num","den"});auto n=std::get_if<std::int64_t>(&v.at("num").value),d=std::get_if<std::int64_t>(&v.at("den").value);
  if(!n || !d || *n<0 || *d<1) bad(f,"expected nonnegative rational time");return {*n,*d};
}
Rational abs(Rational r) {return r.num<0 ? Rational()-r:r;}
double real(Rational r) {return double(r.num)/r.den;}
const Json::Array &array(const Json &v,const std::string &f,std::size_t limit) {
  auto a=std::get_if<Json::Array>(&v.value);if(!a || a->size()>limit) bad(f,"expected bounded array");return *a;
}
Json read(const std::filesystem::path &path) {
  std::ifstream in(path,std::ios::binary);if(!in) bad("/request","cannot open JSON input");
  std::string bytes;char c;while(in.get(c)) {if(bytes.size()>=1024*1024) bad("/request","JSON input exceeds 1 MiB");bytes+=c;}
  if(!in.eof()) bad("/request","cannot read complete JSON input");return Json::parse(bytes);
}
const SequenceClip &clip(const Project &p,const std::string &id) {
  auto c=std::find_if(p.clips.begin(),p.clips.end(),[&](auto &c){return c.id==id;});
  if(c==p.clips.end()) bad("/clip","unknown stable clip ID");return *c;
}
struct Signal {std::string kind;Rational begin,end;Json evidence;};
struct Candidate {Rational at,source,delta;std::int64_t score=0;Json scores,evidence;};
}

Json suggest_cuts(const Project &p,const std::string &id,const Json &request,const Json &words) {
  if(!p.sequence) throw Error("unavailable_capability","/project","cut proposals require a version-2 sequence; existing version-1 extraction remains available");
  fields(request,"/request",{"at","tolerance","intent","limit","protect_words","protection_locked","dialogue_clip","music_tap",
    "locked_intervals","locked_boundaries","handles","boundary_settings","music_analysis"});
  auto wanted=time(request.at("at"),"/request/at"),tolerance=time(request.at("tolerance"),"/request/tolerance");
  if(Rational(10)<tolerance) bad("/request/tolerance","maximum search tolerance is 10 seconds");
  auto intent=str(request.at("intent"),"/request/intent");
  if(intent!="nearest" && intent!="preserve-dialogue" && intent!="after-fade" && intent!="on-beat")
    bad("/request/intent","expected nearest, preserve-dialogue, after-fade or on-beat");
  int limit=5;
  if(request.has("limit")) {auto n=std::get_if<std::int64_t>(&request.at("limit").value);if(!n || *n<1 || *n>20) bad("/request/limit","expected 1..20");limit=*n;}
  bool protect=request.has("protect_words") ? boolean(request.at("protect_words"),"/request/protect_words"):true,
    protection_locked=request.has("protection_locked") && boolean(request.at("protection_locked"),"/request/protection_locked");
  if(protection_locked) protect=true;
  const auto &selected=clip(p,id);
  std::string dialogue=request.has("dialogue_clip") ? str(request.at("dialogue_clip"),"/request/dialogue_clip"):
    selected.kind=="audio" ? id:"";
  std::string music=request.has("music_tap") ? str(request.at("music_tap"),"/request/music_tap"):"";
  if(!dialogue.empty() && clip(p,dialogue).kind!="audio") bad("/request/dialogue_clip","expected independently selected audio clip");
  if(!words.null() && dialogue.empty()) bad("/request/dialogue_clip","imported word cues require a dialogue audio clip");
  auto config=request.has("boundary_settings") ? request.at("boundary_settings"):Json(Json::Object{});
  auto target_index=boundary_index(p,id,config,dialogue==id ? words:Json(),true);
  Json dialogue_index=dialogue.empty() ? Json():dialogue==id ? target_index:boundary_index(p,dialogue,config,words,true);
  Json::Array uncertainty;
  std::vector<Signal> signals;
  auto collect=[&](const Json &index,const std::string &origin) {
    for(auto &u:array(index.at("uncertainty"),"/index/uncertainty",100)) uncertainty.push_back(u);
    for(auto &e:array(index.at("events"),"/index/events",20000)) {
      auto kind=str(e.at("kind"),"/index/kind");
      if(origin=="target" && kind!="hard_cut" && kind!="fade_out" && kind!="black" && kind!="picture_return") continue;
      if(origin=="target" && kind=="fade_out" &&
          (!std::get<bool>(e.at("recommendation").value) || !std::get<bool>(e.at("evidence").at("completed").value))) continue;
      if(origin=="dialogue" && kind!="quiet" && kind!="transient" && kind!="protected_word") continue;
      Rational a,b;
      if(origin=="target") {
        // A proposed end may expose source handles beyond the current trim.
        // Do not mistake the current trim intersection for a completed fade.
        auto &mapping=index.at("mapping");
        auto offset=time(mapping.at("sequence_at"),"/index/at")-time(mapping.at("source_begin"),"/index/source_begin");
        a=offset+time(e.at("begin"),"/index/begin");b=offset+time(e.at("end"),"/index/end");
      } else {
        if(e.at("sequence").null()) continue;
        auto &mapped=e.at("sequence");a=time(mapped.at("begin"),"/index/begin");b=time(mapped.at("end"),"/index/end");
      }
      signals.push_back({kind,a,b,
        Json::Object{{"origin",origin},{"source_digest",index.at("source_digest")},{"source_begin",e.at("begin")},
          {"source_end",e.at("end")},{"measurement",e.at("evidence")}}});
    }
  };
  collect(target_index,"target");
  if(!dialogue_index.null()) collect(dialogue_index,"dialogue");
  else uncertainty.emplace_back("no independent dialogue clip; acoustic/word evidence unavailable");
  if(words.null()) uncertainty.emplace_back("no imported word cues; quiet spans describe acoustic gaps, not word endings");
  if(protection_locked && words.null()) bad("/words","locked word protection requires imported word cues");
  Json music_report=nullptr;Rational music_hop(1,p.sample_rate);
  if(!music.empty()) {
    auto settings=request.has("music_analysis") ? request.at("music_analysis"):
      Json(Json::Object{{"window",256},{"hop",64},{"channel_mix","left"}});
    auto features=analyze(p,music,settings);
    music_hop=Rational(std::get<std::int64_t>(features.at("settings").at("hop").value),p.sample_rate);
    for(auto &event:array(features.at("onsets"),"/analysis/onsets",32768)) {
      auto at=time(event.at("time"),"/analysis/time");signals.push_back({"music_onset",at,at,event});
    }
    for(auto &event:array(features.at("beat").at("events"),"/analysis/beats",32768)) {
      auto at=time(event.at("time"),"/analysis/time");signals.push_back({"music_beat",at,at,event});
    }
    if(std::get<bool>(features.at("beat").at("abstained").value))
      uncertainty.emplace_back("music beat estimate abstained; independent onset evidence remains explicitly labeled");
    music_report=Json::Object{{"tap",music},{"algorithm",features.at("algorithm")},{"settings",features.at("settings")},
      {"alignment",features.at("alignment")},{"cache",features.at("cache")},{"beat",features.at("beat")},
      {"onsets",features.at("onsets")},{"hop",music_hop.json()}};
  } else uncertainty.emplace_back("no independent music tap; beat/onset evidence unavailable");
  Rational delay;
  if(selected.kind=="audio") {
    auto t=std::find_if(p.audio_tracks.begin(),p.audio_tracks.end(),[&](auto &t){return t.id==selected.track;});
    if(t!=p.audio_tracks.end()) delay=t->delay;
  }
  auto placement=selected.at+delay,original=placement+selected.end-selected.begin;
  auto low=std::max(Rational(),wanted-tolerance),high=wanted+tolerance;
  Rational available_end=selected.kind=="video" ? selected.video_frames().back().end:selected.available_end;
  Rational before,after;
  if(request.has("handles")) {
    auto &handles=request.at("handles");fields(handles,"/request/handles",{"before","after"});
    before=time(handles.at("before"),"/request/handles/before");after=time(handles.at("after"),"/request/handles/after");
  }
  std::vector<std::pair<Rational,Rational>> locks;
  std::vector<Rational> fixed;
  if(request.has("locked_intervals")) for(auto &v:array(request.at("locked_intervals"),"/request/locked_intervals",256)) {
    fields(v,"/request/locked_intervals",{"begin","end"});auto a=time(v.at("begin"),"/request/locked_intervals/begin"),b=time(v.at("end"),"/request/locked_intervals/end");
    if(!(a<b)) bad("/request/locked_intervals","expected increasing half-open intervals");locks.emplace_back(a,b);
  }
  if(request.has("locked_boundaries")) for(auto &v:array(request.at("locked_boundaries"),"/request/locked_boundaries",256)) fixed.push_back(time(v,"/request/locked_boundaries"));
  std::set<Rational,decltype([](auto a,auto b){return a<b;})> times;
  auto add=[&](Rational at) {if(!(at<low) && !(high<at)) times.insert(at);};
  add(wanted);add(original);
  for(auto &f:selected.video_frames()) {add(placement+f.begin-selected.begin);add(placement+f.end-selected.begin);}
  for(auto &s:signals) {add(s.begin);add(s.end);}
  if(times.size()>4096) throw Error("unavailable_capability","/request","search exceeds 4096 candidate times; narrow the tolerance");
  Json::Object rejected{{"handles",0},{"locked",0},{"protected_word",0},{"no_signal",0},{"project_validation",0}};
  auto reject=[&](const char *why) {auto &n=std::get<std::int64_t>(rejected[why].value);++n;};
  std::vector<Candidate> candidates;
  auto frame_tolerance=Rational(p.cadence.den,p.cadence.num);
  auto near=[&](Rational at,Rational event,Rational epsilon) {
    auto d=abs(at-event);return epsilon<d ? 0.0:std::max(0.0,1-real(d)/real(epsilon+Rational(1,p.sample_rate)));
  };
  for(auto at:times) {
    auto source=selected.begin+at-placement;
    auto length=source-selected.begin;
    if(!(Rational()<length) || length<selected.fade_in+selected.fade_out || length<before || available_end<source || available_end-source<after) {reject("handles");continue;}
    auto a=std::min(at,original),b=std::max(at,original);bool locked=false,protected_word=false;
    if(!(at==original)) {
      for(auto &[x,y]:locks)
        if((a<y && x<b) || (!(at<x) && at<y) || (!(original<x) && original<y)) locked=true;
      for(auto x:fixed) if(!(x<a) && !(b<x)) locked=true;
    }
    if(locked) {reject("locked");continue;}
    for(auto &s:signals) if(protect && s.kind=="protected_word" && s.begin<at && at<s.end) protected_word=true;
    if(protected_word) {reject("protected_word");continue;}
    double quiet=0,word_end=0,beat=0,onset=0,fade=0,shot=0,transient=0;
    Json::Array evidence;
    for(auto &s:signals) {
      double value=0;
      if(s.kind=="quiet" && !(at<s.begin) && !(s.end<at)) quiet=std::max(quiet,value=1);
      else if(s.kind=="protected_word") word_end=std::max(word_end,value=near(at,s.end,frame_tolerance));
      else if(s.kind=="music_beat") beat=std::max(beat,value=near(at,s.begin,music_hop));
      else if(s.kind=="music_onset") onset=std::max(onset,value=near(at,s.begin,music_hop));
      else if(s.kind=="fade_out" && !(at<s.end)) fade=std::max(fade,value=near(at,s.end,frame_tolerance));
      else if(s.kind=="hard_cut") shot=std::max(shot,value=near(at,s.begin,frame_tolerance));
      else if(s.kind=="transient") transient=std::max(transient,value=near(at,s.begin,frame_tolerance));
      if(value>0) evidence.emplace_back(Json::Object{{"signal",s.kind},{"begin",s.begin.json()},{"end",s.end.json()},
        {"match",value},{"evidence",s.evidence}});
    }
    double total=intent=="on-beat" ? 4*beat+2*onset:intent=="preserve-dialogue" ? 4*quiet+2*word_end-2*transient:intent=="after-fade" ? 4*fade:1;
    if(total<=0) {reject("no_signal");continue;}
    candidates.push_back({at,source,at-wanted,std::llround(total*1000000),
      Json::Object{{"quiet",quiet},{"word_end",word_end},{"music_beat",beat},{"music_onset",onset},{"after_fade",fade},{"shot_change",shot},
        {"dialogue_transient",transient},{"weights",intent=="on-beat" ? Json("4*beat + 2*onset"):
          intent=="preserve-dialogue" ? Json("4*quiet + 2*word_end - 2*dialogue_transient"):intent=="after-fade" ? Json("4*after_fade"):Json("1")}},evidence});
  }
  std::sort(candidates.begin(),candidates.end(),[](auto &a,auto &b) {
    if(a.score!=b.score) return a.score>b.score;
    auto x=abs(a.delta),y=abs(b.delta);if(!(x==y)) return x<y;return a.at<b.at;
  });
  Json::Array ranked,validation_failures;int rank=0,validated=0;
  for(auto &candidate:candidates) {
    if(rank>=limit) break;
    auto identity=p.document.dump()+id+candidate.at.json().dump();
    auto name="cut-"+digest_bytes(reinterpret_cast<const std::uint8_t *>(identity.data()),identity.size()).substr(0,16);
    bool unchanged=candidate.at==original;
    if(!unchanged) {
      if(++validated>64) throw Error("unavailable_capability","/request","more than 64 proposed projects need validation; narrow the search");
      auto document=p.document;
      auto &clips=std::get<Json::Array>(std::get<Json::Object>(document.value).at("clips").value);
      auto found=std::find_if(clips.begin(),clips.end(),[&](auto &c){return str(c.at("id"),"/id")==id;});
      std::get<Json::Object>(found->value)["range"]=Json::Object{{"unit","time"},{"start",selected.begin.json()},{"end",candidate.source.json()}};
      try {(void)load_sequence(std::move(document),p.project_path);}
      catch(const Error &e) {
        if(e.code!="invalid_request") throw;
        reject("project_validation");validation_failures.emplace_back(Json::Object{{"time",candidate.at.json()},{"field",e.field},{"reason",e.message}});continue;
      }
    }
    Json patch=nullptr,inverse=nullptr;
    if(!unchanged) {
      auto revision=std::get<std::int64_t>(p.document.at("revision").value);
      if(revision==INT64_MAX) bad("/revision","revision exhausted");
      auto range=Json::Object{{"unit","time"},{"start",selected.begin.json()},{"end",candidate.source.json()}};
      patch=Json::Object{{"format","freej-edit-patch"},{"version",1},{"expected_revision",revision},
        {"operations",Json::Array{Json::Object{{"op","trim"},{"clip",id},{"range",range}}}}};
      auto &documents=array(p.document.at("clips"),"/clips",4096);
      auto old=std::find_if(documents.begin(),documents.end(),[&](auto &c){return str(c.at("id"),"/id")==id;});
      inverse=Json::Object{{"format","freej-edit-patch"},{"version",1},{"expected_revision",revision+1},
        {"operations",Json::Array{Json::Object{{"op","trim"},{"clip",id},{"range",old->at("range")}}}}};
    }
    Json::Array argv{"freej","edit","preview",p.project_path.string(),"--around-end",id};
    if(!unchanged) {argv.emplace_back("--proposal");argv.emplace_back(name+".patch.json");}
    argv.emplace_back("-o");argv.emplace_back(name+".preview");argv.emplace_back("--json");
    Json source_frame=nullptr;
    for(auto &frame:selected.video_frames()) if(frame.begin<candidate.source && !(frame.end<candidate.source)) {source_frame=frame.json();break;}
    ranked.emplace_back(Json::Object{{"rank",++rank},{"id",name},{"requested_time",wanted.json()},{"resolved_time",candidate.at.json()},
      {"source_time",candidate.source.json()},{"source_frame_before",source_frame},{"delta",candidate.delta.json()},
      {"delta_from_original",(candidate.at-original).json()},{"score",candidate.score},{"score_scale",1000000},
      {"scores",candidate.scores},{"evidence",candidate.evidence},{"uncertainty",uncertainty},{"unchanged",unchanged},
      {"handles",Json::Object{{"before",(candidate.source-selected.begin).json()},{"after",(available_end-candidate.source).json()}}},
      {"patch",patch},{"inverse",inverse},{"preview",Json::Object{{"argv",argv},{"patch_file",unchanged ? Json():Json(name+".patch.json")},
        {"contact_sheet",name+".preview/contact-sheet.html"},{"writes_project",false}}}});
  }
  for(auto &c:p.clips) if(inspect(c.source.path).digest!=c.source.digest) throw Error("media_error","/assets","source changed during suggestion ranking");
  Json::Array dependencies;for(auto &c:p.clips) dependencies.emplace_back(Json::Object{{"clip",c.id},{"source_digest",c.source.digest}});
  return Json::Object{{"ok",true},{"version",1},{"command","suggest-cuts"},{"algorithm","freej-cut-ranking-2"},{"clip",id},{"edge","end"},
    {"request",request},{"original_time",original.json()},{"window",Json::Object{{"begin",low.json()},{"end",high.json()},{"inclusive",true}}},
    {"protect_words",protect},{"protection_locked",protection_locked},{"candidates",ranked},{"no_match",ranked.empty()},
    {"searched",std::int64_t(times.size())},{"scored_with_signal",std::int64_t(candidates.size())},{"rejected",rejected},{"validation_failures",validation_failures},
    {"tie_break","descending integer score, exact absolute delta, then earlier rational time"},{"rounding","no snapping; exact source interval trims, including VFR partial holds"},
    {"dependencies",dependencies},{"music_analysis",music_report},{"uncertainty",uncertainty},{"applied",false},
    {"application","save exactly one chosen patch; audition with preview --proposal; apply only using edit patch; no ripple edit"}};
}
Json suggest_command(const Project &p,const std::string &clip,const std::filesystem::path &request,const std::filesystem::path &words) {
  return suggest_cuts(p,clip,read(request),words.empty() ? Json():read(words));
}
}
