#include <beat_processor.h>
#include <audio_fft.h>

#include <algorithm>
#include <array>
#include <barrier>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using Beat = BeatProcessor::Beat;
constexpr std::uint64_t origin = (std::uint64_t{1} << 34) + 71;
constexpr int steadySeconds = 120;
constexpr int changedEnd = steadySeconds + 32;
constexpr int restart = changedEnd + 8;
constexpr int end = restart + 24;

void require(bool ok, const char *why)
{
  if (!ok) throw std::runtime_error(why);
}

int clickFrame(int rate, int start, int beat, int bpm)
{
  // Match the pinned BTrack fixture's first sample and four-sample pulse.
  return std::lround((start + 137.0 / 44100 + beat * 60.0 / bpm) * rate);
}

void addClicks(std::vector<float> &pcm, int rate, int start, int stop, int bpm)
{
  constexpr std::array pulse{1.f, -0.75f, 0.5f, -0.25f};
  for (int i = 0; i < (stop - start) * bpm / 60; ++i)
    std::copy(pulse.begin(), pulse.end(), pcm.begin() + clickFrame(rate, start, i, bpm));
}

std::vector<Beat> trace(std::span<const float> pcm, int rate, std::span<const int> chunks)
{
  BeatProcessor processor(rate, origin);
  std::vector<Beat> beats;
  const auto emit = [&](const Beat &beat) {
    require(beats.empty() || beats.back().frame < beat.frame, "non-monotonic beat");
    require(beat == processor.trackedBeat(), "inconsistent event and tracking state");
    beats.push_back(beat);
  };
  require(!processor.trackedBeat(), "valid beat at startup");
  for (size_t pos = 0, block = 0; pos < pcm.size(); ++block) {
    const auto n = std::min(size_t(chunks[block % chunks.size()]), pcm.size() - pos);
    processor.process(pcm.subspan(pos, n), emit);
    pos += n;
    if (pos > size_t(changedEnd + 1) * rate && pos < size_t(restart) * rate)
      require(!processor.trackedBeat(), "valid phase during silence");
  }
  return beats;
}

void checkSegment(const std::vector<Beat> &beats, int rate, int start, int stop, int bpm)
{
  int previous = -1;
  int consecutive = 0;
  const int expected = (stop - start - 8) * bpm / 60;
  int aligned = 0;
  int predicted = 0;
  double acquisition = -1;
  double worst = 0;
  double lastBpm = 0;
  for (const auto &beat : beats) {
    const double t = double(beat.frame - origin) / rate;
    if (t < start || t >= stop) continue;
    const int nearest = std::lround((t - start - 137.0 / 44100) * bpm / 60);
    const auto click = clickFrame(rate, start, nearest, bpm);
    const double errorMs = std::abs(double(beat.frame - origin) - click) * 1000 / rate;
    const bool match = nearest >= 0 && click < stop * rate && errorMs <= 60 &&
                       std::abs(beat.bpm - bpm) <= 3;
    consecutive = match ? (nearest == previous + 1 ? consecutive + 1 : 1) : 0;
    if (consecutive == 4 && acquisition < 0) acquisition = t - start;
    if (click >= (start + 8) * rate && click < stop * rate) {
      require(nearest != previous, "multiple beats at one click");
      ++predicted;
      if (match) ++aligned;
      worst = std::max(worst, errorMs);
      lastBpm = beat.bpm;
    }
    previous = nearest;
  }
  std::cout << "flux rate=" << rate << " start_s=" << start << " target=" << bpm
            << " bpm=" << lastBpm << " acquired_s=" << acquisition
            << " aligned=" << aligned << "/" << predicted << "/" << expected
            << " max_error_ms=" << worst << std::endl;
  require(acquisition >= 0, "could not acquire four consecutive aligned beats");
  require(aligned >= 0.9 * expected && aligned >= 0.9 * predicted, "alignment or tempo below target");
  require(worst <= 60, "cumulative phase error outside tolerance");
}

