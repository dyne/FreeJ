#pragma once
#include <beat_processor.h>

enum class BeatNotification { Onset, Beat, Tempo };

// Counts include this entire hop. Within a hop callbacks follow this order.
struct BeatObservation {
  BeatProcessor::Tick tick;
  std::uint64_t eventCount = 0, beatCount = 0;
  void update(const BeatProcessor::Tick &value) {
    tick = value;
    eventCount += notifications();
    beatCount += tick.beat;
  }
  unsigned notifications() const { return tick.onset + tick.beat + tick.tempoChanged; }
  template<class Emit> void each(Emit emit) const {
    auto sequence = eventCount - notifications();
    if (tick.onset) emit(BeatNotification::Onset, ++sequence);
    if (tick.beat) emit(BeatNotification::Beat, ++sequence);
    if (tick.tempoChanged) emit(BeatNotification::Tempo, ++sequence);
  }
};
