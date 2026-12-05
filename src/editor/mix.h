#ifndef FREEJ_EDITOR_MIX_H
#define FREEJ_EDITOR_MIX_H
#include "project.h"
namespace freej_edit {
void load_mix(Project &project);
Json mix_report(const Project &project);
// Context-local offline PCM cache. Every tap uses the same global output grid.
class AudioMix {
public:
  explicit AudioMix(const Project &project):p_(project) {}
  const std::vector<float> &tap(const std::string &name,const std::function<void()> &checkpoint={});
private:
  const Project &p_;
  std::map<std::string,std::vector<float>> cache_;
  std::size_t allocated_=0;
};
Json audio_tap(const Project &project,const std::string &tap,std::int64_t frame);
}
#endif
