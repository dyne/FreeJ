#ifndef FREEJ_EDITOR_REVIEW_NOTES_H
#define FREEJ_EDITOR_REVIEW_NOTES_H

#include "project.h"

namespace freej_edit {

inline constexpr std::size_t review_note_text_limit=4096;

const SequenceClip *review_video_clip(const Project &project, Rational time);
Json review_revision(const Project &project);
Json review_position(const Project &project, const SequenceLayout &layout,
    const freej_engine::CompositionRequest &frame, const Json &revision);
std::string append_review_note(const std::filesystem::path &project, Json position, const std::string &text);
Json list_review_notes(const std::filesystem::path &project);
Json read_review_note(const std::filesystem::path &project, const std::string &id);

struct ReviewApproval {
  std::string id;
  bool created;
};
ReviewApproval approve_review_layout(const Project &project,const SequenceLayout &layout);
Json review_status(const std::filesystem::path &project);

struct NoteReturn {
  std::size_t layout;
  std::optional<std::int64_t> frame;
  std::string status;
  Json issue;
};

NoteReturn locate_review_note(const Project &project, const Json &note, const Json &revision,
    const std::optional<std::string> &layout, std::optional<std::int64_t> frame);
Rational review_note_time(const Json &time);

}
#endif
