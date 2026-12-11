#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

// One continuous timeline of mono floating-point PCM, owned by an analysis
// thread. Construct a new processor for a gap or change of source sample rate.
class BeatProcessor {
public:
  struct Beat {
    std::uint64_t frame;  // absolute frame on the original input clock
    double bpm;
    double score;        // raw, uncalibrated BTrack cumulative score
    bool operator==(const Beat &) const = default;
  };
  using BeatSink = std::function<void(const Beat &)>;

  static bool supportsRate(unsigned inputRate);
  BeatProcessor(unsigned inputRate, std::uint64_t firstFrame = 0);
  ~BeatProcessor();
  BeatProcessor(const BeatProcessor &) = delete;
  BeatProcessor &operator=(const BeatProcessor &) = delete;

  // A prediction can be delivered a few hops later, once supported by input.
  void process(std::span<const float> mono, const BeatSink &emit);
  // Empty during acquisition and after a missed beat. Use the input sample
  // clock to interpolate phase between confirmed beats.
  const std::optional<Beat> &trackedBeat() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
