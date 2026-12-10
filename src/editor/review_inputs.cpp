#include "review_inputs.h"
#include "delivery.h"
#include "local_write.h"
#include "project.h"
#include "play_progress.h"
#include "geometry_cue.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace freej_edit {
namespace {
timespec modified(const struct stat &status) {
#ifdef __APPLE__
  return status.st_mtimespec;
#else
  return status.st_mtim;
#endif
}
timespec changed(const struct stat &status) {
#ifdef __APPLE__
  return status.st_ctimespec;
#else
  return status.st_ctim;
#endif
}

std::string hash_text(const std::string &value) {
  return digest_bytes(reinterpret_cast<const std::uint8_t *>(value.data()),value.size());
}

// Keep reads bounded even if a damaged cache entry is a FIFO or a huge file.
std::string read_digest_hint(const std::filesystem::path &entry,const std::string &fingerprint) {
  const int fd=::open(entry.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
  if (fd<0) return {};
  constexpr std::size_t sha_size=64;
  std::array<char,3*sha_size> bytes{};
  struct stat status{};
  const bool read=::fstat(fd,&status)==0 && S_ISREG(status.st_mode) && status.st_size==off_t(bytes.size()) &&
      ::read(fd,bytes.data(),bytes.size())==ssize_t(bytes.size());
  ::close(fd);
  if (!read) return {};
  const std::string payload(bytes.data(),2*sha_size);
  if (payload.compare(0,sha_size,fingerprint)!=0 ||
      hash_text(payload)!=std::string(bytes.data()+2*sha_size,sha_size)) return {};
  const auto digest=payload.substr(sha_size);
  if (digest.find_first_not_of("0123456789abcdef")!=std::string::npos) return {};
  return digest;
}

bool read_sample(int fd,off_t offset,char *dest,std::size_t remaining) {
  while (remaining) {
    const auto count=::pread(fd,dest,remaining,offset);
    if (count<0 && errno==EINTR) continue;
    if (count<=0) return false;
    offset+=count;
    dest+=count;
    remaining-=std::size_t(count);
  }
  return true;
}
}

struct ReviewInput::State {
  std::filesystem::path original,opened;
  std::string preview_index_digest;
  int fd=-1;
  struct stat initial{};
  ~State() { if (fd>=0) ::close(fd); }
  [[noreturn]] void uncertain() const {
    throw Error("unverified_review_input",original.string(),
        "Cannot verify "+original.filename().string()+"; reopen the project before approving");
  }
};

ReviewInput::ReviewInput(const std::filesystem::path &path):state_(std::make_unique<State>()) {
  auto &s=*state_;
  s.original=path;
  s.fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NONBLOCK);
  if (s.fd<0 || ::fstat(s.fd,&s.initial)<0 || !S_ISREG(s.initial.st_mode)) s.uncertain();
  s.opened=std::filesystem::path("/proc/self/fd")/std::to_string(s.fd);
  if (auto *progress=PlayProgress::active) progress->remember(s.opened,s.original);
  struct stat reopened{};
  if (::stat(s.opened.c_str(),&reopened)<0 ||
      reopened.st_dev!=s.initial.st_dev || reopened.st_ino!=s.initial.st_ino) s.uncertain();
}

ReviewInput::~ReviewInput()=default;
const std::filesystem::path &ReviewInput::opened_path() const { return state_->opened; }
const std::filesystem::path &ReviewInput::original_path() const { return state_->original; }

void ReviewInput::verify() const {
  const auto &s=*state_;
  struct stat current{};
  if (::fstat(s.fd,&current)<0) s.uncertain();
  const auto mtime=modified(current),ctime=changed(current);
  const auto old_mtime=modified(s.initial),old_ctime=changed(s.initial);
  if (current.st_size!=s.initial.st_size || mtime.tv_sec!=old_mtime.tv_sec ||
      mtime.tv_nsec!=old_mtime.tv_nsec || ctime.tv_sec!=old_ctime.tv_sec ||
      ctime.tv_nsec!=old_ctime.tv_nsec)
    throw Error("changed_review_input",s.original.string(),
        s.original.filename().string()+" changed while open; reopen the project before approving");
}

std::string ReviewInput::digest() const {
  verify();
  std::string result;
  try { result=digest_file(opened_path()); }
  catch (const Error &error) {
    if (error.code=="interrupted") throw;
    state_->uncertain();
  }
  verify();
  return result;
}
void ReviewInput::verify_digest(const std::string &expected) const {
  if (digest()!=expected)
    throw Error("changed_review_input",state_->original.string(),
        state_->original.filename().string()+" changed while open; reopen the project before approving");
}

