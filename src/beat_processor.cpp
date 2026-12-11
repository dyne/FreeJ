#include <beat_processor.h>
#include <audio_fft.h>
#include "fftw_planner.h"
#include "BTrack.h"
#include <samplerate.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace {
constexpr unsigned trackerRate = 44100;
constexpr int hop = 512;
constexpr int windowSize = 2 * hop;
// A BTrack prediction must coincide with recent or imminent spectral activity.
// Five hops allow 58 ms of phase error in either direction.
constexpr std::uint64_t confirmationWindow = 5 * hop;

// BTrack's constructor and destructor both operate on several FFTW plans.
struct DestroyTracker {
  void operator()(BTrack *tracker) const {
    std::lock_guard lock(fftw_planner_mutex());
    delete tracker;
  }
};

auto makeTracker()
{
  std::lock_guard lock(fftw_planner_mutex());
  return std::unique_ptr<BTrack, DestroyTracker>(new BTrack(hop, windowSize));
}
}

struct BeatProcessor::Impl {
  Impl(unsigned rate, std::uint64_t first)
    : inputRate(rate), firstFrame(first), ratio(double(trackerRate) / rate)
  {
    if (!BeatProcessor::supportsRate(rate))
      throw std::invalid_argument("unsupported beat processor sample rate");
    if (rate != trackerRate) {
      int error = 0;
      converter.reset(src_new(SRC_SINC_FASTEST, 1, &error));
      if (!converter) throw std::runtime_error(src_strerror(error));
    }
    for (int i = 0; i < windowSize; ++i)
      hann[i] = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / windowSize);
  }

  const unsigned inputRate;
  const std::uint64_t firstFrame;
  const double ratio;
  FFT fft{windowSize};
  std::unique_ptr<BTrack, DestroyTracker> tracker = makeTracker();
  std::unique_ptr<SRC_STATE, decltype(&src_delete)> converter{nullptr, src_delete};
  std::array<float, 4096> converted;
  std::array<float, windowSize> hann{}, pcm{}, windowed{};
  std::array<float, windowSize / 2 + 1> magnitude{}, previous{};
  int filled = 0;
  std::uint64_t samples = 0;
  std::optional<std::uint64_t> lastActivity;
  std::optional<std::uint64_t> lastConfirmed;
  std::optional<std::uint64_t> pendingCenter;
  double pendingScore = 0;
  std::optional<Beat> tracked;
  TickSink observe;
  std::array<Tick, confirmationWindow / hop + 2> held{};
  size_t head = 0, count = 0;
  std::optional<std::uint64_t> lastOnset;
  double previousFlux = 0;
  std::optional<double> announcedTempo;

  void publish() {
    auto &tick = held[head];
    if (tick.beat) {
      tick.tempoChanged = !announcedTempo || std::abs(tick.tracked->bpm - *announcedTempo) >= 2.0;
      if (tick.tempoChanged) announcedTempo = tick.tracked->bpm;
    } else if (!tick.tracked) {
      announcedTempo.reset();
    }
    observe(tick);
    head = (head + 1) % held.size();
    --count;
  }

  std::uint64_t sourceFrame(std::uint64_t center) const
  {
    // The sinc converter withholds output until it has enough input lookahead.
    // Output sample zero still represents input time zero. Mapping its output
    // index, instead of the input-consumption cursor, removes that latency.
    return firstFrame + center / trackerRate * inputRate +
        (center % trackerRate * inputRate + trackerRate / 2) / trackerRate;
  }

  void predict(std::uint64_t center, double flux, const BeatSink &emit) {
    if (flux > 1e-5) lastActivity = center;
    tracker->processOnsetDetectionFunctionSample(flux);
    const double bpm = tracker->getCurrentTempoEstimate();
    const double period = 60.0 * trackerRate / bpm;
    if (lastConfirmed && center - *lastConfirmed > period + 2 * confirmationWindow) {
      lastConfirmed.reset();
      tracked.reset();
    }
    if (tracker->beatDueInCurrentFrame()) {
      pendingCenter = center;
      pendingScore = tracker->getLatestCumulativeScoreValue();
    }
    if (!pendingCenter) return;
    if (center - *pendingCenter > confirmationWindow) {
      pendingCenter.reset();
      tracked.reset();
      lastConfirmed.reset();
      return;
    }
    if (!lastActivity || *lastActivity + confirmationWindow < *pendingCenter) return;

    const auto beatCenter = *pendingCenter;
    pendingCenter.reset();
    // Require two supported predictions a tempo period apart for acquisition.
    const bool acquired = lastConfirmed &&
        std::abs(double(beatCenter - *lastConfirmed) - period) <= 2 * confirmationWindow;
    lastConfirmed = beatCenter;
    if (acquired) {
      tracked = Beat{sourceFrame(beatCenter), bpm, pendingScore};
      emit(*tracked);
    } else {
      tracked.reset();
    }
  }

  void analyzeHop(const BeatSink &emit)
  {
    samples += hop;
    for (int i = 0; i < windowSize; ++i)
      windowed[i] = pcm[i] * hann[i];
    fft.Impulse2Magnitude(windowed.data(), magnitude.data());
    double flux = 0;
    for (size_t bin = 0; bin < magnitude.size(); ++bin)
      flux += std::max(0.f, magnitude[bin] - previous[bin]);
    previous.swap(magnitude);
    flux /= previous.size();

    // Trailing Hann window center, including the initial zero padding.
    const auto center = samples - hop;
    const auto old = tracked;
    predict(center, flux, emit);
    if (!observe) return;
    auto &tick = held[(head + count++) % held.size()];
    tick = {};
    tick.frame = sourceFrame(center);
    tick.flux = flux;
    tick.score = tracker->getLatestCumulativeScoreValue();
    tick.onset = flux > 1e-5 && previousFlux <= 1e-5 &&
        (!lastOnset || center - *lastOnset >= trackerRate / 20);
    if (tick.onset) lastOnset = center;
    previousFlux = flux;
    tick.tracked = tracked;
    if (tracked && (!old || old->frame != tracked->frame)) {
      for (size_t n = 0; n < count; ++n) {
        auto &candidate = held[(head + n) % held.size()];
        if (candidate.frame >= tracked->frame) {
          candidate.beat = candidate.frame == tracked->frame;
          candidate.tracked = tracked;
        }
      }
    }
    // Nothing earlier than an unresolved prediction can still change.
    while (count && (!pendingCenter || held[head].frame < sourceFrame(*pendingCenter))) publish();
  }

  void append(std::span<const float> input, const BeatSink &emit)
  {
    while (!input.empty()) {
      const auto count = std::min(input.size(), size_t(hop - filled));
      std::copy_n(input.begin(), count, pcm.begin() + hop + filled);
      input = input.subspan(count);
      filled += int(count);
      if (filled == hop) {
        analyzeHop(emit);
        std::copy_n(pcm.begin() + hop, hop, pcm.begin());
        filled = 0;
      }
    }
  }

  void process(std::span<const float> input, const BeatSink &emit)
  {
    if (!converter) {
      append(input, emit);
      return;
    }
    while (!input.empty()) {
      SRC_DATA data{};
      data.data_in = input.data();
      // Leave space for every output frame for both up- and down-sampling.
      const auto inputLimit = size_t((converted.size() - 1) / std::max(1.0, ratio));
      data.input_frames = std::min(input.size(), inputLimit);
      data.data_out = converted.data();
      data.output_frames = converted.size();
      data.src_ratio = ratio;
      int error = src_process(converter.get(), &data);
      if (error) throw std::runtime_error(src_strerror(error));
      if (!data.input_frames_used && !data.output_frames_gen)
        throw std::runtime_error("beat processor resampler stalled");
      input = input.subspan(data.input_frames_used);
      append(std::span(converted).first(data.output_frames_gen), emit);
    }
  }
};

