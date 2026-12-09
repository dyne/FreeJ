#include "editor/video_index.h"
#include "editor/play_profile.h"
#include "editor/render.h"
#include <iostream>

using namespace freej_edit;
namespace {
Json stamps(const std::vector<FrameStamp> &frames) {
  Json::Array result;
  for (const auto &f:frames) {
    auto value=f.json(); std::get<Json::Object>(value.value)["seek_pts"]=f.seek_pts;
    result.push_back(std::move(value));
  }
  return result;
}
Json stats(const PlayProfile &p) {
  return Json::Object{{"hash_bytes",std::int64_t(p.hash_bytes)},{"scan_frames",std::int64_t(p.index_frames)},
      {"builds",std::int64_t(p.index_builds)},{"disk_hits",std::int64_t(p.index_disk_hits)},
      {"memory_hits",std::int64_t(p.index_memory_hits)},
      {"misses",std::int64_t(p.index_cache_misses)},{"published",std::int64_t(p.index_publications)},
      {"publication_failures",std::int64_t(p.index_publication_failures)}};
}
void report(const MediaInfo &source,int stream,const std::vector<FrameStamp> &frames,PlayProfile &profile) {
  const auto entry=video_index_cache_path({source.digest,stream});
  Json::Array pixels;
  for (auto index: {std::int64_t(frames.size()-1),std::int64_t(0),std::int64_t(frames.size()/2)}) {
    const auto actual=read_picture(source.input_path(),stream,frames,index);
    const auto linear=read_picture(source.input_path(),stream,frames,index,true);
    if (actual.rgb!=linear.rgb) throw std::runtime_error("cached selection differs from linear decode");
    pixels.emplace_back(Json::Object{{"frame",index},{"rgb_sha256",digest_bytes(actual.rgb.data(),actual.rgb.size())}});
  }
  std::cout<<Json(Json::Object{{"ok",true},{"source_digest",source.digest},{"entry",entry ? entry->string() : ""},
      {"frames",stamps(frames)},{"pixels",pixels},{"stats",stats(profile)}}).dump()<<std::endl;
}
}
int main(int argc,char **argv) {
  if (argc!=3) return 2;
  PlayProfile profile(true);
  try {
    const std::string mode=argv[1];
    if (mode=="session") {
      auto project=std::make_unique<Project>(load_project(argv[2],ProjectLoadMode::read_only,MediaVerification::watched));
      std::vector<std::weak_ptr<const std::vector<FrameStamp>>> seen;
      auto before=Json::Object{};
      const auto initial_stats=stats(profile);
      for (const auto &[key,value]:std::get<Json::Object>(initial_stats.value)) before.emplace(key,0);
      const auto snapshot=[&](std::int64_t selected,const std::string &error="") {
        const auto &clip=project->clips.front();
        const auto identify=[&](const VideoIndex &index) {
          std::size_t id=0;
          for (;id<seen.size();++id) if (!seen[id].owner_before(index) && !index.owner_before(seen[id])) break;
          if (id==seen.size()) seen.push_back(index);
          return id;
        };
        for (const auto &part:project->clips) if (part.frames) identify(part.frames);
        const auto id=identify(clip.frames);
        auto source=review_picture_source(*project,project->layouts.front());
        const auto request=project->request(selected);
        const auto picture=source->prepare(request,source->resolve(request));
        auto current=std::get<Json::Object>(stats(profile).value),delta=current;
        for (auto &[key,value]:delta) value=std::get<std::int64_t>(value.value)-std::get<std::int64_t>(before.at(key).value);
        before=std::move(current);
        std::size_t live=0; for (const auto &index:seen) if (!index.expired()) ++live;
        std::cout<<Json(Json::Object{{"ok",error.empty()},{"error",error},{"revision",project->document.at("revision")},
            {"source_digest",clip.source.digest},{"index_id",std::int64_t(id+1)},
            {"retained_indexes",std::int64_t(project->video_indexes.size())},{"live_seen_indexes",std::int64_t(live)},
            {"source_frame",project->explain(selected).at("video")},{"stats",delta},
            {"picture",digest_bytes(reinterpret_cast<const std::uint8_t *>(picture->pixels.data()),picture->pixels.size()*sizeof(picture->pixels.front()))}}).dump()<<std::endl;
      };
      snapshot(0);
      for (std::string action;std::getline(std::cin,action);) {
        if (action.starts_with("seek ")) snapshot(std::stoll(action.substr(5)));
        else if (action=="reload") {
          try {
            auto candidate=std::make_unique<Project>(load_project(argv[2],ProjectLoadMode::read_only,MediaVerification::watched,&project->video_indexes));
            project.swap(candidate); candidate.reset(); snapshot(0);
          } catch (const Error &error) { snapshot(0,error.code); }
        } else return 2;
      }
    } else if (mode=="project" || mode=="offline") {
      const auto verification=mode=="project" ? MediaVerification::watched : MediaVerification::direct;
      auto project=load_project(argv[2],ProjectLoadMode::read_only,verification);
      if (project.clips.empty()) throw std::runtime_error("missing sequence clips");
      const auto &clip=project.clips.front();
      auto source=review_picture_source(project,project.layouts.front());
      Json::Array pictures;
      for (auto index: {std::int64_t(0),project.output_count()/2,project.output_count()-1}) {
        const auto request=project.request(index);
        const auto frame=source->prepare(request,source->resolve(request));
        pictures.emplace_back(Json::Object{{"frame",index},{"pixels_sha256",digest_bytes(
            reinterpret_cast<const std::uint8_t *>(frame->pixels.data()),frame->pixels.size()*sizeof(frame->pixels.front()))}});
      }
      const auto entry=video_index_cache_path({clip.source.digest,clip.stream});
      std::cout<<Json(Json::Object{{"ok",true},{"source_digest",clip.source.digest},{"entry",entry ? entry->string() : ""},
          {"frames",stamps(clip.video_frames())},{"pictures",pictures},{"stats",stats(profile)}}).dump()<<std::endl;
    } else {
      auto source=inspect(argv[2],nullptr,
          mode=="preview-source" ? MediaVerification::preview : MediaVerification::watched);
      if (mode=="pinned") {
        std::cout<<Json(Json::Object{{"opened_digest",source.digest}}).dump()<<std::endl;
        char release; if (!std::cin.get(release) || release!='G') return 2;
      } else if (mode!="source" && mode!="preview-source") return 2;
      auto frames=load_video_index(source,source.first_video);
      report(source,source.first_video,frames,profile);
    }
    return 0;
  } catch (const Error &error) {
    std::cout<<Json(Json::Object{{"ok",false},{"code",error.code},{"field",error.field},
        {"message",error.message},{"stats",stats(profile)}}).dump()<<std::endl;
    return 1;
  } catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 2; }
}
