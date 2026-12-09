#ifndef FREEJ_COMPOSITION_TICK_H
#define FREEJ_COMPOSITION_TICK_H

#include "frame_storage.h"
#include "../editor/media.h"
#include <functional>
#include <atomic>
#include <mutex>
#include <optional>
#include <stop_token>
#include <stdexcept>

namespace freej_engine {
using freej_edit::Rational;

// Position, rather than a publication generation or wall clock, identifies work.
struct CompositionRequest {
  std::uint64_t revision=0, epoch=0;
  std::int64_t frame=0, first_sample=0, end_sample=0;
  Rational begin, end;
  double seconds() const { return double(begin.num)/begin.den; }
  bool operator==(const CompositionRequest &) const = default;
};

struct SourceSnapshot {
  std::int64_t frame=0;
  Rational source_time;
  std::vector<double> parameters;
  enum class Availability { ready, gap, eof } availability=Availability::ready;
};

enum class CompositionError { cancelled, deadline, busy, capacity, gap, eof, source };
struct CompositionFailure : std::runtime_error {
  CompositionError code;
  CompositionFailure(CompositionError code,const char *message) : std::runtime_error(message),code(code) {}
};
struct Preparation {
  std::stop_token stop;
  std::chrono::steady_clock::time_point deadline;
  std::function<bool()> interrupted;
  std::function<bool()> stalled;
  bool cancelled() const;
  void checkpoint() const;
};
struct PreparedAudio { int channels=0; std::vector<float> samples; };
enum class MissingPicture { error, transparent, hold };

class CompositionSource {
public:
  virtual ~CompositionSource() = default;
  virtual SourceSnapshot resolve(const CompositionRequest &) = 0;
  // Return an immutable contribution. Output time is request.seconds(); source
  // time is snapshot.source_time. A held source picture still gets a new effect
  // evaluation at each output time.
  virtual FrameLease prepare(const CompositionRequest &, const SourceSnapshot &) = 0;
  // Blocking adapters must observe stop/deadline during their bounded work.
  // This fallback is suitable only for short synchronous preparation.
  virtual FrameLease prepare(const CompositionRequest &r,const SourceSnapshot &s,const Preparation &p) {
    p.checkpoint(); auto result=prepare(r,s); p.checkpoint(); return result;
  }
  virtual PreparedAudio audio(const CompositionRequest &,const SourceSnapshot &,const Preparation &) { return {}; }
  virtual MissingPicture missing(SourceSnapshot::Availability) const { return MissingPicture::error; }
  virtual bool stateful() const { return false; }
  virtual void reset(const Preparation &) {}
};

struct CompositionView {
  unsigned width=0, height=0;
  std::vector<std::size_t> sources; // bottom to top; references one shared source table
};
struct Contribution {
  SourceSnapshot snapshot;
  FrameLease picture;
  CompositionRequest request;
  PreparedAudio audio;
};
struct CompletedComposition {
  CompositionRequest request;
  std::shared_ptr<const CompositionRequest> identity;
  std::vector<Contribution> contributions;
  std::vector<FrameLease> views;
  PreparedAudio audio;
};
using CompositionLease = std::shared_ptr<const CompletedComposition>;

struct CompositionOptions {
  unsigned workers=1;
  std::size_t retained_ticks=8;
  std::chrono::milliseconds timeout{5000};
  std::int64_t replay_limit=100000;
  std::function<bool()> interrupted;
  std::function<CompositionRequest(std::int64_t,const CompositionRequest &)> request_at;
  // Interactive screen preparation only. Other consumers retain a fixed budget.
  bool stall_watchdog=false;
};

// Resolve every control before preparing anything,
// and prepare every source before any view is composited or completion exposed.
// Owned by one playback context and called by its single scheduling thread.
class CompositionClock {
public:
  CompositionClock(std::vector<std::shared_ptr<CompositionSource>> sources,
                   std::vector<CompositionView> views,CompositionOptions options={});
  CompositionLease evaluate(const CompositionRequest &request);
  bool requires_sequential_frames() const;
  // May be called by another thread. Caller settles evaluate before destroying
  // the context. Scheduler waits/joins hold no source/list/JS lock.
  void cancel();
private:
  std::vector<std::shared_ptr<CompositionSource>> sources_;
  std::vector<CompositionView> views_;
  CompositionLease completed_;
  CompositionOptions options_;
  std::vector<std::weak_ptr<const CompositionRequest>> retained_;
  std::vector<FrameLease> holds_;
  std::optional<CompositionRequest> previous_;
  bool damaged_=true;
  std::mutex evaluation_,control_;
  std::stop_source cancellation_;
  std::atomic<std::uint64_t> cancellation_generation_{0};
};

FrameLease compose_software(const CompositionView &, const std::vector<Contribution> &,
                            const std::function<void()> &checkpoint={});
// Presentation is separate from evaluation. All screens consume the same
// completed lease; no source is advanced by presenting another screen.
void present_composition(ViewPort &, const CompletedComposition &, std::size_t view);
}
#endif
