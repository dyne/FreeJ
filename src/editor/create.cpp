#include "create.h"
#include "project.h"
#include "project_yaml.h"
#include "render.h"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <unistd.h>

namespace freej_edit {
namespace {
[[noreturn]] void bad(const std::string &field,const std::string &message) {
  throw Error("invalid_request",field,message);
}
std::int64_t number(const std::string &text,const std::string &field) {
  std::int64_t value=0;
  const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
  if (text.empty() || parsed.ec!=std::errc() || parsed.ptr!=text.data()+text.size() || value<0)
    bad(field,"expected a nonnegative decimal integer");
  return value;
}
Rational clock(const std::string &text,const std::string &field) {
  const auto slash=text.find('/');
  auto num=number(text.substr(0,slash),field);
  auto den=slash==std::string::npos ? 1 : number(text.substr(slash+1),field);
  if (!den) bad(field,"denominator must be positive");
  return {num,den};
}
struct Input {
  std::string kind,path,asset;
  int stream=-1;
  MediaInfo media;
  Rational begin,end;
  std::vector<FrameStamp> frames;
};
void select(Input &input,const std::string &selection_option="") {
  const auto field="/"+input.kind;
  if (input.path.empty()) {
    if (input.stream>=0) bad(field+"_stream","stream selection requires --"+input.kind);
    return;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(input.path,ec)) bad(field,"expected a local regular media file");
  input.media=inspect(input.path);
  const auto &streams=input.media.streams;
  if (input.stream<0) {
    for (std::size_t n=0;n<streams.size();++n) {
      if (std::get<std::string>(streams[n].at("type").value)!=input.kind ||
          !std::get<bool>(streams[n].at("decodable").value)) continue;
      if (input.stream>=0) bad(field+"_stream","ambiguous input; select an absolute stream index with "+
          (selection_option.empty() ? "--"+input.kind+"-stream" : selection_option));
      input.stream=int(n);
    }
    if (input.stream<0) throw Error("unavailable_capability",field+"_stream","no decodable "+input.kind+" stream");
  }
  if (std::size_t(input.stream)>=streams.size() ||
      std::get<std::string>(streams[input.stream].at("type").value)!=input.kind)
    bad(field+"_stream","absolute stream index does not identify a "+input.kind+" stream");
  if (!std::get<bool>(streams[input.stream].at("decodable").value))
    throw Error("unavailable_capability",field+"_stream","selected decoder is unavailable");
  if (input.kind=="video") {
    input.frames=scan_video(input.media.path,input.stream);
    if (input.frames.empty()) bad(field,"no displayed pictures");
    input.begin=input.frames.front().begin; input.end=input.frames.back().end;
  } else {
    AudioIndex index;
    auto audio=validate_audio(input.media.path,input.stream,{}, {},index);
    if (!audio.has_samples) bad(field,"no decoded sound samples");
    input.begin=audio.origin; input.end=audio.end;
  }
}
struct Pending {
  std::string path;
  ~Pending() { if (!path.empty()) ::unlink(path.c_str()); }
};
Json publish(const std::filesystem::path &target,const Json &document) {
  // The pending file lives beside the destination, so relative asset paths
  // have exactly the same meaning during validation and after publication.
  const auto suffix=is_yaml_project(target) ? target.extension().string() : std::string{};
  Pending pending{(target.parent_path()/(".freej-create-XXXXXX"+suffix)).string()};
  int fd=::mkstemps(pending.path.data(),static_cast<int>(suffix.size()));
  if (fd<0) throw Error("output_error","/project",std::strerror(errno));
  if (::close(fd)<0) throw Error("output_error","/project",std::strerror(errno));
  {
    std::ofstream output(pending.path,std::ios::binary);
    output<<project_document_text(target,document); output.close();
    if (!output) throw Error("output_error","/project","could not write pending sequence");
  }
  auto project=load_project(pending.path);
  auto report=project.report();
  // A hard link is an atomic, no-replace publication on the same filesystem.
  // This also refuses symlinks, directories and simultaneous/retried creates.
  if (::link(pending.path.c_str(),target.c_str())<0)
    throw Error("output_error","/project","could not publish new sequence: "+std::string(std::strerror(errno)));
  std::get<Json::Object>(report.value)["path"]=target.string();
  return report;
}
}

int create_command(int argc,char **argv) {
  if (argc<4) bad("/arguments","expected create NEW_PROJECT --video FILE and/or --audio FILE and a range");
  Input video{"video"},audio{"audio"};
  Rational start,duration,fps(25);
  bool json=false,start_given=false,duration_given=false,fps_given=false,size_given=false;
  std::int64_t first=-1,last=-1,width=640,height=360;
  for (int n=3;n<argc;++n) {
    const std::string option=argv[n];
    const auto value=[&]() { if (++n>=argc) bad("/arguments","missing value for "+option); return std::string(argv[n]); };
    if (option=="--json" && !json) json=true;
    else if (option=="--video" && video.path.empty()) video.path=value();
    else if (option=="--audio" && audio.path.empty()) audio.path=value();
    else if ((option=="--video-stream" && video.stream<0) || (option=="--audio-stream" && audio.stream<0)) {
      auto index=number(value(),option=="--video-stream" ? "/video_stream" : "/audio_stream");
      if (index>std::numeric_limits<int>::max()) bad("/arguments","stream index is too large");
      (option=="--video-stream" ? video : audio).stream=int(index);
    } else if (option=="--start" && !start_given) { start_given=true; start=clock(value(),"/start"); }
    else if (option=="--duration" && !duration_given) { duration_given=true; duration=clock(value(),"/duration"); }
    else if (option=="--fps" && !fps_given) { fps_given=true; fps=clock(value(),"/cadence"); }
    else if (option=="--size" && !size_given) {
      size_given=true; width=number(value(),"/canvas/width"); height=number(value(),"/canvas/height");
    } else if (option=="--frames" && first<0) {
      const auto range=value(); const auto colon=range.find(':');
      if (colon==std::string::npos) bad("/frames","expected START:END");
      first=number(range.substr(0,colon),"/frames/start"); last=number(range.substr(colon+1),"/frames/end");
    } else bad("/arguments","unknown or repeated option: "+option);
  }
  if (video.path.empty() && audio.path.empty()) bad("/arguments","supply --video, --audio, or both");
  if (first>=0 && (start_given || duration_given || video.path.empty()))
    bad("/frames","frame range requires video and excludes --start/--duration");
  if (first<0 && (!duration_given || !duration.num)) bad("/duration","a positive --duration is required");
  if (!fps.num || Rational(240)<fps) bad("/cadence","expected positive cadence <=240");
  if (!width || !height || width>4096 || height>4096) bad("/canvas","expected width and height in 1..4096");
  auto requested=std::filesystem::absolute(argv[2]);
  if (!requested.filename().empty() && !requested.has_extension()) requested+=".yaml";
  std::error_code ec;
  const auto parent=std::filesystem::canonical(requested.parent_path(),ec);
  if (ec) throw Error("output_error","/project","destination directory is unavailable: "+ec.message());
  const auto target=parent/requested.filename();
  if (std::filesystem::symlink_status(target,ec).type()!=std::filesystem::file_type::not_found)
    throw Error("output_error","/project","new sequence path already exists or is inaccessible");
  select(video); select(audio);
  const bool shared=!video.path.empty() && !audio.path.empty() && video.media.path==audio.media.path;
  Rational video_begin,video_end,audio_begin,audio_end,origin;
  if (first>=0) {
    if (last<=first || std::uint64_t(last)>video.frames.size()) bad("/frames","range exceeds decoded video handles");
    video_begin=video.frames[first].begin; video_end=video.frames[last-1].end;
    duration=video_end-video_begin;
    audio_begin=shared ? video_begin : audio.begin;
    audio_end=audio_begin+duration;
    origin=video_begin;
  } else {
    origin=shared ? std::min(video.begin,audio.begin) : video.begin;
    video_begin=(shared ? origin : video.begin)+start; video_end=video_begin+duration;
    audio_begin=(shared ? origin : audio.begin)+start; audio_end=audio_begin+duration;
    origin=origin+start;
  }
  Json::Array assets,tracks,clips;
  std::map<std::filesystem::path,std::string> ids;
  const auto add=[&](Input &input,Rational begin,Rational end) {
    if (input.path.empty()) return;
    auto at=Rational();
    if (shared) {
      // Each stream may naturally begin/end inside the common interval.
      at=std::max(begin,input.begin)-origin;
      begin=std::max(begin,input.begin); end=std::min(end,input.end);
    }
    if (!(begin<end) || begin<input.begin || input.end<end)
      bad("/range","selected "+input.kind+" range exceeds decoded source handles");
    const auto [it,inserted]=ids.emplace(input.media.path,"asset-"+std::to_string(ids.size()+1));
    if (inserted) assets.emplace_back(Json::Object{{"id",it->second},
        {"path",input.media.path.lexically_relative(target.parent_path()).generic_string()}});
    const Json zero=Rational().json();
    tracks.emplace_back(Json::Object{{"id",input.kind},{"kind",input.kind}});
    clips.emplace_back(Json::Object{{"id",input.kind+"-1"},{"asset",it->second},{"track",input.kind},
        {"stream",input.stream},{"at",at.json()},
        {"range",Json::Object{{"unit","time"},{"start",begin.json()},{"end",end.json()}}},
        {"fade_in",zero},{"fade_out",zero},
        {"transform",input.kind=="video" ? Json(Json::Object{{"fit","fit"},{"crop",nullptr},{"rotation",0}}) : Json()}});
  };
  if (shared && std::max(video.end,audio.end)<(first>=0 ? video_end : origin+duration))
    bad("/range","requested range exceeds decoded source handles");
  add(video,video_begin,video_end); add(audio,audio_begin,audio_end);
  Json document=Json::Object{{"format","freej-edit"},{"version",2},{"id","sequence"},{"revision",1},
      {"assets",std::move(assets)},{"tracks",std::move(tracks)},{"clips",std::move(clips)},
      {"canvas",Json::Object{{"width",width},{"height",height}}},{"cadence",fps.json()},
      {"audio",Json::Object{{"sample_rate",48000},{"channels",2}}}};
  std::cout<<editor_report_text(publish(target,document),json);
  return 0;
}

int append_command(int argc,char **argv) {
  if (argc<4) bad("/arguments","expected append PROJECT --track ID --input FILE --expected-revision N and a range");
  Input input;
  std::string track,id;
  Rational start,duration,at;
  std::int64_t expected=0,first=-1,last=-1;
  bool json=false,dry_run=false,start_given=false,duration_given=false,at_given=false,at_end=true;
  for (int n=3;n<argc;++n) {
    const std::string option=argv[n];
    const auto value=[&]() { if (++n>=argc) bad("/arguments","missing value for "+option); return std::string(argv[n]); };
    if (option=="--json" && !json) json=true;
    else if (option=="--dry-run" && !dry_run) dry_run=true;
    else if (option=="--track" && track.empty()) track=value();
    else if (option=="--id" && id.empty()) id=value();
    else if (option=="--input" && input.path.empty()) input.path=value();
    else if (option=="--expected-revision" && !expected) expected=number(value(),"/expected_revision");
    else if (option=="--stream" && input.stream<0) {
      auto index=number(value(),"/stream");
      if (index>std::numeric_limits<int>::max()) bad("/stream","stream index is too large");
      input.stream=int(index);
    } else if (option=="--start" && !start_given) { start_given=true; start=clock(value(),"/start"); }
    else if (option=="--duration" && !duration_given) { duration_given=true; duration=clock(value(),"/duration"); }
    else if (option=="--at" && !at_given) {
      at_given=true; const auto text=value(); at_end=text=="end";
      if (!at_end) at=clock(text,"/at");
    } else if (option=="--frames" && first<0) {
      const auto range=value(); const auto colon=range.find(':');
      if (colon==std::string::npos) bad("/frames","expected START:END");
      first=number(range.substr(0,colon),"/frames/start"); last=number(range.substr(colon+1),"/frames/end");
    } else bad("/arguments","unknown or repeated option: "+option);
  }
  if (track.empty() || input.path.empty() || !expected)
    bad("/arguments","append requires --track, --input and positive --expected-revision");
  if (first>=0 && (start_given || duration_given)) bad("/frames","frame range excludes --start/--duration");
  if (first<0 && (!duration_given || !duration.num)) bad("/duration","a positive --duration is required");
  auto project=load_project(argv[2],ProjectLoadMode::read_only);
  if (!project.sequence) throw Error("unavailable_capability","/project","append requires a version-2 sequence");
  if (std::get<std::int64_t>(project.document.at("revision").value)!=expected)
    throw Error("stale_revision","/patch/expected_revision","saved revision changed; append is not applied twice");
  const auto &tracks=std::get<Json::Array>(project.document.at("tracks").value);
  const auto found=std::find_if(tracks.begin(),tracks.end(),[&](const Json &value) {return std::get<std::string>(value.at("id").value)==track;});
  if (found==tracks.end()) bad("/track","unknown track ID");
  input.kind=std::get<std::string>(found->at("kind").value);
  if (first>=0 && input.kind!="video") bad("/frames","audio requires a time range");
  select(input,"--stream");
  auto begin=input.begin+start,end=begin+duration;
  if (first>=0) {
    if (last<=first || std::uint64_t(last)>input.frames.size()) bad("/frames","range exceeds decoded video handles");
    begin=input.frames[first].begin; end=input.frames[last-1].end;
  }
  if (!(begin<end) || begin<input.begin || input.end<end) bad("/range","range exceeds decoded source handles");
  if (at_end) for (const auto &clip:project.clips) if (clip.track==track)
    at=std::max(at,clip.at+clip.end-clip.begin);
  std::set<std::string> ids;
  const auto collect=[&](auto &self,const Json &value)->void {
    if (const auto *object=std::get_if<Json::Object>(&value.value)) {
      for (const auto &[key,entry]:*object) {
        if (key=="id") if (const auto *name=std::get_if<std::string>(&entry.value)) ids.insert(*name);
        self(self,entry);
      }
    } else if (const auto *array=std::get_if<Json::Array>(&value.value)) for (const auto &entry:*array) self(self,entry);
  };
  collect(collect,project.document);
  const auto fresh=[&](const std::string &prefix) {
    std::int64_t n=1; while (ids.count(prefix+std::to_string(n))) ++n;
    auto name=prefix+std::to_string(n); ids.insert(name); return name;
  };
  if (id.empty()) id=fresh("clip-");
  else if (!ids.insert(id).second) bad("/id","clip ID must be globally unique");
  std::string asset_id;
  for (const auto &asset:std::get<Json::Array>(project.document.at("assets").value)) {
    const auto path=project.project_path.parent_path()/std::get<std::string>(asset.at("path").value);
    if (std::filesystem::canonical(path)==input.media.path) { asset_id=std::get<std::string>(asset.at("id").value); break; }
  }
  Json asset;
  if (asset_id.empty()) {
    asset_id=fresh("asset-");
    asset=Json::Object{{"id",asset_id},{"path",input.media.path.lexically_relative(project.project_path.parent_path()).generic_string()}};
  }
  const auto zero=Rational().json();
  Json entry=Json::Object{{"id",id},{"asset",asset_id},{"track",track},{"stream",input.stream},{"at",at.json()},
      {"range",Json::Object{{"unit","time"},{"start",begin.json()},{"end",end.json()}}},
      {"fade_in",zero},{"fade_out",zero},
      {"transform",input.kind=="video" ? Json(Json::Object{{"fit","fit"},{"crop",nullptr},{"rotation",0}}) : Json()}};
  Json request=Json::Object{{"format","freej-edit-patch"},{"version",1},{"expected_revision",expected},
      {"operations",Json::Array{Json::Object{{"op","append"},{"clip",entry},{"asset",asset}}}}};
  auto result=apply_project_patch(argv[2],request,dry_run);
  auto &report=std::get<Json::Object>(result.value);
  report["command"]="append"; report["clip"]=id; report["track"]=track; report["patch"]=request;
  std::cout<<editor_report_text(result,json);
  return 0;
}
}
