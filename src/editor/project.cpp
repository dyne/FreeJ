#include "layout.h"
#include "play.h"
#include "project.h"
#include "project_yaml.h"
#include "render.h"
#include "mix.h"
#include "analysis.h"
#include "boundaries.h"
#include "suggestions.h"
#include "review_notes.h"
#include "create.h"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <string_view>

namespace freej_edit {
namespace {
[[noreturn]] void invalid(const std::string &field,const std::string &message) {
  throw Error("invalid_request",field,message);
}
void object(const Json &v,const std::string &path,std::initializer_list<const char *> keys) {
  auto *o=std::get_if<Json::Object>(&v.value);
  if (!o) invalid(path,"expected an object");
  for (const auto &[key,value]:*o) {
    (void)value;
    if (std::none_of(keys.begin(),keys.end(),[&](const char *k){ return key==k; }))
      invalid(path+"/"+key,"unknown field");
  }
  for (auto *key:keys) if (!o->count(key)) invalid(path+"/"+key,"required field is missing");
}
std::string string(const Json &v,const std::string &field) {
  const auto *s=std::get_if<std::string>(&v.value);
  if (!s || s->empty() || s->find('\0')!=std::string::npos) invalid(field,"expected a nonempty string without NUL");
  return *s;
}
std::int64_t integer(const Json &v,const std::string &field,std::int64_t min=0,std::int64_t max=std::numeric_limits<std::int64_t>::max()) {
  const auto *n=std::get_if<std::int64_t>(&v.value);
  if (!n || *n<min || *n>max) invalid(field,"integer is outside the permitted range");
  return *n;
}
Rational rational(const Json &v,const std::string &field,bool positive=false) {
  object(v,field,{"num","den"});
  auto num=integer(v.at("num"),field+"/num",positive ? 1 : -std::numeric_limits<std::int64_t>::max());
  auto den=integer(v.at("den"),field+"/den",1);
  return Rational(num,den);
}
const Json &one(const Json &v,const std::string &field) {
  const auto *a=std::get_if<Json::Array>(&v.value);
  if (!a || a->size()!=1) invalid(field,"this document version requires exactly one entry");
  return a->front();
}
int stream_index(const Json &v,const MediaInfo &info,const std::string &kind,const std::string &field) {
  int index=int(integer(v,field,0,std::numeric_limits<int>::max()));
  if (std::size_t(index)>=info.streams.size() || string(info.streams[index].at("type"),field)!=kind)
    invalid(field,"selected stream index does not identify a "+kind+" stream");
  if (!std::get<bool>(info.streams[index].at("decodable").value))
    throw Error("unavailable_capability",field,"selected "+kind+" decoder is unavailable");
  return index;
}
std::int64_t argument(const std::string &text,const std::string &field) {
  try { return integer(Json::parse(text),field); }
  catch (const Error &) { invalid(field,"expected a nonnegative decimal integer"); }
}
}

Json read_project_document(const std::filesystem::path &path) {
  std::ifstream input(path,std::ios::binary);
  if (!input) invalid("/project","could not open project file");
  // Bound untrusted document size independently of media size.
  std::string text;
  char c;
  while (input.get(c)) {
    if (text.size()>=4*1024*1024) invalid("/project","project exceeds 4 MiB");
    text+=c;
  }
  if (!input.eof()) invalid("/project","could not read complete project");
  return is_yaml_project(path) ? parse_project_yaml(text) : Json::parse(text);
}
static Project resolve_project(Json document,const std::filesystem::path &path,ProjectLoadMode mode,MediaVerification verification,
    const VideoIndexes *retained_indexes,const PrepareAudioOutput &prepare_audio={}) {
  Project p; p.document=std::move(document);
  if (p.document.has("version") && std::get_if<std::int64_t>(&p.document.at("version").value) &&
      std::get<std::int64_t>(p.document.at("version").value)==2)
    return load_sequence(std::move(p.document),path,mode,verification,retained_indexes,prepare_audio);
  p.project_path=std::filesystem::canonical(path);
  const auto &doc=p.document;
  object(doc,"",{"format","version","id","revision","assets","tracks","clips","canvas","cadence","audio"});
  if (string(doc.at("format"),"/format")!="freej-edit") invalid("/format","expected freej-edit");
  if (integer(doc.at("version"),"/version",1)!=1)
    throw Error("unsupported_version","/version","supported project versions are 1 and 2");
  integer(doc.at("revision"),"/revision",1);
  std::set<std::string> ids;
  auto id=[&](const Json &v,const std::string &field) {
    auto value=string(v,field);
    if (!ids.insert(value).second) invalid(field,"IDs must be unique in the document");
    return value;
  };
  id(doc.at("id"),"/id");
  const auto &asset=one(doc.at("assets"),"/assets");
  object(asset,"/assets/0",{"id","path"});
  p.asset_id=id(asset.at("id"),"/assets/0/id");
  auto relative=std::filesystem::path(string(asset.at("path"),"/assets/0/path"));
  if (relative.is_absolute()) invalid("/assets/0/path","asset path must be relative to the project file");
  auto source_path=std::filesystem::absolute(path).parent_path()/relative;
  const auto &track=one(doc.at("tracks"),"/tracks");
  object(track,"/tracks/0",{"id","kind"});
  auto track_id=id(track.at("id"),"/tracks/0/id");
  if (string(track.at("kind"),"/tracks/0/kind")!="video") invalid("/tracks/0/kind","expected video");
  const auto &clip=one(doc.at("clips"),"/clips");
  object(clip,"/clips/0",{"id","asset","track","video_stream","audio_stream","range"});
  p.clip_id=id(clip.at("id"),"/clips/0/id");
  if (string(clip.at("asset"),"/clips/0/asset")!=p.asset_id) invalid("/clips/0/asset","unknown asset ID");
  if (string(clip.at("track"),"/clips/0/track")!=track_id) invalid("/clips/0/track","unknown track ID");
  const auto &canvas=doc.at("canvas"); object(canvas,"/canvas",{"width","height"});
  p.width=int(integer(canvas.at("width"),"/canvas/width",1,16384));
  p.height=int(integer(canvas.at("height"),"/canvas/height",1,16384));
  p.cadence=rational(doc.at("cadence"),"/cadence",true);
  if (Rational(240)<p.cadence) invalid("/cadence","maximum output cadence is 240 pictures per second");
  const auto &audio=doc.at("audio"); object(audio,"/audio",{"sample_rate"});
  p.sample_rate=int(integer(audio.at("sample_rate"),"/audio/sample_rate",8000,192000));
  const auto &range=clip.at("range"); object(range,"/clips/0/range",{"unit","start","end"});
  auto unit=string(range.at("unit"),"/clips/0/range/unit");
  // Validate all document clocks and references before opening any media.
  if (unit=="frames") {
    p.first=integer(range.at("start"),"/clips/0/range/start");
    p.end=integer(range.at("end"),"/clips/0/range/end");
    if (p.end<=p.first) invalid("/clips/0/range/end","range must be nonempty and half-open");
  } else if (unit=="time") {
    p.begin=rational(range.at("start"),"/clips/0/range/start");
    p.finish=rational(range.at("end"),"/clips/0/range/end");
    if (!(p.begin<p.finish)) invalid("/clips/0/range/end","range must be nonempty and half-open");
  } else invalid("/clips/0/range/unit","expected frames or time");
  try { p.source=inspect(source_path); }
  catch (Error &e) { e.field="/assets/0/path"; throw; }
  p.video_stream=stream_index(clip.at("video_stream"),p.source,"video","/clips/0/video_stream");
  if (!clip.at("audio_stream").null()) {
    p.audio_stream=stream_index(clip.at("audio_stream"),p.source,"audio","/clips/0/audio_stream");
    const auto &start=p.source.streams[p.audio_stream].at("start");
    if (start.null()) throw Error("unavailable_capability","/clips/0/audio_stream","exact audio requires a known stream start");
    p.audio_origin=rational(start,"/clips/0/audio_stream");
  }
  p.frames=scan_video(p.source.path,p.video_stream);
  if (p.frames.empty()) invalid("/clips/0/range","selected video contains no displayed pictures");
  if (unit=="frames") {
    if (std::uint64_t(p.end)>p.frames.size()) invalid("/clips/0/range/end","frame range exceeds the decoded source");
    p.begin=p.frames[p.first].begin; p.finish=p.frames[p.end-1].end;
  } else {
    if (p.begin<p.frames.front().begin || p.frames.back().end<p.finish)
      invalid("/clips/0/range","time range exceeds displayed source intervals");
    auto first=std::find_if(p.frames.begin(),p.frames.end(),[&](const FrameStamp &f){ return p.begin<f.end; });
    auto end=std::find_if(first,p.frames.end(),[&](const FrameStamp &f){ return !(f.begin<p.finish); });
    p.first=first-p.frames.begin(); p.end=end-p.frames.begin();
  }
  return p;
}

Project load_project(const std::filesystem::path &path,ProjectLoadMode mode,MediaVerification verification,const VideoIndexes *retained_indexes,
    const PrepareAudioOutput &prepare_audio) {
  return resolve_project(read_project_document(path),path,mode,verification,retained_indexes,prepare_audio);
}

Project movie_project(const std::filesystem::path &path,Rational cadence) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path,ec))
    throw Error("unavailable_capability","/input","timeline playback requires one local regular movie; live cameras/devices require live scheduler");
  if (!(Rational()<cadence) || Rational(240)<cadence) invalid("/cadence","timeline cadence must be positive and at most 240 fps");
  Project p; p.source=inspect(path); p.video_stream=p.source.first_video;
  if (p.video_stream<0) throw Error("unavailable_capability","/input","timeline playback requires a decodable movie picture stream");
  const auto &video=p.source.streams[p.video_stream];
  p.width=int(integer(video.at("width"),"/input/width",1,16384));
  p.height=int(integer(video.at("height"),"/input/height",1,16384));
  p.frames=scan_video(p.source.path,p.video_stream);
  if (p.frames.empty()) throw Error("unavailable_capability","/input","timeline movie contains no displayed pictures");
  p.first=0; p.end=p.frames.size(); p.begin=p.frames.front().begin; p.finish=p.frames.back().end;
  p.cadence=cadence; p.asset_id="movie"; p.clip_id="movie";
  p.document=Json::Object{{"revision",1}};
  for (std::size_t n=0;n<p.source.streams.size();++n) {
    const auto &stream=p.source.streams[n];
    if (std::get<std::string>(stream.at("type").value)!="audio") continue;
    if (!std::get<bool>(stream.at("decodable").value) || stream.at("start").null())
      throw Error("unavailable_capability","/input/audio","timeline movie requires decodable audio with a known start");
    p.audio_stream=n; p.sample_rate=int(integer(stream.at("sample_rate"),"/input/audio",8000,192000));
    p.audio_origin=rational(stream.at("start"),"/input/audio"); break;
  }
  return p;
}

