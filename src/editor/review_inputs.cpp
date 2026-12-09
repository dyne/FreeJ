#include "review_inputs.h"
#include "delivery.h"
#include "project.h"
#include "play_progress.h"
#include "geometry_cue.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace freej_edit {

struct ReviewInput::State {
  std::filesystem::path original,opened;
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
#ifdef __APPLE__
  const auto &mtime=current.st_mtimespec,&ctime=current.st_ctimespec;
  const auto &old_mtime=s.initial.st_mtimespec,&old_ctime=s.initial.st_ctimespec;
#else
  const auto &mtime=current.st_mtim,&ctime=current.st_ctim;
  const auto &old_mtime=s.initial.st_mtim,&old_ctime=s.initial.st_ctim;
#endif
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
  catch (const Error &) { state_->uncertain(); }
  verify();
  return result;
}
void ReviewInput::verify_digest(const std::string &expected) const {
  if (digest()!=expected)
    throw Error("changed_review_input",state_->original.string(),
        state_->original.filename().string()+" changed while open; reopen the project before approving");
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
    if (binding.input->digest()!=binding.cue->digest)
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
  for (const auto &binding:p.geometry_cues) binding.input->verify();
  return identity_digest(identity);
}
}
