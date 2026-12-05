#ifndef FREEJ_PLAYBACK_H
#define FREEJ_PLAYBACK_H
#include "composition_tick.h"
#include "frame_step.h"
#include <memory>
#include <string>
class Context;
namespace freej_edit { struct Project; }
namespace freej_engine {
enum class SchedulerMode { live, timeline };
SchedulerMode parse_scheduler(const std::string &name);
const char *scheduler_name(SchedulerMode mode);

// Owns one native context and its immutable startup policy. Existing Context
// entry points remain live; timeline callers drive this session instead.
class PlaybackSession {
public:
  PlaybackSession(std::unique_ptr<Context> context,SchedulerMode mode,
      std::shared_ptr<const freej_edit::Project> project={},
      std::vector<std::shared_ptr<CompositionSource>> sources={});
  ~PlaybackSession();
  Context &context() { return *context_; }
  SchedulerMode mode() const { return mode_; }
  timeval step(const FrameHost &host);
  void cafudda();
  CompositionLease last() const { return last_; }
private:
  std::unique_ptr<Context> context_;
  const SchedulerMode mode_;
  std::shared_ptr<const freej_edit::Project> project_;
  std::unique_ptr<CompositionClock> clock_;
  std::int64_t next_=0;
  CompositionLease last_;
};
}
#endif