Json Project::report() const {
  if (sequence) return sequence_report(*this);
  const bool has_audio=std::any_of(source.streams.begin(),source.streams.end(),[](const Json &stream) {
    return std::get<std::string>(stream.at("type").value)=="audio";
  });
  return Json::Object{{"ok",true},{"version",1},{"project",document},
      {"resolved",Json::Object{{"asset",asset_id},{"clip",clip_id},{"path",source.path.string()},
          {"sha256",source.digest},{"video_stream",video_stream},
          {"audio_stream",audio_stream<0 ? Json() : Json(audio_stream)},
          {"audio_status",audio_stream>=0 ? "selected" : has_audio ? "omitted" : "absent"},
          {"first_frame",first},{"end_frame",end},{"picture_count",end-first},
          {"output_frame_count",output_count()},
          {"output_sample_count",sample_at(finish-begin)},
          {"audio_grid_origin",audio_origin.json()},
          {"boundary_holds",Json::Array{
              Json::Object{{"source_frame",first},{"begin",begin.json()},
                  {"end",std::min(frames[first].end,finish).json()}},
              Json::Object{{"source_frame",end-1},{"begin",std::max(frames[end-1].begin,begin).json()},
                  {"end",finish.json()}}}},
          {"begin",begin.json()},{"end",finish.json()},{"duration",(finish-begin).json()}}}};
}

