#include "review_notes.h"
#include "delivery.h"
#include "local_write.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace freej_edit {
namespace {
constexpr std::size_t file_limit=8*1024*1024;
constexpr const char *notes_format="freej-review-notes";

[[noreturn]] void invalid_notes(const std::string &message) {
  throw Error("invalid_notes","/notes",message);
}

std::filesystem::path notes_path(const std::filesystem::path &project) {
  auto file=project;
  file+=".notes.json";
  return file;
}

std::string note_id(std::size_t index) {
  return "note-"+std::to_string(index+1);
}

std::string approval_id(std::size_t index) {
  return "approval-"+std::to_string(index+1);
}

struct ReviewState {
  Json::Array notes,approvals;
};

struct NoteInput {
  int fd;
  ~NoteInput() { if (fd>=0) ::close(fd); }
};

std::filesystem::path named_project(const std::filesystem::path &path) {
  std::error_code status;
  auto project=std::filesystem::canonical(path,status);
  if (status || !std::filesystem::is_regular_file(project,status))
    throw Error("invalid_request","/project","notes require a regular saved project");
  return project;
}

template<typename T>
const T &note_field(const Json &object,const char *name) {
  const auto *value=std::get_if<T>(&object.at(name).value);
  if (!value) invalid_notes(std::string("invalid review note field: ")+name);
  return *value;
}

void check_time(const Json &time) {
  note_field<std::int64_t>(time,"num");
  if (note_field<std::int64_t>(time,"den")<=0) invalid_notes("review note time needs a positive denominator");
}

void check_sha256(const Json &object,const char *name) {
  const auto &digest=note_field<std::string>(object,name);
  if (digest.size()!=64 || digest.find_first_not_of("0123456789abcdef")!=std::string::npos)
    invalid_notes(std::string("invalid review note digest: ")+name);
}

void check_note(const Json &note,std::size_t index) {
  if (note_field<std::string>(note,"id")!=note_id(index))
    invalid_notes("missing or out-of-order review note ID");
  const auto &text=note_field<std::string>(note,"text");
  if (text.empty() || text.size()>review_note_text_limit) invalid_notes("invalid review note text length");
  const auto &position=note.at("position");
  note_field<std::string>(position,"sequence");
  if (!position.at("layout").null()) note_field<std::string>(position,"layout");
  const auto &revision=position.at("revision");
  if (note_field<std::int64_t>(revision,"number")<0 || note_field<std::int64_t>(position,"frame")<0)
    invalid_notes("review note revision and frame must be nonnegative");
  check_sha256(revision,"project_sha256");
  check_time(position.at("sequence_time"));
  const auto &source=position.at("source_time");
  const auto &occurrence=position.at("occurrence");
  if (source.null()!=occurrence.null()) invalid_notes("source time and video occurrence must be present together");
  if (!source.null()) {
    check_time(source);
    note_field<std::string>(occurrence,"clip");
    note_field<std::string>(occurrence,"asset");
    if (note_field<std::int64_t>(occurrence,"stream")<0) invalid_notes("review note stream must be nonnegative");
    check_sha256(occurrence,"source_sha256");
  }
  for (const auto &title:note_field<Json::Array>(position,"titles")) {
    note_field<std::string>(title,"id");
    check_time(title.at("offset"));
  }
  for (const auto &cue:note_field<Json::Array>(position,"cues")) {
    note_field<std::string>(cue,"id");
    note_field<std::string>(cue,"attachment");
    note_field<std::string>(cue,"clip");
  }
}

void check_approval(const Json &record,std::size_t index) {
  if (note_field<std::string>(record,"id")!=approval_id(index))
    invalid_notes("missing or out-of-order layout approval ID");
  if (note_field<std::string>(record,"sequence").empty() || note_field<std::string>(record,"layout").empty())
    invalid_notes("layout approval needs a sequence and layout");
  if (note_field<std::int64_t>(record.at("revision"),"number")<1)
    invalid_notes("layout approval needs a positive revision");
  check_sha256(record.at("revision"),"project_sha256");
  check_sha256(record,"watched_sha256");
  const auto &timestamp=note_field<std::string>(record,"approved_at");
  if (timestamp.size()!=20 || timestamp[10]!='T' || timestamp.back()!='Z')
    invalid_notes("layout approval needs a UTC action time");
}

ReviewState load_reviews(const std::filesystem::path &path) {
  NoteInput input{::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK)};
  if (input.fd<0) {
    if (errno==ENOENT) return {};
    invalid_notes(std::string("open review notes: ")+std::strerror(errno));
  }
  struct stat status{};
  if (::fstat(input.fd,&status)<0 || !S_ISREG(status.st_mode))
    invalid_notes("review notes must be a regular file");
  if (status.st_size>static_cast<off_t>(file_limit)) invalid_notes("review notes exceed 8 MiB");
  std::string text;
  char block[8192];
  for (;;) {
    const auto count=::read(input.fd,block,sizeof(block));
    if (count<0 && errno==EINTR) continue;
    if (count<0) invalid_notes(std::string("read review notes: ")+std::strerror(errno));
    if (!count) break;
    if (text.size()+std::size_t(count)>file_limit) invalid_notes("review notes exceed 8 MiB");
    text.append(block,std::size_t(count));
  }
  try {
    auto doc=Json::parse(text);
    const auto version=note_field<std::int64_t>(doc,"version");
    if (note_field<std::string>(doc,"format")!=notes_format || (version!=1 && version!=2))
      invalid_notes("expected freej-review-notes version 1 or 2");
    auto &object=std::get<Json::Object>(doc.value);
    if (object.size()!=std::size_t(version+2)) invalid_notes("invalid review sidecar fields");
    note_field<Json::Array>(doc,"notes");
    auto &notes=std::get<Json::Array>(object.at("notes").value);
    for (std::size_t n=0;n<notes.size();++n) check_note(notes[n],n);
    if (version==1) return {std::move(notes),{}};
    note_field<Json::Array>(doc,"approvals");
    auto &approvals=std::get<Json::Array>(object.at("approvals").value);
    for (std::size_t n=0;n<approvals.size();++n) check_approval(approvals[n],n);
    return {std::move(notes),std::move(approvals)};
  } catch (const Error &error) {
    if (error.code=="invalid_notes") throw;
    invalid_notes(error.message);
  }
}

