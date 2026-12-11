#ifndef FREEJ_EDITOR_ANALYSIS_H
#define FREEJ_EDITOR_ANALYSIS_H
#include "mix.h"
namespace freej_edit {
inline constexpr char recorded_beat_detector[]="btrack-v1";
struct RecordedBeat { std::int64_t sample; double bpm; };
struct RecordedBeatIndex {
  int rate;
  std::vector<RecordedBeat> events;
  Json cache;
  // Position immediately after the last event at or before project time.
  std::size_t after(Rational time) const;
};
RecordedBeatIndex index_recorded_beats(const Project &project,const std::string &tap,
                                       const std::filesystem::path &directory={});
Json analyze(const Project &project,const std::string &tap,const Json &settings=Json::Object{},
             const std::filesystem::path &cache={});
Json analyze_command(const Project &project,const std::string &tap,const std::filesystem::path &settings,
                     const std::filesystem::path &cache);
void load_reactions(Project &project,ProjectLoadMode mode);
Json reaction_explain(const Project &project,Rational time);
double title_control(const Title &title,Rational time);
}
#endif
