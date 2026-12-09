#ifndef FREEJ_EDITOR_VIDEO_INDEX_H
#define FREEJ_EDITOR_VIDEO_INDEX_H
#include "media.h"
#include <optional>
#include <span>
#include <map>
#include <set>
#include <tuple>

namespace freej_edit {
struct VideoIndexKey {
  // The caller must establish this full source digest from the opened input.
  // Path metadata and a cache checksum do not establish source identity.
  std::string source_digest;
  int stream=-1; // Absolute container stream index, never video ordinal.
};
std::string video_index_compatibility();
std::optional<std::filesystem::path> video_index_cache_root();
std::optional<std::filesystem::path> video_index_cache_path(const VideoIndexKey &key);
// Empty encoding / nullopt mean an ordinary disposable-cache miss. No source
// or cache is changed here. Publication and source continuity belong to callers.
std::vector<std::uint8_t> encode_video_index(const VideoIndexKey &key,const std::vector<FrameStamp> &frames);
std::optional<std::vector<FrameStamp>> decode_video_index(std::span<const std::uint8_t> bytes,const VideoIndexKey &key);
std::optional<std::vector<FrameStamp>> read_video_index(const std::filesystem::path &entry,const VideoIndexKey &key);
// For watched interactive/review sources only. A complete digest is checked
// again after lookup/build and before publication; source errors propagate.
std::vector<FrameStamp> load_video_index(const MediaInfo &source,int stream);
using VideoIndex=std::shared_ptr<const std::vector<FrameStamp>>;
// One active or staged project's immutable indexes. Loading a candidate reads
// its predecessor without adding entries to it; discarding the candidate drops
// its new indexes. Only source/stream/compatibility identities are retained.
class VideoIndexes {
public:
  VideoIndex load(const MediaInfo &source,int stream,const VideoIndexes *retained=nullptr);
  std::size_t size() const { return entries_.size(); }
private:
  using Key=std::tuple<std::string,int,std::string>;
  std::map<Key,VideoIndex> entries_;
  std::set<const ReviewInput *> verified_inputs_;
};
}
#endif