void save_reviews(const std::filesystem::path &path,ReviewState state) {
  const bool has_approvals=!state.approvals.empty();
  Json::Object doc{{"format",notes_format},{"version",has_approvals ? 2 : 1},{"notes",std::move(state.notes)}};
  if (has_approvals) doc.emplace("approvals",std::move(state.approvals));
  const auto bytes=Json(std::move(doc)).dump()+"\n";
  if (bytes.size()>file_limit) invalid_notes("review sidecar exceeds 8 MiB");
  publish_local_file(path,bytes,"/notes","review sidecar");
}

std::string approval_time() {
  const auto now=std::time(nullptr);
  std::tm utc{};
  char timestamp[21];
  if (now==std::time_t(-1) || !::gmtime_r(&now,&utc) ||
      std::strftime(timestamp,sizeof(timestamp),"%Y-%m-%dT%H:%M:%SZ",&utc)!=20)
    throw Error("approval_time_error","/approvals","could not read the approval time");
  return timestamp;
}
}

const SequenceClip *review_video_clip(const Project &project, Rational time) {
  auto clip=std::find_if(project.clips.rbegin(),project.clips.rend(),[&](const auto &candidate) {
    return candidate.kind=="video" && candidate.active_at(time);
  });
  return clip==project.clips.rend() ? nullptr : &*clip;
}

Json review_revision(const Project &project) {
  return Json::Object{{"number",project.document.at("revision")},
      {"project_sha256",identity_digest(project.document)}};
}