void checkRate(int rate)
{
  std::vector<float> pcm(end * rate);
  addClicks(pcm, rate, 0, steadySeconds, 120);
  addClicks(pcm, rate, steadySeconds, changedEnd, 150);
  addClicks(pcm, rate, restart, end, 120);
  const auto expected = trace(pcm, rate, std::array{512});
  checkSegment(expected, rate, 0, 24, 120); // same first 24 seconds as btrack-contract
  checkSegment(expected, rate, 0, steadySeconds, 120);
  checkSegment(expected, rate, steadySeconds, changedEnd, 150);
  checkSegment(expected, rate, restart, end, 120);
  for (auto beat : expected)
    require(beat.frame < origin + changedEnd * rate || beat.frame >= origin + restart * rate,
            "a beat was reported inside the silent gap");
  require(trace(pcm, rate, std::array{1024}) == expected, "caller FFT window altered events");
  require(trace(pcm, rate, std::array{1, 13, 4099, 137, 255, 7, 8192}) == expected,
          "irregular input partition altered events");
}

void checkQuiet(int rate)
{
  BeatProcessor processor(rate);
  std::vector<float> pcm(rate * 12);
  pcm[rate * 4] = 1.f;
  int events = 0;
  std::size_t onsets = 0;
  processor.observe([&](const BeatProcessor::Tick &tick) {
    if (tick.onset) {
      require(std::abs(double(tick.frame)/rate - 4.0) < .02 && tick.flux > 1e-5,
              "isolated attack on source clock");
      ++onsets;
    }
    require(!tick.beat && !tick.tempoChanged && !tick.tracked, "silent beat observation");
  });
  processor.process(pcm, [&](auto &) { ++events; });
  processor.finishObservations();
  require(onsets == 1, "isolated attack or silence fired duplicate onsets");
  require(!events && !processor.trackedBeat(), "isolated click or silence acquired a beat");
}

void checkConcurrentPlans()
{
  std::barrier start(2);
  std::jthread legacy([&] {
    std::array<float, 300> samples{};
    std::array<float, 151> bins{};
    for (int i = 0; i < 32; ++i) {
      start.arrive_and_wait();
      FFT fft(samples.size());
      fft.Impulse2Freq(samples.data(), bins.data());
    }
  });
  for (int i = 0; i < 32; ++i) {
    start.arrive_and_wait();
    BeatProcessor processor(48000);
  }
}

void checkNotifications()
{
  constexpr int rate = 44100;
  std::vector<float> pcm(48 * rate);
  addClicks(pcm, rate, 0, 24, 120);
  addClicks(pcm, rate, 24, 48, 150);
  BeatProcessor processor(rate, origin);
  std::optional<double> announced;
  std::uint64_t previousFrame = 0;
  bool steady120 = false, changed150 = false;
  std::vector<Beat> predictions, notifications;
  processor.observe([&](const BeatProcessor::Tick &tick) {
    require(tick.frame > previousFrame, "hop order across delayed confirmations");
    previousFrame = tick.frame;
    if (!tick.tracked) announced.reset();
    if (tick.beat) {
      require(tick.tracked && tick.tracked->frame == tick.frame, "confirmed beat on its original hop");
      notifications.push_back(*tick.tracked);
      bool changed = !announced || std::abs(tick.tracked->bpm - *announced) >= 2.0;
      require(tick.tempoChanged == changed, "tempo-change tolerance");
      if (changed) {
        announced = tick.tracked->bpm;
        if (std::abs(*announced - 120) < 3) steady120 = true;
        if (steady120 && std::abs(*announced - 150) < 3) changed150 = true;
      }
    } else {
      require(!tick.tempoChanged, "tempo change without confirmed evidence");
    }
  });
  processor.process(pcm,[&](auto beat){ predictions.push_back(beat); });
  processor.finishObservations();
  require(changed150 && notifications == predictions, "all timed signals through tempo change");
}
}

int main()
{
  try {
    checkConcurrentPlans();
    checkNotifications();
    checkQuiet(44100);
    checkQuiet(48000);
    checkRate(44100);
    checkRate(48000);
    checkRate(22050);
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
