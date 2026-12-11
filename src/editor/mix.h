#ifndef FREEJ_EDITOR_MIX_H
#define FREEJ_EDITOR_MIX_H
#include "project.h"
#include "limiter.h"
namespace freej_edit {
void load_mix(Project &project);
Json tap_dependencies(const Project &project,const std::string &name);
Json mix_report(const Project &project);
// Context-local offline PCM cache. Every tap uses the same global output grid.
class AudioMix {
public:
  explicit AudioMix(const Project &project):p_(project) {}
  const std::vector<float> &tap(const std::string &name,const std::function<void()> &checkpoint={});
private:
  friend class AudioWindow;
  void source_pcm(const SequenceClip &clip, std::int64_t first, std::int64_t end,
                  float *out, bool indexed, const std::function<void()> &checkpoint);
  std::map<std::string,std::unique_ptr<DialogueLimiter>> limiters_;
  const Project &p_;
  std::map<std::string,std::vector<float>> cache_;
  std::size_t allocated_=0;
  std::int64_t first_=0,end_=-1;
  std::map<std::string,double> envelopes_;
  std::map<std::string,std::unique_ptr<AudioRangeReader>> readers_;
};
class AudioWindow {
public:
  explicit AudioWindow(const Project &project);
  std::vector<float> read(const std::string &name,std::int64_t first,std::int64_t end,
                          const std::function<void()> &checkpoint={});
private:
  AudioMix block_;
  bool stateful_;
  std::string tap_;
  static constexpr std::int64_t block_size=4096;
};
Json audio_tap(const Project &project,const std::string &tap,std::int64_t frame);
}
#endif