Json review_position(const Project &project, const SequenceLayout &layout,
    const freej_engine::CompositionRequest &frame, const Json &revision) {
  const auto time=frame.begin;
  Json source_time,occurrence;
  if (const auto *clip=review_video_clip(project,time)) {
    source_time=clip->source_time(time).json();
    occurrence=Json::Object{{"clip",clip->id},{"asset",clip->asset},{"stream",clip->stream},
        {"source_sha256",clip->source.digest}};
  }
  Json::Array titles,cues;
  for (const auto &title:layout.titles) {
    if (!(time<title.begin) && time<title.end)
      titles.emplace_back(Json::Object{{"id",title.id},{"offset",(time-title.begin).json()}});
  }
  const auto subtitles=subtitle_explain(project,layout,time);
  for (const auto &cue:std::get<Json::Array>(subtitles.value)) {
    if (std::get<bool>(cue.at("visible").value))
      cues.emplace_back(Json::Object{{"attachment",cue.at("attachment")},{"id",cue.at("cue").at("id")},
          {"clip",cue.at("clip")}});
  }
  return Json::Object{{"sequence",project.document.at("id")},{"layout",layout.id.empty() ? Json() : Json(layout.id)},
      {"revision",revision},{"frame",frame.frame},{"sequence_time",time.json()},{"source_time",source_time},
      {"occurrence",occurrence},{"titles",std::move(titles)},{"cues",std::move(cues)}};
}

std::string append_review_note(const std::filesystem::path &project, Json position, const std::string &text) {
  if (text.size()>review_note_text_limit || text.find_first_not_of(" \t\r\n")==std::string::npos)
    throw Error("invalid_request","/notes/text","enter a note of 1 to 4096 UTF-8 bytes");
  const auto path=notes_path(project);
  LocalWriteLock lock(path,"/notes","/notes","review notes");
  auto state=load_reviews(path);
  auto id=note_id(state.notes.size());
  state.notes.emplace_back(Json::Object{{"id",id},{"position",std::move(position)},{"text",text}});
  save_reviews(path,std::move(state));
  return id;
}

Json list_review_notes(const std::filesystem::path &project) {
  return load_reviews(notes_path(named_project(project))).notes;
}

Json read_review_note(const std::filesystem::path &project, const std::string &id) {
  auto notes=load_reviews(notes_path(named_project(project))).notes;
  auto found=std::find_if(notes.begin(),notes.end(),[&](const auto &note) {
    return std::get<std::string>(note.at("id").value)==id;
  });
  if (found==notes.end()) throw Error("note_not_found","/id","unknown review note: "+id);
  return std::move(*found);
}

ReviewApproval approve_review_layout(const Project &project,const SequenceLayout &layout) {
  const auto time=approval_time();
  const auto watched=watched_identity(project,layout);
  const auto &sequence=std::get<std::string>(project.document.at("id").value);
  const auto path=notes_path(project.project_path);
  LocalWriteLock lock(path,"/notes","/notes","review sidecar");
  auto state=load_reviews(path);
  for (const auto &record:state.approvals) {
    if (note_field<std::string>(record,"sequence")==sequence && note_field<std::string>(record,"layout")==layout.id &&
        note_field<std::string>(record,"watched_sha256")==watched)
      return {note_field<std::string>(record,"id"),false};
  }
  auto id=approval_id(state.approvals.size());
  state.approvals.emplace_back(Json::Object{{"id",id},{"sequence",sequence},{"layout",layout.id},
      {"revision",review_revision(project)},{"watched_sha256",watched},{"approved_at",time}});
  save_reviews(path,std::move(state));
  return {std::move(id),true};
}

