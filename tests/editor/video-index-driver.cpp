#include "editor/video_index.h"
#include <fstream>
#include <iostream>

using namespace freej_edit;
namespace {
void require(bool value,const char *message) { if (!value) throw std::runtime_error(message); }
Json stamps(const std::vector<FrameStamp> &frames) {
  Json::Array result;
  for (const auto &f:frames) {
    auto value=f.json(); std::get<Json::Object>(value.value)["seek_pts"]=f.seek_pts; result.push_back(std::move(value));
  }
  return result;
}
void equal(const std::vector<FrameStamp> &actual,const std::vector<FrameStamp> &expected) {
  require(actual.size()==expected.size(),"cached frame count differs");
  for (std::size_t n=0;n<actual.size();++n) {
    const auto &a=actual[n],&b=expected[n];
    require(a.index==b.index && a.pts==b.pts && a.duration==b.duration && a.time_base==b.time_base &&
        a.begin==b.begin && a.end==b.end && a.key_frame==b.key_frame && a.seek_pts==b.seek_pts,
        "loaded field differs from scanner");
  }
}
}
int main(int argc,char **argv) {
  try {
    require(argc>=2,"missing mode");
    const std::string mode=argv[1];
    if (mode=="root") {
      VideoIndexKey key{std::string(64,'a'),0}; const auto root=video_index_cache_root(),entry=video_index_cache_path(key);
      require(root && entry,"missing cache location");
      require(!video_index_cache_path({"../escape",0}) && !video_index_cache_path({std::string(64,'a'),-1}),"invalid cache key accepted");
      std::cout<<Json(Json::Object{{"root",root->string()},{"entry",entry->string()}}).dump()<<'\n'; return 0;
    }
    require(argc==5,"expected mode, source/digest, stream, entry");
    const auto stream=std::stoi(argv[3]); const std::filesystem::path entry=argv[4];
    if (mode=="load") {
      auto loaded=read_video_index(entry,{argv[2],stream});
      std::cout<<Json(Json::Object{{"hit",bool(loaded)},{"frames",loaded ? stamps(*loaded) : Json()}}).dump()<<'\n'; return 0;
    }
    require(mode=="scan","unknown mode");
    const std::filesystem::path source=argv[2];
    const VideoIndexKey key{digest_file(source),stream};
    auto frames=scan_video(source,stream); auto bytes=encode_video_index(key,frames);
    require(!frames.empty() && !bytes.empty(),"scanner result was not encodable");
    auto decoded=decode_video_index(bytes,key); require(bool(decoded),"encoded entry was rejected"); equal(*decoded,frames);
    { std::ofstream out(entry,std::ios::binary); out.write(reinterpret_cast<const char *>(bytes.data()),bytes.size()); require(bool(out),"could not write fixture entry"); }
    auto loaded=read_video_index(entry,key); require(bool(loaded),"disk entry was rejected"); equal(*loaded,frames);
    Json::Array pictures;
    // Nonmonotonic selected seeks from the loaded anchors vs full linear decode.
    for (auto index: {std::int64_t(frames.size()-1),std::int64_t(0),std::int64_t(frames.size()/2)}) {
      const auto actual=read_picture(source,stream,*loaded,index),linear=read_picture(source,stream,frames,index,true);
      require(actual.width==linear.width && actual.height==linear.height && actual.rgb==linear.rgb,"cached seek differs from linear picture oracle");
      pictures.emplace_back(Json::Object{{"index",index},{"rgb_sha256",digest_bytes(actual.rgb.data(),actual.rgb.size())}});
    }
    auto invalid=frames; invalid.back().seek_pts++;
    require(encode_video_index(key,invalid).empty(),"invalid in-memory anchor was encoded");
    require(encode_video_index({"bad",stream},frames).empty(),"invalid digest was encoded");
    require(encode_video_index(key,{}).empty(),"empty index was encoded");
    std::cout<<Json(Json::Object{{"digest",key.source_digest},{"compatibility",video_index_compatibility()},
        {"frames",stamps(frames)},{"pictures",pictures}}).dump()<<'\n';
    return 0;
  } catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
}