bool BeatProcessor::supportsRate(unsigned rate)
{
  return rate && src_is_valid_ratio(double(trackerRate) / rate);
}

BeatProcessor::BeatProcessor(unsigned rate, std::uint64_t firstFrame)
  : impl_(std::make_unique<Impl>(rate, firstFrame)) {}
BeatProcessor::~BeatProcessor() = default;

double BeatProcessor::foldTempo(double bpm) {
  if (!std::isfinite(bpm) || bpm <= 0) throw std::invalid_argument("tempo must be finite and positive");
  while (bpm < 80) bpm *= 2;
  while (bpm > 160) bpm /= 2;
  return bpm;
}

void BeatProcessor::applyTempo(Tempo tempo) {
  if (tempo.mode == TempoMode::Free) {
    impl_->tracker->doNotFixTempo();
    return;
  }
  const auto bpm = foldTempo(tempo.bpm);
  if (tempo.mode == TempoMode::Fixed) {
    impl_->tracker->fixTempo(bpm);
  } else {
    impl_->tracker->doNotFixTempo();
    impl_->tracker->setTempo(bpm);
  }
}

void BeatProcessor::observe(TickSink sink) {
  impl_->observe = std::move(sink);
}

void BeatProcessor::finishObservations() {
  while (impl_->count) impl_->publish();
}

void BeatProcessor::process(std::span<const float> mono, const BeatSink &emit)
{
  impl_->process(mono, emit);
}

const std::optional<BeatProcessor::Beat> &BeatProcessor::trackedBeat() const
{
  return impl_->tracked;
}
