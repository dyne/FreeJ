#ifndef FREEJ_EDITOR_PROJECT_H
#define FREEJ_EDITOR_PROJECT_H
#include "media.h"
#include "../engine/composition_tick.h"
namespace freej_edit {
struct OutputFrame {
  std::int64_t index=0, source_index=0, first_sample=0, end_sample=0;
  Rational begin, end, source_time;
};
struct Project {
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
Project movie_project(const std::filesystem::path &path,Rational cadence);
int cli(int argc,char **argv);
}
#endif