std::int64_t Project::output_count() const { return ceiling((finish-begin)*cadence); }

std::int64_t Project::sample_at(Rational elapsed) const {
  auto first=ceiling((begin-audio_origin)*Rational(sample_rate));
  auto end=ceiling((begin+elapsed-audio_origin)*Rational(sample_rate));
  return (Rational(end)-Rational(first)).num;
}

freej_engine::CompositionRequest Project::request(std::int64_t index,std::uint64_t epoch) const {
  if (index<0 || index>=output_count()) invalid("/frame","output frame is outside the half-open project interval");
  const Rational period(cadence.den,cadence.num);
  auto start=Rational(index)*period;
  auto stop=std::min(Rational(index+1)*period,finish-begin);
  return {std::uint64_t(std::get<std::int64_t>(document.at("revision").value)),epoch,index,
          sample_at(start),sample_at(stop),start,stop};
}

OutputFrame Project::resolve(std::int64_t index) const {
  if (sequence) throw Error("unavailable_capability","/frame","sequence frames have multiple sources; use explain or project_source");
  auto tick=request(index);
  OutputFrame result;
  result.index=index;
  result.begin=tick.begin;
  result.end=tick.end;
  result.source_time=begin+result.begin;
  auto selected=std::upper_bound(frames.begin()+first,frames.begin()+end,result.source_time,
      [](Rational time,const FrameStamp &frame){ return time<frame.begin; });
  if (selected==frames.begin()+first) invalid("/frame","no displayed source picture covers this output time");
  --selected;
  if (!(result.source_time<selected->end)) invalid("/frame","source interval contains a picture gap");
  result.source_index=selected-frames.begin();
  // Both boundaries are measured from the integer project origin. Adjacent
  // ticks share exactly one boundary; no rounded duration is accumulated.
  result.first_sample=tick.first_sample;
  result.end_sample=tick.end_sample;
  return result;
}