Json review_status(const std::filesystem::path &path) {
  const auto project=load_project(path,ProjectLoadMode::read_only,MediaVerification::watched);
  if (!project.sequence || !project.watching_inputs)
    throw Error("invalid_request","/layout","review status requires a sequence with named layouts");
  const auto &sequence=std::get<std::string>(project.document.at("id").value);
  auto state=load_reviews(notes_path(project.project_path));
  Json::Array layouts;
  for (const auto &layout:project.layouts) {
    Json watched,error,approval;
    Json::Array earlier;
    try { watched=watched_identity(project,layout); }
    catch (const Error &e) {
      error=Json::Object{{"code",e.code},{"field",e.field},{"message",e.message}};
    }
    const auto *identity=std::get_if<std::string>(&watched.value);
    for (const auto &record:state.approvals) {
      if (note_field<std::string>(record,"sequence")!=sequence || note_field<std::string>(record,"layout")!=layout.id)
        continue;
      if (identity && note_field<std::string>(record,"watched_sha256")==*identity) approval=record.at("id");
      else if (identity) earlier.push_back(record.at("id"));
    }
    layouts.emplace_back(Json::Object{{"layout",layout.id},{"watched_sha256",watched},{"approval_id",approval},
        {"status",watched.null() ? "unverified" : approval.null() ? "pending" : "approved"},
        {"earlier_approval_ids",std::move(earlier)},{"error",std::move(error)}});
  }
  return Json::Object{{"ok",true},{"sequence",sequence},{"revision",review_revision(project)},
      {"layouts",std::move(layouts)},{"approvals",std::move(state.approvals)}};
}

Rational review_note_time(const Json &time) {
  return Rational(note_field<std::int64_t>(time,"num"),note_field<std::int64_t>(time,"den"));
}

namespace {
NoteReturn unresolved(const char *reason, const char *message, Json::Array choices={}, bool ambiguous=false) {
  return {0,{},{},Json::Object{{"code",ambiguous ? "note_ambiguous" : "note_unresolved"},
      {"field","/note"},{"reason",reason},{"message",message},{"choices",std::move(choices)}}};
}

std::optional<std::int64_t> frame_containing(const Project &project,Rational time) {
  if (time<Rational() || !(time<project.finish)) return {};
  const auto grid=time*project.cadence;
  return grid.num/grid.den;
}

bool matches_media(const SequenceClip &clip,const Json &occurrence) {
  return clip.stream==note_field<std::int64_t>(occurrence,"stream") &&
      clip.source.digest==note_field<std::string>(occurrence,"source_sha256");
}

Json choice(const SequenceLayout &layout, const char *kind, const std::string &id,
    const freej_engine::CompositionRequest &tick, Json source_time={}) {
  return Json::Object{{"kind",kind},{"id",id},{"frame",tick.frame},{"sequence_time",tick.begin.json()},
      {"source_time",std::move(source_time)},{"layout",layout.id.empty() ? Json() : Json(layout.id)}};
}
}

