#ifndef FREEJ_EDITOR_PROJECT_H
#define FREEJ_EDITOR_PROJECT_H
#include "media.h"
#include "../engine/composition_tick.h"
namespace freej_edit {
struct SequenceClip {
  std::string id, asset, track, kind, fit;
  MediaInfo source;
  int stream=-1, rotation=0, crop_x=0, crop_y=0, crop_width=0, crop_height=0;
  Rational at, begin, end, fade_in, fade_out, aspect{1};
  Rational available_begin, available_end;
  std::vector<FrameStamp> frames;
};
struct OutputFrame {
  std::int64_t index=0, source_index=0, first_sample=0, end_sample=0;
  Rational begin, end, source_time;
};
struct Project {
  bool sequence=false;
  int audio_channels=0;
  std::vector<SequenceClip> clips;
  Json document;
  MediaInfo source;
  std::vector<FrameStamp> frames;
  std::int64_t first=0, end=0;
  int video_stream=-1, audio_stream=-1, sample_rate=48000, width=0, height=0;
  Rational cadence, begin, finish, audio_origin;
  std::string asset_id, clip_id;
  std::filesystem::path project_path;
  Json report() const;
  std::int64_t output_count() const;
  std::int64_t sample_at(Rational elapsed) const;
  freej_engine::CompositionRequest request(std::int64_t index,std::uint64_t epoch=0) const;
  OutputFrame resolve(std::int64_t index) const;
  Json explain(std::int64_t index) const;
};
Project load_project(const std::filesystem::path &path);
Project load_sequence(Json document,const std::filesystem::path &path);
Json sequence_report(const Project &project);
Json sequence_explain(const Project &project,std::int64_t index);
Project movie_project(const std::filesystem::path &path,Rational cadence);
int cli(int argc,char **argv);
}
#endif