std::size_t Project::resolve_layout(const std::optional<std::string> &id) const {
  if (!id) return default_layout;
  auto found=std::find_if(layouts.begin(),layouts.end(),[&](const auto &layout) {
    return !layout.id.empty() && layout.id==*id;
  });
  if (found==layouts.end()) throw Error("invalid_request","/layout","unknown layout: "+*id);
  return found-layouts.begin();
}
void Project::select_layout(const std::optional<std::string> &id) {
  default_layout=resolve_layout(id);
  if (sequence) { width=layout().width; height=layout().height; }
}
Json Project::picture_view() const {
  return Json::Object{{"id",sequence && !layout().id.empty() ? Json(layout().id):Json()},
      {"width",width},{"height",height}};
}
Json Project::explain(std::int64_t index) const {
  if (sequence) return sequence_explain(*this,index);
  auto resolved=resolve(index);
  const auto &stamp=frames[resolved.source_index];
  auto picture=read_picture(source.path,video_stream,frames,resolved.source_index);
  Json::Object result{{"ok",true},{"version",1},{"frame",index},
      {"source",Json::Object{{"asset",asset_id},{"clip",clip_id},{"sha256",source.digest},
          {"path",source.path.string()},{"video_stream",video_stream}}},
      {"output",Json::Object{{"cadence",cadence.json()},{"begin",resolved.begin.json()},
          {"end",resolved.end.json()},{"frame_count",output_count()}}},
      {"source_time",resolved.source_time.json()},
      {"video",Json::Object{{"frame",stamp.json()},
          {"selected_begin",std::max(stamp.begin,begin).json()},
          {"selected_end",std::min(stamp.end,finish).json()},
          {"width",picture.width},{"height",picture.height},{"pixel_format","rgb24"},
          {"pixel_sha256",digest_bytes(picture.rgb.data(),picture.rgb.size())},
          {"seek",Json::Object{{"requested_pts",picture.seek_pts},
              {"first_decoded_pts",picture.first_decoded_pts},{"decoded_count",picture.decoded_count}}}}}};
  Json::Object audio{{"output_rate",sample_rate},{"output_first_sample",resolved.first_sample},
      {"output_end_sample",resolved.end_sample},{"source_stream",audio_stream<0 ? Json() : Json(audio_stream)}};
  audio["sample_grid_origin"]=audio_origin.json();
  audio["first_sample_phase"]=(audio_origin+
      Rational(ceiling((begin-audio_origin)*Rational(sample_rate)),sample_rate)-begin).json();
  Json::Array spans;
  std::int64_t total=0;
  if (audio_stream>=0) {
    auto data=read_audio(source.path,audio_stream,begin+resolved.begin,begin+resolved.end);
    audio["source_origin"]=data.has_samples ? data.origin.json() : Json();
    audio["source_end"]=data.has_samples ? data.end.json() : Json();
    audio["leading_discard"]=data.leading_discard; audio["trailing_discard"]=data.trailing_discard;
    for (const auto &block:data.blocks) {
      Json::Array first_values,last_values;
      for (int c=0;c<block.channels;++c) {
        first_values.emplace_back(double(block.samples[c]));
        last_values.emplace_back(double(block.samples[block.samples.size()-block.channels+c]));
      }
      const auto first=ceiling((block.begin-data.origin)*Rational(block.sample_rate));
      spans.emplace_back(Json::Object{{"pts",block.pts},{"time_base",block.time_base.json()},
          {"frame_offset",block.offset},{"first_sample",first},{"end_sample",first+block.count()},
          {"sample_rate",block.sample_rate},{"channels",block.channels},
          {"begin",block.begin.json()},{"end",(block.begin+Rational(block.count(),block.sample_rate)).json()},
          {"pcm_f32le_sha256",digest_pcm(block.samples.data(),block.samples.size())},
          {"first_values",std::move(first_values)},{"last_values",std::move(last_values)}});
      total+=block.count();
    }
  }
  audio["source_sample_count"]=total; audio["spans"]=std::move(spans);
  result["audio"]=std::move(audio);
  return result;
}

namespace {
std::string validation_item(const Json &document,std::string_view field) {
  if (!field.starts_with('/')) return {};
  field.remove_prefix(1);
  const auto separator=field.find('/');
  if (separator==std::string_view::npos) return {};
  const std::string collection(field.substr(0,separator));
  if (!document.has(collection)) return {};
  const auto *items=std::get_if<Json::Array>(&document.at(collection).value);
  if (!items) return {};
  const auto tail=field.substr(separator+1);
  const auto index_text=tail.substr(0,tail.find('/'));
  if (index_text.empty()) return {};
  std::size_t index=0;
  const auto end=index_text.data()+index_text.size();
  const auto parsed=std::from_chars(index_text.data(),end,index);
  if (parsed.ec!=std::errc{} || parsed.ptr!=end || index>=items->size()) return {};
  const auto &item=(*items)[index];
  if (!item.has("id")) return {};
  const auto *id=std::get_if<std::string>(&item.at("id").value);
  return id ? *id : std::string{};
}

const char *validation_hint(const Error &error) {
  if (error.code=="invalid_json")
    return "Check commas, brackets and quotes near the reported byte.";
  if (error.code=="invalid_yaml")
    return "Check indentation, duplicate keys and quoted values in the YAML project.";
  if (error.code=="unavailable_effect")
    return "Run freej edit capabilities to find installed effect IDs and controls.";
  if (error.field.starts_with("/assets") || error.field=="/file")
    return "Check that the media exists and that its path is relative to the project file.";
  if (error.field.ends_with("/stream") || error.field.ends_with("_stream"))
    return "Run freej edit probe FILE to find the source's stream indexes.";
  if (error.field=="/arguments")
    return "Run freej edit --help for command options.";
  if (error.field=="/project")
    return "Check the project path and file permissions.";
  return "Run freej edit schema to find the schema for this file.";
}
}