NoteReturn locate_review_note(const Project &project,const Json &note,const Json &revision,
    const std::optional<std::string> &layout_override,std::optional<std::int64_t> frame_override) {
  const auto &original=note.at("position");
  if (note_field<std::string>(original,"sequence")!=note_field<std::string>(project.document,"id"))
    return unresolved("different_sequence","This note belongs to a different sequence");

  const auto &stored_layout=original.at("layout");
  const auto *name=std::get_if<std::string>(&stored_layout.value);
  const bool implicit_choice=frame_override && project.layouts.size()==1 && project.layouts.front().id.empty();
  const auto picked=std::find_if(project.layouts.begin(),project.layouts.end(),[&](const auto &layout) {
    if (layout_override) return layout.id==*layout_override;
    return implicit_choice || (name ? layout.id==*name : layout.id.empty());
  });
  if (picked==project.layouts.end()) {
    Json::Array choices;
    for (const auto &layout:project.layouts)
      choices.emplace_back(Json::Object{{"layout",layout.id.empty() ? Json() : Json(layout.id)}});
    if (layout_override) return unresolved("unknown_layout","Choose an available saved layout",std::move(choices));
    return unresolved("layout_removed","The saved layout is unavailable. Choose a layout explicitly",std::move(choices));
  }
  const auto layout=std::size_t(picked-project.layouts.begin());
  if (frame_override) {
    if (*frame_override>=project.output_count())
      return unresolved("frame_outside_sequence","The selected frame is outside this revision");
    return {layout,frame_override,"Selected",{}};
  }

  const auto &stored_revision=original.at("revision");
  const bool same_revision=note_field<std::int64_t>(stored_revision,"number")==note_field<std::int64_t>(revision,"number") &&
      note_field<std::string>(stored_revision,"project_sha256")==note_field<std::string>(revision,"project_sha256");
  const auto &occurrence=original.at("occurrence");
  if (same_revision) {
    const auto frame=note_field<std::int64_t>(original,"frame");
    if (frame>=project.output_count() || !(project.request(frame).begin==review_note_time(original.at("sequence_time"))))
      return unresolved("stored_frame_unavailable","The stored frame is inconsistent with this revision");
    const auto tick=project.request(frame);
    const auto *clip=review_video_clip(project,tick.begin);
    const bool same_picture=occurrence.null() ? !clip : clip && matches_media(*clip,occurrence) &&
        clip->id==note_field<std::string>(occurrence,"clip") &&
        clip->source_time(tick.begin)==review_note_time(original.at("source_time"));
    if (!same_picture) return unresolved("source_changed","The source at the stored frame has changed");
    const bool same_layout=name ? picked->id==*name : picked->id.empty();
    return {layout,frame,same_layout ? "Original" : "Selected",{}};
  }

  Json::Array choices;
  if (!occurrence.null()) {
    const auto source_time=review_note_time(original.at("source_time"));
    const auto &original_id=note_field<std::string>(occurrence,"clip");
    bool occurrence_exists=false;
    for (const auto &clip:project.clips) {
      if (clip.kind!="video" || !matches_media(clip,occurrence)) continue;
      const bool original_clip=clip.id==original_id;
      occurrence_exists |= original_clip;
      if (source_time<clip.begin || !(source_time<clip.end)) continue;
      const auto frame=frame_containing(project,clip.at+(source_time-clip.begin));
      if (!frame) continue;
      const auto tick=project.request(*frame);
      if (review_video_clip(project,tick.begin)!=&clip) continue;
      if (original_clip) return {layout,frame,"Remapped",{}};
      choices.emplace_back(choice(*picked,"clip",clip.id,tick,clip.source_time(tick.begin).json()));
    }
    if (choices.size()>1)
      return unresolved("repeated_source","Several clip occurrences cover the original source time. Choose a frame explicitly",
          std::move(choices),true);
    if (!choices.empty())
      return unresolved("changed_occurrence","A different clip occurrence covers the original source time. Choose its frame explicitly",
          std::move(choices));
    if (occurrence_exists)
      return unresolved("source_not_visible","The original clip no longer shows this source time. Choose a frame explicitly");
    return unresolved("clip_removed","The original clip occurrence is unavailable. Choose a frame explicitly");
  }

  const auto &anchors=note_field<Json::Array>(original,"titles");
  std::optional<std::int64_t> destination;
  bool different_frames=false;
  for (const auto &anchor:anchors) {
    const auto &id=note_field<std::string>(anchor,"id");
    const auto title=std::find_if(picked->titles.begin(),picked->titles.end(),[&](const auto &t) {return t.id==id;});
    if (title==picked->titles.end()) continue;
    const auto time=title->begin+review_note_time(anchor.at("offset"));
    if (!(time<title->end)) continue;
    const auto frame=frame_containing(project,time);
    if (!frame) continue;
    const auto tick=project.request(*frame);
    if (tick.begin<title->begin) continue;
    different_frames |= destination && *destination!=*frame;
    destination=frame;
    choices.emplace_back(choice(*picked,"title",id,tick));
  }
  if (different_frames)
    return unresolved("different_title_frames","The original titles now point to different frames. Choose one explicitly",
        std::move(choices),true);
  if (destination && choices.size()==anchors.size()) return {layout,destination,"Remapped",{}};
  if (!anchors.empty())
    return unresolved("title_unavailable","A title anchor was removed or shortened. Choose a frame explicitly",std::move(choices));
  return unresolved("no_anchor","This note has no clip or title anchor for the current revision. Choose a frame explicitly");
}

}
