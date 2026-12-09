#include "video_index.h"
#include "review_inputs.h"
#include "play_profile.h"
#include "play_progress.h"
#include "preview_index.h"
#include "local_write.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <numeric>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}

namespace freej_edit {
namespace {
constexpr std::array<std::uint8_t,8> magic={'F','J','V','I','D','X','\r','\n'};
constexpr std::array<std::uint8_t,8> checkpoint_magic={'F','J','V','P','F','X','\r','\n'};
constexpr std::array<std::uint8_t,8> audio_magic={'F','J','A','I','D','X','\r','\n'};
constexpr std::array<std::uint8_t,8> audio_checkpoint_magic={'F','J','A','P','F','X','\r','\n'};
constexpr std::uint64_t version=1;
constexpr std::size_t header_bytes=160,frame_bytes=88,checksum_bytes=64;
constexpr std::size_t max_frames=2000000;
constexpr std::size_t max_bytes=header_bytes+max_frames*frame_bytes+checksum_bytes;
bool digest_valid(const std::string &value) {
  return value.size()==64 && std::all_of(value.begin(),value.end(),[](char c) {
    return (c>='0' && c<='9') || (c>='a' && c<='f');
  });
}
bool key_valid(const VideoIndexKey &key) { return key.stream>=0 && digest_valid(key.source_digest); }
void integer(std::vector<std::uint8_t> &out,std::uint64_t value) {
  for (unsigned n=0;n<8;++n) out.push_back(std::uint8_t(value>>(n*8)));
}
std::uint64_t integer(std::span<const std::uint8_t> bytes,std::size_t &offset) {
  std::uint64_t result=0;
  for (unsigned n=0;n<8;++n) result|=std::uint64_t(bytes[offset++])<<(n*8);
  return result;
}
std::int64_t signed_integer(std::span<const std::uint8_t> bytes,std::size_t &offset) {
  return std::bit_cast<std::int64_t>(integer(bytes,offset));
}
void text(std::vector<std::uint8_t> &out,const std::string &value) { out.insert(out.end(),value.begin(),value.end()); }
std::string text(std::span<const std::uint8_t> bytes,std::size_t &offset) {
  std::string result(reinterpret_cast<const char *>(bytes.data()+offset),64); offset+=64; return result;
}
void rational(std::vector<std::uint8_t> &out,Rational value) {
  integer(out,std::bit_cast<std::uint64_t>(value.num)); integer(out,std::uint64_t(value.den));
}
Rational rational(std::span<const std::uint8_t> bytes,std::size_t &offset) {
  const auto num=signed_integer(bytes,offset),den=signed_integer(bytes,offset);
  Rational value(num,den);
  // Reject noncanonical rationals instead of silently normalizing corrupt data.
  if (value.num!=num || value.den!=den) throw Error("invalid_request","","noncanonical cached clock");
  return value;
}
bool frames_valid(const std::vector<FrameStamp> &frames,bool complete) {
  if (frames.empty() || frames.size()>max_frames) return false;
  std::size_t previous_key=0,last_key=0;
  const auto canonical=[](Rational r) {
    return r.num!=std::numeric_limits<std::int64_t>::min() && r.den>0 &&
        std::gcd(r.num,r.den)==1;
  };
  for (std::size_t i=0;i<frames.size();++i) {
    const auto &f=frames[i];
    if (f.index!=std::int64_t(i) || f.pts==std::numeric_limits<std::int64_t>::min() ||
        !canonical(f.time_base) || f.time_base.num<=0 || f.time_base.num>std::numeric_limits<int>::max() ||
        f.time_base.den>std::numeric_limits<int>::max() || !canonical(f.begin) || !canonical(f.end) ||
        !(f.time_base==frames.front().time_base) || !(f.begin==Rational(f.pts)*f.time_base) || !(f.begin<f.end)) return false;
    if (i && (!(frames[i-1].begin<f.begin) || !(frames[i-1].end==f.begin))) return false;
    if (f.key_frame) { previous_key=last_key; last_key=i; }
    if (f.seek_pts!=frames[previous_key].pts) return false;
    if (complete && i+1==frames.size() && f.duration>0 && !(f.end==f.begin+Rational(f.duration)*f.time_base)) return false;
  }
  return true;
}
struct CacheFile {
  int fd=-1;
  std::string pending;
  ~CacheFile() {
    if (fd>=0) ::close(fd);
    if (!pending.empty()) ::unlink(pending.c_str());
  }
};
// Stage a whole entry before its final source verification. Cache failures are
// disposable, but source verification always runs and its errors escape.
bool publish(const std::optional<std::filesystem::path> &entry,const std::vector<std::uint8_t> &bytes,
    const MediaInfo &source,bool full_verification) {
  CacheFile file;
  const bool ready=[&] {
    if (!entry || bytes.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(entry->parent_path(),error);
    if (error) return false;
    auto name=(entry->parent_path()/".freej-video-index-XXXXXX").string();
    file.fd=::mkstemp(name.data());
    if (file.fd<0) return false;
    file.pending=std::move(name);
    if (::fcntl(file.fd,F_SETFD,FD_CLOEXEC)<0) return false;
    std::size_t offset=0;
    while (offset<bytes.size()) {
      const auto count=::write(file.fd,bytes.data()+offset,bytes.size()-offset);
      if (count<0 && errno==EINTR) continue;
      if (count<=0) return false;
      offset+=std::size_t(count);
    }
    if (::fsync(file.fd)<0) return false;
    const auto fd=file.fd; file.fd=-1;
    return ::close(fd)==0;
  }();
  if (full_verification) source.review_input->verify_digest(source.digest);
  else source.review_input->verify();
  if (!ready) return false;
  const bool published=::rename(file.pending.c_str(),entry->c_str())==0;
  if (published) file.pending.clear();
  source.review_input->verify();
  return published;
}
}

std::string video_index_compatibility() {
  // Include runtime library identities/configurations, not just compile headers.
  // Increment the format version whenever scanner/anchor semantics change.
  static const auto identity=[] {
    const std::string value="freej-video-index-1\n"+std::to_string(avcodec_version())+"\n"+
        avcodec_configuration()+"\n"+std::to_string(avformat_version())+"\n"+
        avformat_configuration()+"\n"+std::to_string(avutil_version())+"\n"+avutil_configuration();
    return digest_bytes(reinterpret_cast<const std::uint8_t *>(value.data()),value.size());
  }();
  return identity;
}
std::optional<std::filesystem::path> video_index_cache_root() {
  const auto absolute_env=[](const char *name) -> std::optional<std::filesystem::path> {
    const auto *value=std::getenv(name);
    if (value && *value && std::filesystem::path(value).is_absolute()) return std::filesystem::path(value);
    return std::nullopt;
  };
  auto root=absolute_env("XDG_CACHE_HOME");
  if (!root) {
    auto home=absolute_env("HOME");
    if (!home) {
      // HOME can be absent in an otherwise valid login session.
      std::array<char,16384> storage{}; passwd entry{},*result=nullptr;
      if (getpwuid_r(getuid(),&entry,storage.data(),storage.size(),&result)==0 && result && entry.pw_dir &&
          std::filesystem::path(entry.pw_dir).is_absolute()) home=std::filesystem::path(entry.pw_dir);
    }
    if (!home) return std::nullopt;
    root=*home/".cache";
  }
  return *root/"freej"/"video-index"/"v1";
}
std::optional<std::filesystem::path> video_index_cache_path(const VideoIndexKey &key) {
  if (!key_valid(key)) return std::nullopt;
  const auto root=video_index_cache_root();
  if (!root) return std::nullopt;
  return *root/(key.source_digest+"-"+std::to_string(key.stream)+"-"+video_index_compatibility()+".fjvi");
}
std::vector<std::uint8_t> encode_video_index(const VideoIndexKey &key,const std::vector<FrameStamp> &frames,bool complete) {
  try {
    if (!key_valid(key) || !frames_valid(frames,complete)) return {};
    const auto &signature=complete ? magic : checkpoint_magic;
    std::vector<std::uint8_t> out; out.reserve(header_bytes+frames.size()*frame_bytes+checksum_bytes);
    out.insert(out.end(),signature.begin(),signature.end()); integer(out,version);
    text(out,video_index_compatibility()); text(out,key.source_digest);
    integer(out,std::uint64_t(key.stream)); integer(out,frames.size());
    for (const auto &f:frames) {
      integer(out,std::uint64_t(f.index)); integer(out,std::bit_cast<std::uint64_t>(f.pts));
      integer(out,std::bit_cast<std::uint64_t>(f.duration)); rational(out,f.time_base);
      rational(out,f.begin); rational(out,f.end); integer(out,f.key_frame ? 1 : 0);
      integer(out,std::bit_cast<std::uint64_t>(f.seek_pts));
    }
    const auto checksum=digest_bytes(out.data(),out.size()); text(out,checksum); return out;
  } catch (const Error &) { return {}; }
  catch (const std::bad_alloc &) { return {}; }
}
std::optional<std::vector<FrameStamp>> decode_video_index(std::span<const std::uint8_t> bytes,const VideoIndexKey &key,bool complete) {
  try {
    const auto &signature=complete ? magic : checkpoint_magic;
    if (!key_valid(key) || bytes.size()<header_bytes+checksum_bytes || bytes.size()>max_bytes ||
        !std::equal(signature.begin(),signature.end(),bytes.begin())) return std::nullopt;
    std::size_t offset=magic.size();
    if (integer(bytes,offset)!=version || text(bytes,offset)!=video_index_compatibility() ||
        text(bytes,offset)!=key.source_digest || integer(bytes,offset)!=std::uint64_t(key.stream)) return std::nullopt;
    const auto count=integer(bytes,offset);
    if (!count || count>max_frames || bytes.size()!=header_bytes+count*frame_bytes+checksum_bytes) return std::nullopt;
    const auto payload_size=bytes.size()-checksum_bytes;
    auto checksum_offset=payload_size;
    const auto checksum=digest_bytes(bytes.data(),payload_size);
    if (checksum!=text(bytes,checksum_offset)) return std::nullopt;
    std::vector<FrameStamp> frames; frames.reserve(std::size_t(count));
    for (std::uint64_t n=0;n<count;++n) {
      FrameStamp f;
      f.index=signed_integer(bytes,offset); f.pts=signed_integer(bytes,offset); f.duration=signed_integer(bytes,offset);
      f.time_base=rational(bytes,offset); f.begin=rational(bytes,offset); f.end=rational(bytes,offset);
      const auto key_flag=integer(bytes,offset); if (key_flag>1) return std::nullopt;
      f.key_frame=key_flag!=0; f.seek_pts=signed_integer(bytes,offset); frames.push_back(f);
    }
    if (!frames_valid(frames,complete)) return std::nullopt;
    return frames;
  } catch (const Error &) { return std::nullopt; }
  catch (const std::bad_alloc &) { return std::nullopt; }
}
static std::optional<std::vector<std::uint8_t>> read_cache_bytes(const std::filesystem::path &entry) {
  try {
    // O_NONBLOCK prevents a FIFO open from waiting for a writer. Inspect the
    // opened object, not a racy pathname stat, before allocating or reading.
    CacheFile file; file.fd=::open(entry.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    struct stat status{};
    if (file.fd<0 || ::fstat(file.fd,&status)<0 || !S_ISREG(status.st_mode) ||
        status.st_size<off_t(header_bytes+checksum_bytes) || status.st_size>off_t(max_bytes)) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(status.st_size));
    std::size_t offset=0;
    while (offset<bytes.size()) {
      const auto count=::read(file.fd,bytes.data()+offset,bytes.size()-offset);
      if (count<0 && errno==EINTR) continue;
      if (count<=0) return std::nullopt;
      offset+=std::size_t(count);
    }
    char extra;
    ssize_t tail;
    do { tail=::read(file.fd,&extra,1); } while (tail<0 && errno==EINTR);
    if (tail!=0) return std::nullopt;
    return bytes;
  } catch (const std::bad_alloc &) { return std::nullopt; }
}
std::optional<std::vector<FrameStamp>> read_video_index(const std::filesystem::path &entry,const VideoIndexKey &key,bool complete) {
  if (auto bytes=read_cache_bytes(entry)) return decode_video_index(*bytes,key,complete);
  return std::nullopt;
}

static std::optional<std::filesystem::path> checkpoint_path(const VideoIndexKey &key,bool audio,bool complete) {
  auto entry=video_index_cache_path(key);
  if (entry && audio) entry->replace_extension(complete ? ".fjai" : ".fjap");
  else if (entry && !complete) entry->replace_extension(".fjvp");
  return entry;
}

static std::unique_ptr<LocalWriteLock> lock_checkpoint(const std::filesystem::path &entry) {
  std::error_code error;
  std::filesystem::create_directories(entry.parent_path(),error);
  if (error) return {};
  try { return std::make_unique<LocalWriteLock>(entry,"/cache","/cache","preview checkpoint"); }
  catch (const Error &) { return {}; }
}

std::optional<std::vector<FrameStamp>> read_video_checkpoint(const MediaInfo &source,int stream) {
  const VideoIndexKey key{source.digest,stream};
  const auto entry=checkpoint_path(key,false,false);
  if (entry) return read_video_index(*entry,key,false);
  return std::nullopt;
}

bool store_preview_video_index(const MediaInfo &source,int stream,const std::vector<FrameStamp> &frames,bool complete) {
  const VideoIndexKey key{source.digest,stream};
  const auto checkpoint=checkpoint_path(key,false,false);
  const auto entry=checkpoint_path(key,false,complete);
  if (!checkpoint || frames.empty()) return false;
  auto lock=lock_checkpoint(*checkpoint);
  if (!lock) return false;
  if (!complete) {
    if (const auto previous=read_video_checkpoint(source,stream);previous && previous->size()>=frames.size()) return false;
    const auto full=checkpoint_path(key,false,true);
    if (full && read_video_index(*full,key)) return false;
  }
  const bool stored=publish(entry,encode_video_index(key,frames,complete),source,false);
  if (stored && complete) {
    std::error_code ignored;
    std::filesystem::remove(*checkpoint,ignored);
  }
  return stored;
}

std::optional<AudioIndex> read_preview_audio_index(const MediaInfo &source,int stream,bool complete) {
  const VideoIndexKey key{source.digest,stream};
  const auto entry=checkpoint_path(key,true,complete);
  if (!entry) return std::nullopt;
  const auto file=read_cache_bytes(*entry);
  constexpr std::size_t audio_header=header_bytes+8,audio_frame=56;
  if (!file || file->size()<audio_header+checksum_bytes) return std::nullopt;
  const std::span<const std::uint8_t> bytes=*file;
  const auto &signature=complete ? audio_magic : audio_checkpoint_magic;
  if (!std::equal(signature.begin(),signature.end(),bytes.begin())) return std::nullopt;
  try {
    std::size_t offset=signature.size();
    if (integer(bytes,offset)!=version || text(bytes,offset)!=video_index_compatibility() ||
        text(bytes,offset)!=key.source_digest || integer(bytes,offset)!=std::uint64_t(stream)) return std::nullopt;
    const auto count=integer(bytes,offset),independent=integer(bytes,offset);
    if (!count || count>max_frames || independent>1 ||
        bytes.size()!=audio_header+count*audio_frame+checksum_bytes) return std::nullopt;
    auto checksum_offset=bytes.size()-checksum_bytes;
    const auto checksum=digest_bytes(bytes.data(),checksum_offset);
    if (checksum!=text(bytes,checksum_offset)) return std::nullopt;
    AudioIndex index;
    index.independent=independent;
    index.frames.reserve(count);
    Rational end;
    for (std::size_t i=0;i<count;++i) {
      const auto pts=signed_integer(bytes,offset);
      const auto begin=rational(bytes,offset);
      const auto samples=integer(bytes,offset),rate=integer(bytes,offset),skip=integer(bytes,offset),discard=integer(bytes,offset);
      if (pts==std::numeric_limits<std::int64_t>::min() || samples>std::numeric_limits<int>::max() ||
          !rate || rate>std::numeric_limits<int>::max() || skip>samples || discard>samples-skip ||
          (index.independent && (skip || discard || (i && pts<=index.frames.back().pts))) ||
          (i && begin<end)) return std::nullopt;
      if (!index.minimum_sample_rate || rate<std::uint64_t(index.minimum_sample_rate)) index.minimum_sample_rate=int(rate);
      end=begin+Rational(samples,rate);
      index.frames.push_back({pts,begin,int(samples),int(rate),int(skip),int(discard)});
    }
    return index;
  } catch (const Error &) { return std::nullopt; }
  catch (const std::bad_alloc &) { return std::nullopt; }
}

bool store_preview_audio_index(const MediaInfo &source,int stream,const AudioIndex &index,bool complete) {
  const VideoIndexKey key{source.digest,stream};
  const auto checkpoint=checkpoint_path(key,true,false);
  const auto entry=checkpoint_path(key,true,complete);
  if (!checkpoint || index.frames.empty() || index.frames.size()>max_frames) return false;
  auto lock=lock_checkpoint(*checkpoint);
  if (!lock) return false;
  if (!complete) {
    if (const auto previous=read_preview_audio_index(source,stream,false);
        previous && previous->frames.size()>=index.frames.size()) return false;
    if (read_preview_audio_index(source,stream,true)) return false;
  }
  const auto &signature=complete ? audio_magic : audio_checkpoint_magic;
  std::vector<std::uint8_t> out(signature.begin(),signature.end());
  out.reserve(header_bytes+8+index.frames.size()*56+checksum_bytes);
  integer(out,version);
  text(out,video_index_compatibility()); text(out,key.source_digest);
  integer(out,std::uint64_t(stream)); integer(out,index.frames.size()); integer(out,index.independent);
  for (const auto &frame:index.frames) {
    integer(out,std::bit_cast<std::uint64_t>(frame.pts)); rational(out,frame.begin);
    integer(out,frame.samples); integer(out,frame.rate); integer(out,frame.skip); integer(out,frame.discard);
  }
  const auto checksum=digest_bytes(out.data(),out.size()); text(out,checksum);
  const bool stored=publish(entry,out,source,false);
  if (stored && complete) {
    std::error_code ignored;
    std::filesystem::remove(*checkpoint,ignored);
  }
  return stored;
}

static std::vector<FrameStamp> load_video_index(const MediaInfo &source,int stream,bool build) {
  if (!source.review_input) return scan_video(source.input_path(),stream);
  source.review_input->verify();
  const VideoIndexKey key{source.digest,stream};
  const auto entry=video_index_cache_path(key);
  PlayProgress::Phase lookup("looking up video index in disk cache",source.path);
  auto *profile=PlayProfile::active;
  if (entry) if (auto frames=read_video_index(*entry,key)) {
    source.review_input->verify_index_hit(source.digest);
    if (profile) ++profile->index_disk_hits;
    if (auto *progress=PlayProgress::active) progress->event("video index cache hit | disk | "+progress->name(source.path));
    return std::move(*frames);
  }
  if (auto *progress=PlayProgress::active) {
    std::error_code error;
    const bool exists=entry && std::filesystem::exists(*entry,error);
    progress->event("video index cache miss | disk | "+progress->name(source.path)+" | "+
        (!entry ? "cache location unavailable" : error ? "cache inaccessible" : exists ? "entry invalid or unreadable" : "entry absent"));
  }
  lookup.finish();
  if (!build) return {};
  if (profile) { ++profile->index_cache_misses; ++profile->index_builds; }
  auto frames=scan_video(source.input_path(),stream);
  PlayProgress::Phase publication("publishing video index",source.path);
  const auto published=publish(entry,entry ? encode_video_index(key,frames) : std::vector<std::uint8_t>{},source,true);
  if (auto *progress=PlayProgress::active) progress->event(published ? "video index cache stored | disk | "+progress->name(source.path) :
      "video index cache not stored | disk | "+progress->name(source.path)+" | store unavailable or publication failed");
  if (profile) {
    if (published) ++profile->index_publications;
    else ++profile->index_publication_failures;
  }
  return frames;
}
std::vector<FrameStamp> load_video_index(const MediaInfo &source,int stream) {
  return load_video_index(source,stream,true);
}

VideoIndex VideoIndexes::load(const MediaInfo &source,int stream,const VideoIndexes *retained,bool build) {
  if (!source.review_input)
    return std::make_shared<const std::vector<FrameStamp>>(scan_video(source.input_path(),stream));
  source.review_input->verify();
  const Key key{source.digest,stream,video_index_compatibility()};
  if (const auto found=entries_.find(key);found!=entries_.end()) {
    // Per-load aliases share the immutable object. Check each opened input
    // against its own snapshot once after lookup.
    if (!verified_inputs_.contains(source.review_input.get())) {
      source.review_input->verify_index_hit(source.digest);
      verified_inputs_.insert(source.review_input.get());
    }
    if (auto *progress=PlayProgress::active) progress->event("video index cache hit | memory | "+progress->name(source.path)+" | current load");
    return found->second;
  }
  if (!build && preparing_.contains(key)) return {};
  VideoIndex index;
  if (retained) {
    if (const auto found=retained->entries_.find(key);found!=retained->entries_.end()) index=found->second;
    else if (const auto preparing=retained->preparing_.find(key);preparing!=retained->preparing_.end())
      index=preparing->second->completed();
  }
  if (index) {
    PlayProgress::Phase lookup("looking up video index in memory cache",source.path);
    source.review_input->verify_index_hit(source.digest);
    if (auto *profile=PlayProfile::active) ++profile->index_memory_hits;
    if (auto *progress=PlayProgress::active) progress->event("video index cache hit | memory | "+progress->name(source.path)+" | retained reload");
  }
  if (!index) {
    auto frames=load_video_index(source,stream,build);
    if (!build && frames.empty()) return {};
    index=std::make_shared<const std::vector<FrameStamp>>(std::move(frames));
  }
  verified_inputs_.insert(source.review_input.get());
  entries_.emplace(key,index);
  return index;
}

std::shared_ptr<PreviewVideoIndex> VideoIndexes::prepare(const MediaInfo &source,int stream,const VideoIndexes *retained) {
  const Key key{source.digest,stream,video_index_compatibility()};
  auto &index=preparing_[key];
  if (!index) {
    std::vector<FrameStamp> frames;
    if (retained) if (const auto found=retained->preparing_.find(key);found!=retained->preparing_.end())
      frames=found->second->checkpoint();
    if (auto *profile=PlayProfile::active) {
      if (frames.empty()) ++profile->index_builds;
      else ++profile->index_memory_hits;
    }
    index=std::make_shared<PreviewVideoIndex>(source,stream,std::move(frames));
  }
  return index;
}
}