int cli(int argc,char **argv,int (*rehearse)(const std::string &)) {
  const auto command_entry=std::chrono::steady_clock::now();
  const std::string_view verb=argc>=2 ? argv[1] : "";
  const int options_begin=verb=="schema" || verb=="capabilities" || argc==3 ? 2 : 3;
  const bool json_requested=argc>options_begin &&
      std::any_of(argv+options_begin,argv+argc,[](const char *option) { return std::string_view(option)=="--json"; });
  const bool validation_summary=verb=="validate" && !json_requested;
  Json validation_document;
  try {
    if (argc==1 || (argc==2 && std::string(argv[1])=="--help")) {
      std::cout << R"help(Usage: freej edit COMMAND [OPTIONS]

Reports use YAML. Add --json to request JSON output.

Create and change a project
  freej edit create NEW_PROJECT [--video FILE [--video-stream I]] [--audio FILE [--audio-stream I]] [--json]
      (--duration NUM[/DEN] [--start NUM[/DEN]] | --frames START:END) [--fps NUM[/DEN]] [--size WIDTH HEIGHT]
      Keeps the decoded timing of selected streams. A name without an extension gains .yaml.
  freej edit append PROJECT --track ID --input FILE --expected-revision N [--stream I] [--id ID] [--at end|NUM[/DEN]] [--dry-run] [--json]
      (--duration NUM[/DEN] [--start NUM[/DEN]] | --frames START:END)
      Defaults to the end of the track and returns the patch and its inverse.
  freej edit patch PROJECT --patch PATCH [--dry-run] [--json]
  Projects and patch files can use YAML (.yaml or .yml) or JSON (.json).

Inspect a project or source
  freej edit validate PROJECT [--preset reference|webm-sdr] [--json]
      Prints a short result. Use --json for the full report.
  freej edit probe FILE [--video-stream I --frames START:END] [--json]
  freej edit explain PROJECT --frame N [--layout NAME] [--json]
  freej edit capabilities [--json]
  freej edit schema [NAME] [--json]

Preview an edit
  freej edit play PROJECT [--layout NAME] [--start HH:MM:SS] [--pause-at HH:MM:SS] [--timings] [--json]
  freej edit play PROJECT --note ID [--layout NAME] [--frame N] [--timings] [--json]
      Press R to reload a saved edit at the playhead.
  freej edit preview PROJECT -o FILE [--layout NAME] [--json]
  freej edit preview PROJECT --around CLIP_ID -o DIRECTORY [--context-frames N] [--json]
  freej edit preview PROJECT --around-end CLIP_ID [--proposal PATCH] -o DIRECTORY [--json]
  freej edit preview PROJECT --screen [--proposal PATCH] [--layout NAME] [--start HH:MM:SS] [--pause-at HH:MM:SS] [--json]
      A proposal previews a patch before you save it.
  freej edit preview --show SHOW.js --screen
      Rehearse a trusted local script with recording and streaming disabled.
  freej edit swatch PROJECT --frame N -o DIRECTORY [--layout NAME] [--json]
  freej edit frame PROJECT (--time N/D | --frame N) --alpha straight|premultiplied -o FILE [--layout NAME] [--json]

Export and check a delivery
  freej edit render PROJECT -o FILE [--layout NAME] [--preset reference|webm-sdr] [--json]
  freej edit verify PROJECT OUTPUT [--layout NAME] [--target technical|web] [--json]

Audio, captions, layouts and review
  freej edit audio-tap PROJECT --tap NAME --frame N [--json]
  freej edit analyze PROJECT --tap NAME [--settings FILE] [--cache DIRECTORY] [--json]
  freej edit index-boundaries PROJECT --clip ID [--settings FILE] [--words FILE] [--map] [--json]
  freej edit suggest-cuts PROJECT --clip ID --request FILE [--words FILE] [--json]
  freej edit import-srt FILE [--json]
  freej edit suggest-captions PROJECT --attachment ID [--json]
  freej edit layout SCENE [-o NEW.png] [--json]
  freej edit notes PROJECT [--json]
  freej edit note PROJECT --id ID [--json]
  freej edit review-status PROJECT [--json]
)help";
      return 0;
    }
    if (std::string(argv[1]) == "schema") {
      static constexpr struct { const char *name; const char *document; } schemas[] = {
#include "editor-schemas.inc"
      };
      const auto count=argc-2-(json_requested ? 1 : 0);
      if (count>1 || (json_requested && std::string_view(argv[argc-1])!="--json"))
        invalid("/arguments", "expected schema [NAME] [--json]");
      Json::Array names;
      for (const auto &schema : schemas) {
        if (count==1 && argv[2] == std::string(schema.name)) {
          std::cout << editor_report_text(Json::Object{{"ok", true}, {"name", schema.name},
                        {"schema", Json::parse(schema.document)}},json_requested);
          return 0;
        }
        names.emplace_back(schema.name);
      }
      if (count==1) invalid("/name", "unknown schema; list names with freej edit schema");
      std::cout << editor_report_text(Json::Object{{"ok", true}, {"names", std::move(names)}},json_requested);
      return 0;
    }
    if (verb=="capabilities") {
      if (argc!=2 && !(argc==3 && json_requested))
        invalid("/arguments","expected capabilities [--json]");
      std::cout<<editor_report_text(edit_capabilities(),json_requested); return 0;
    }
    if (std::string(argv[1])=="create") return create_command(argc,argv);
    if (std::string(argv[1])=="append") return append_command(argc,argv);
    if (std::string(argv[1])=="play") return play_command(argc,argv,false,command_entry);
    if (std::string(argv[1])=="preview") {
      int screen_option=-1;
      // Input and option values may themselves be named --screen. Respect
      // the arity of both preview grammars before selecting the screen route.
      for (int i=3;i<argc;++i) {
        const std::string option=argv[i];
        if (option=="--screen") {
          if (screen_option>=0) invalid("/arguments","repeated --screen option");
          screen_option=i;
        } else if (option=="-o" || option=="--around" || option=="--around-end" ||
                   option=="--proposal" || option=="--context-frames" || option=="--scheduler" ||
                   option=="--layout" || option=="--start" || option=="--pause-at" ||
                   option=="--note" || option=="--frame") {
          if (i+1<argc) ++i;
        }
      }
      if (screen_option>=0 && std::string(argv[2])=="--show") {
        if (argc!=5 || screen_option!=4 ||
            std::string(argv[3]).empty() || std::string(argv[3]).starts_with("-"))
          invalid("/arguments","expected preview --show SHOW.js --screen; output and sequence options are incompatible");
        if (!std::filesystem::is_regular_file(argv[3]))
          invalid("/show","expected a trusted local regular JavaScript file");
        if (!rehearse) throw Error("unavailable_capability","/show","live rehearsal requires the FreeJ host");
        return rehearse(argv[3]);
      }
      if (screen_option>=0) {
        if (argc<4 || std::string(argv[2]).starts_with("-"))
          invalid("/project","screen preview requires a saved sequence");
        // The player validates every option before opening the project. Its
        // transport and composition path never creates an encoded preview.
        std::vector<std::string> arguments{argv[0],"play",argv[2]};
        for (int i=3;i<argc;++i) if (i!=screen_option) arguments.emplace_back(argv[i]);
        std::vector<char *> pointers;
        for (auto &arg:arguments) pointers.push_back(arg.data());
        return play_command(int(pointers.size()),pointers.data(),true,command_entry);
      }
    }
    if (argc<3 || (argc==3 && json_requested)) invalid("/arguments","expected an input; see freej edit --help");
    std::string command=argv[1]; bool json=false;
    int stream=-1; std::int64_t first=-1,end=-1,frame=-1;
    std::string output,scheduler,around,patch,tap,analysis_settings,cache,boundary_clip,words,request_file,proposal;
    std::string preset_option,target,attachment_id,note_id,frame_time,alpha;
    std::optional<std::string> layout_id;
    bool dry_run=false,context_given=false,map=false,around_end=false;
    std::int64_t context=12;
    if (command=="verify") {
      if (argc<4 || std::string(argv[3]).empty() || std::string(argv[3]).starts_with("--"))
        invalid("/output","verify requires an output filename after the project");
      output=argv[3];
    }
    for (int i=command=="verify" ? 4 : 3;i<argc;++i) {
      std::string option=argv[i];
      if (option=="--json" && !json) json=true;
      else if ((command=="explain" || command=="swatch" || command=="frame" || command=="preview" || command=="render" || command=="verify") &&
               option=="--layout" && !layout_id && i+1<argc) {
        layout_id=argv[++i];
        if (layout_id->empty()) invalid("/layout","expected a saved layout ID");
      }
      else if (command=="note" && option=="--id" && note_id.empty() && i+1<argc) {
        note_id=argv[++i];
        if (note_id.empty()) invalid("/id","expected a review note ID");
      }
      else if ((command=="render" || command=="validate") && option=="--preset" && preset_option.empty() && i+1<argc) {
        preset_option=argv[++i];if (preset_option.empty()) invalid("/preset","expected reference or webm-sdr");
      }
      else if (command=="verify" && option=="--target" && target.empty() && i+1<argc) {
        target=argv[++i];if (target!="technical" && target!="web") invalid("/target","expected technical or web");
      }
      else if((command=="audio-tap" || command=="analyze") && option=="--tap" && tap.empty() && i+1<argc) tap=argv[++i];
      else if((command=="analyze" || command=="index-boundaries") && option=="--settings" && analysis_settings.empty() && i+1<argc) analysis_settings=argv[++i];
      else if((command=="index-boundaries" || command=="suggest-cuts") && option=="--clip" && boundary_clip.empty() && i+1<argc) boundary_clip=argv[++i];
      else if((command=="index-boundaries" || command=="suggest-cuts") && option=="--words" && words.empty() && i+1<argc) words=argv[++i];
      else if(command=="suggest-cuts" && option=="--request" && request_file.empty() && i+1<argc) request_file=argv[++i];
      else if(command=="suggest-captions" && option=="--attachment" && attachment_id.empty() && i+1<argc) {
        attachment_id=argv[++i];if (attachment_id.empty()) invalid("/attachment","expected a subtitle attachment ID");
      }
      else if(command=="preview" && option=="--proposal" && proposal.empty() && i+1<argc) proposal=argv[++i];
      else if(command=="index-boundaries" && option=="--map" && !map) map=true;
      else if(command=="analyze" && option=="--cache" && cache.empty() && i+1<argc) cache=argv[++i];
      else if (command=="patch" && option=="--patch" && patch.empty() && i+1<argc) patch=argv[++i];
      else if (command=="patch" && option=="--dry-run" && !dry_run) dry_run=true;
      else if (command=="preview" && option=="--around" && around.empty() && i+1<argc) {
        around=argv[++i];if(around.empty()) invalid("/around","expected a stable clip ID");
      }
      else if(command=="preview" && option=="--around-end" && around.empty() && i+1<argc) {
        around_end=true;around=argv[++i];if(around.empty()) invalid("/around","expected a stable clip ID");
      }
      else if (command=="preview" && option=="--context-frames" && !context_given && i+1<argc) {
        context_given=true;
        context=argument(argv[++i],"/context_frames");
        if (context<1 || context>250) invalid("/context_frames","expected 1..250 context frames");
      }
      else if ((command=="render" || command=="preview") && option=="--scheduler" && scheduler.empty() && i+1<argc) {
        scheduler=argv[++i];
        if (scheduler!="live" && scheduler!="timeline") invalid("/scheduler","expected live or timeline scheduler");
      }
      else if (command=="frame" && option=="--time" && frame_time.empty() && i+1<argc) {
        frame_time=argv[++i];
        if (frame_time.empty()) invalid("/time","expected seconds as an integer or N/D");
      } else if (command=="frame" && option=="--alpha" && alpha.empty() && i+1<argc) {
        alpha=argv[++i];
        if (alpha!="straight" && alpha!="premultiplied") invalid("/alpha","expected straight or premultiplied");
      }
      else if ((command=="render" || command=="preview" || command=="swatch" || command=="layout" || command=="frame") && option=="-o" && output.empty() && i+1<argc)
        output=argv[++i];
      else if ((command=="explain" || command=="swatch" || command=="audio-tap" || command=="frame") && option=="--frame" && frame<0 && i+1<argc)
        frame=argument(argv[++i],"/frame");
      else if (command=="probe" && option=="--video-stream" && stream<0 && i+1<argc) {
        auto value=argument(argv[++i],"/video_stream");
        if (value>std::numeric_limits<int>::max()) invalid("/video_stream","stream index is too large");
        stream=int(value);
      } else if (command=="probe" && option=="--frames" && first<0 && i+1<argc) {
        std::string value=argv[++i]; auto colon=value.find(':');
        if (colon==std::string::npos) invalid("/frames","expected START:END");
        first=argument(value.substr(0,colon),"/frames/start");
        end=argument(value.substr(colon+1),"/frames/end");
      } else invalid("/arguments","unknown or repeated option: "+option);
    }
    if (scheduler=="live") throw Error("unavailable_capability","/scheduler","exact preview/render requires timeline scheduler; live output is unavailable");
    if(context_given && around.empty()) invalid("/around","context frames require --around CLIP_ID");
    if(!proposal.empty() && around.empty()) invalid("/proposal","proposal requires an explicit --around or --around-end boundary");
    Json result;
    auto picture_project=[&] {
      auto project=load_project(argv[2]);
      project.select_layout(layout_id);
      return project;
    };
    const auto preset=delivery_preset(preset_option);
    if (!preset_option.empty()) require_delivery(preset);
    if (command=="layout") {
      auto frame=shape_layout(read_project_document(argv[2]),std::filesystem::path(argv[2]).parent_path());
      if (!output.empty()) save_layout(frame,output);
      result=std::move(frame.report);
    } else if (command=="notes") {
      result=Json::Object{{"ok",true},{"notes",list_review_notes(argv[2])}};
    } else if (command=="note") {
      if (note_id.empty()) invalid("/id","note requires --id ID");
      result=Json::Object{{"ok",true},{"note",read_review_note(argv[2],note_id)}};
    } else if (command=="review-status") result=review_status(argv[2]);
    else if (command=="import-srt") result=import_srt(argv[2]);
    else if (command=="suggest-captions") {
      if (attachment_id.empty()) invalid("/attachment","suggest-captions requires --attachment ID");
      result=suggest_captions(load_project(argv[2],ProjectLoadMode::read_only),attachment_id);
    }
    else if (command=="probe") {
      if (stream>=0 && first<0) invalid("/video_stream","stream selection requires --frames");
      result=probe(argv[2],stream,first,end);
    } else if (command=="patch") {
      if (patch.empty()) invalid("/patch","patch requires --patch FILE");
      result=patch_project(argv[2],patch,dry_run);
    } else if (command=="frame") {
      if (output.empty() || alpha.empty() || (frame<0)==frame_time.empty())
        invalid("/arguments","frame requires one of --time or --frame, --alpha, and -o FILE");
      std::optional<Rational> time;
      if (!frame_time.empty()) {
        const auto slash=frame_time.find('/');
        const auto num=argument(frame_time.substr(0,slash),"/time");
        const auto den=slash==std::string::npos ? 1 : argument(frame_time.substr(slash+1),"/time");
        if (!den) invalid("/time","expected a positive denominator");
        time.emplace(num,den);
      }
      auto project=picture_project();
      result=export_rgba_frame(project,output,time ? *time : project.request(frame).begin,alpha=="premultiplied");
    } else if (command=="swatch") {
      if(frame<0 || output.empty()) invalid("/arguments","swatch requires --frame N and -o DIRECTORY");
      result=swatch(picture_project(),output,frame);
    } else if(command=="suggest-cuts") {
      if(boundary_clip.empty() || request_file.empty()) invalid("/arguments","suggest-cuts requires --clip ID and --request FILE");
      result=suggest_command(load_project(argv[2]),boundary_clip,request_file,words);
    } else if(command=="index-boundaries") {
      if(boundary_clip.empty()) invalid("/arguments","index-boundaries requires --clip ID");
      result=boundary_command(load_project(argv[2]),boundary_clip,analysis_settings,words,map);
    } else if(command=="analyze") {
      if(tap.empty()) invalid("/arguments","analyze requires --tap NAME");
      result=analyze_command(load_project(argv[2]),tap,analysis_settings,cache);
    } else if(command=="audio-tap") {
      if(frame<0 || tap.empty()) invalid("/arguments","audio-tap requires --tap NAME and --frame N");
      result=audio_tap(load_project(argv[2]),tap,frame);
    } else if (command=="validate") {
      if (validation_summary) validation_document=read_project_document(argv[2]);
      auto project=validation_summary
          ? resolve_project(validation_document,argv[2],ProjectLoadMode::regular,MediaVerification::direct,nullptr)
          : load_project(argv[2]);
      validate_subtitle_rasters(project);
      if (!preset_option.empty()) validate_delivery(project,preset);
      result=project.report();
      if (validation_summary)
        result=Json::Object{{"ok",true},{"id",project.document.at("id")},{"revision",project.document.at("revision")}};
      if (!preset_option.empty()) std::get<Json::Object>(result.value)["preset"]=delivery_name(preset);
    }
    else if (command=="verify") {
      result=verify_delivery(picture_project(),output,target);
      std::cout<<editor_report_text(result,json);
      return std::get<bool>(result.at("ok").value) ? 0 : 2;
    }
    else if (command=="explain") {
      if (frame<0) invalid("/frame","explain requires --frame N");
      auto project=picture_project();
      result=project.explain(frame);
      std::get<Json::Object>(result.value)["view"]=project.picture_view();
    }
    else if (command=="render" || command=="preview") {
      if (output.empty()) invalid("/output","preview/render requires -o FILE");
      if(command=="preview" && !around.empty()) {
        Project candidate;
        if(proposal.empty()) candidate=load_project(argv[2]);
        else candidate=load_sequence(patch_project(argv[2],proposal,true).at("project"),std::filesystem::canonical(argv[2]));
        candidate.select_layout(layout_id);
        result=preview_edge_command(candidate,output,around,context,around_end ? "end":"start");
        std::get<Json::Object>(result.value)["view"]=candidate.picture_view();
        if(!proposal.empty()) std::get<Json::Object>(result.value)["proposal"]=Json::Object{{"path",proposal},{"applied",false}};
      } else result=render_command(picture_project(),output,preset);
      std::get<Json::Object>(result.value)["command"]=command;
    }
    else throw Error("unavailable_capability","/command","unsupported edit command: "+command);
    std::cout<<editor_report_text(result,json); return 0;
  } catch (const Error &e) {
    Json::Object error{{"code",e.code},{"field",e.field},{"message",e.message}};
    if (validation_summary) {
      const auto item=validation_item(validation_document,e.field);
      if (!item.empty()) error["item"]=item;
      error["suggestion"]=validation_hint(e);
    }
    std::cout<<editor_report_text(Json::Object{{"ok",false},{"error",std::move(error)}},json_requested);
    return 2;
  } catch (const std::exception &e) {
    std::cout<<editor_report_text(Json::Object{{"ok",false},{"error",Json::Object{{"code","internal_error"},
        {"field",""},{"message",e.what()}}}},json_requested);
    return 3;
  }
}

int cli(int argc,char **argv) { return cli(argc,argv,nullptr); }
}