std::string ReviewInput::preview_digest(const std::filesystem::path &canonical_path,std::int64_t duration) {
  const auto cache=video_index_cache_root();
  if (!cache) return digest();
  auto &s=*state_;
  const auto &file=s.initial;
  const auto mtime=modified(file),ctime=changed(file);
  const auto path=canonical_path.string();
  const auto entry=cache->parent_path().parent_path()/"source-fingerprint"/"v1"/hash_text(path);
  auto sample=std::to_string(file.st_dev)+"\n"+std::to_string(file.st_ino)+"\n"+
      std::to_string(file.st_size)+"\n"+std::to_string(duration)+"\n"+
      std::to_string(mtime.tv_sec)+"\n"+std::to_string(mtime.tv_nsec)+"\n"+
      std::to_string(ctime.tv_sec)+"\n"+std::to_string(ctime.tv_nsec)+"\n"+path;
  sample.push_back('\0');
  constexpr off_t chunk=64*1024;
  const auto first=std::min(file.st_size,chunk);
  const auto last=std::min(file.st_size-first,chunk);
  const auto header=sample.size();
  sample.resize(header+std::size_t(first+last));
  verify();
  if (!read_sample(s.fd,0,sample.data()+header,std::size_t(first)) ||
      !read_sample(s.fd,file.st_size-last,sample.data()+header+first,std::size_t(last))) return digest();
  const auto fingerprint=hash_text(sample);
  auto hint=read_digest_hint(entry,fingerprint);
  verify();
  if (!hint.empty()) {
    s.preview_index_digest=std::move(hint);
    if (auto *progress=PlayProgress::active)
      progress->event("source fingerprint cache hit | "+progress->name(s.original));
    return s.preview_index_digest;
  }
  // Only an actual full read may teach the cache a source SHA-256.
  auto full=digest();
  const auto payload=fingerprint+full;
  std::error_code error;
  std::filesystem::create_directories(entry.parent_path(),error);
  if (!error) {
    try { publish_local_file(entry,payload+hash_text(payload),"/cache","source fingerprint"); }
    catch (const Error &) {} // Disposable cache. The verified digest is still usable.
  }
  s.preview_index_digest=full;
  return full;
}

void ReviewInput::verify_index_hit(const std::string &expected) const {
  // Preview already checked this pinned file's fingerprint or read its full
  // digest. Recheck the opened file stamp after looking up its index.
  if (!state_->preview_index_digest.empty() && state_->preview_index_digest==expected) verify();
  else verify_digest(expected);
}

std::string watched_identity(const Project &p,const SequenceLayout &layout) {
  if (!p.sequence || layout.id.empty() || !p.watching_inputs)
    throw Error("unverified_review_input","/layout","Open a named layout before approving");

  Json::Object media, artwork, titles, subtitles;
  Json::Array captions, effects;
  for (const auto &clip:p.clips) {
    if (media.contains(clip.asset)) continue;
    auto digest=clip.source.review_input->digest();
    if (digest!=clip.source.digest)
      throw Error("changed_review_input",clip.source.path.string(),
          clip.source.path.filename().string()+" changed while open; reopen the project before approving");
    media.emplace(clip.asset,std::move(digest));
  }
  if (layout.scene) for (const auto &[name,file]:layout.scene->review_inputs)
    artwork.emplace(name,file->digest());
  for (const auto &title:layout.titles) titles.emplace(title.id,title.digest);
  for (const auto &attachment:p.subtitles) subtitles.emplace(attachment.id,attachment.srt.digest);
  Json::Object cues;
  for (const auto &binding:p.geometry_cues) {
    if (binding.input && binding.input->digest()!=binding.cue->digest)
      throw Error("changed_review_input",binding.path,"geometry cue changed; reopen before approving");
    cues.emplace(binding.id,binding.cue->digest);
  }
  if (layout.subtitles) {
    // Keep the ordered per-attachment representation used by existing approvals.
    captions.assign(p.subtitles.size(),layout.subtitles->font_digest);
  }
  for (const auto *binding:picture_effects(p)) if (!binding->bypass) {
    const auto &effect=*binding;
    const auto &provider=effect.descriptor.at("provider_id");
    if (std::get<std::string>(provider.value)!="frei0r.builtin")
      throw Error("unverified_review_input","/effects/"+effect.id,
          "Cannot verify the loaded effect "+effect.id+"; reopen with a built-in effect before approving");
    effects.emplace_back(Json::Object{{"id",effect.id},{"build",effect.descriptor.at("build_sha256")}});
  }
  // Hash all selected-layout inputs before one final stamp check. Absolute
  // paths and file metadata are evidence of continuity only.
  for (const auto &clip:p.clips) clip.source.review_input->verify();
  if (layout.scene) for (const auto &[name,file]:layout.scene->review_inputs) file->verify();
  Json::Object identity{{"version",1},{"project",identity_digest(p.document)},
      {"layout",layout.id},{"media",std::move(media)},{"artwork",std::move(artwork)},
      {"titles",std::move(titles)},{"subtitles",std::move(subtitles)},{"caption_fonts",std::move(captions)},
      {"effects",std::move(effects)}};
  if (!cues.empty()) identity.emplace("geometry_cues",std::move(cues));
  for (const auto &binding:p.geometry_cues) if (binding.input) binding.input->verify();
  return identity_digest(identity);
}
}
