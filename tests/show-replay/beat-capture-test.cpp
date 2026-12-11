#include <audio_collector.h>
#include <audio_pipewire.h>
#include "audio-graph-fixture.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

void *(*jmemcpy)(void *, const void *, size_t) = std::memcpy;
void act(const char *, ...) {}
void error(const char *, ...) {}
void func(const char *, ...) {}

namespace {
using Clock = std::chrono::steady_clock;
using Status = AudioCollector::BeatStatus;
using Fixture = AudioGraphFixture;

void require(bool ok, const char *why)
{
  if (!ok) throw std::runtime_error(why);
}

void fill(float *pcm, unsigned count, uint64_t first, unsigned rate)
{
  const float pulse[] = {1, -0.75f, 0.5f, -0.25f};
  for (unsigned i = 0; i < count; ++i) {
    auto phase = (first + i) % (rate / 2);
    pcm[i] = phase < 4 ? pulse[phase] : 0;
  }
}

template<typename Predicate>
void await(Predicate ready)
{
  const auto deadline = Clock::now() + std::chrono::seconds(2);
  while (!ready()) {
    require(Clock::now() < deadline, "analysis worker did not reach expected cursor");
    std::this_thread::yield();
  }
}

void stalledConsumer()
{
  BeatCaptureQueue queue;
  std::array<float, 32> pcm{};
  unsigned first = 0;
  for (unsigned i = 0; i < BeatCaptureQueue::capacity; ++i) {
    pcm.fill(float(i));
    queue.write(pcm.data(), pcm.size(), first, 44100, 1);
    first += pcm.size();
  }
  auto epoch = queue.generation();
  queue.write(pcm.data(), pcm.size(), first, 44100, 1);
  first += pcm.size();
  require(queue.droppedFrames() == pcm.size() && queue.generation() != epoch, "full queue loss");
  for (unsigned i = 0; i < BeatCaptureQueue::capacity; ++i) {
    auto block = queue.front();
    require(block && block->generation == epoch && block->first == i * pcm.size() &&
            block->pcm.front() == i && block->pcm[block->count - 1] == i, "stalled PCM overwritten");
    queue.pop();
  }
  queue.write(pcm.data(), pcm.size(), first, 44100, 1);
  auto resumed = queue.front();
  require(resumed && resumed->generation == queue.generation() && resumed->first == first,
          "overrun did not fence the next interval");
  queue.pop();
  require(!queue.front(), "PCM packet repeated");
}

void submitted()
{
  constexpr unsigned rate = 44100, prefix = 1001;
  std::vector<float> pcm(40 * rate);
  fill(pcm.data(), pcm.size(), prefix, rate);
  AudioCollector first(127, rate, nullptr), second(200, rate, nullptr);
  std::array<float, prefix> quiet{};
  first.SubmitSamples(quiet.data(), quiet.size());
  require(first.GetBeatState().status == Status::Disabled, "default opt-out");
  require(first.SetBeatTracking(true) && second.SetBeatTracking(true), "enable submitted trackers");
  require(first.GetBeatState().status == Status::Warming, "startup unavailable");
  BeatProcessor reference(rate, prefix);
  std::vector<BeatProcessor::Beat> beats;
  reference.process(pcm, [&](auto b) { beats.push_back(b); });
  for (size_t i = 0; i < pcm.size();) {
    const auto n = std::min(pcm.size() - i, size_t(311));
    first.SubmitSamples(pcm.data() + i, n);
    second.SubmitSamples(quiet.data(), n);
    i += n;
  }
  auto state = first.GetBeatState();
  auto events = first.DrainBeatEvents();
  require(beats.size() > 64 && events.size() == 64 && state.eventCount == beats.size() &&
          state.droppedEvents == beats.size() - events.size(), "bounded ordered event overflow");
  for (size_t i = 0; i < events.size(); ++i) {
    size_t index = beats.size() - events.size() + i;
    require(events[i].beat == beats[index] && events[i].generation == state.generation &&
            events[i].sequence == index + 1 && events[i].rate == rate, "ordered retained event");
  }
  require(first.DrainBeatEvents().empty() && state.frame == prefix + pcm.size(), "drain once");
  require(second.GetBeatState().eventCount == 0 && !second.GetBeatState().last &&
          second.GetBeatState().frame == pcm.size(), "independent quiet collector");
  first.SubmitSamples(pcm.data(), pcm.size() / 4);
  require(first.GetBeatState().eventCount > state.eventCount, "queued events before disable");
  first.SetBeatTracking(false);
  require(first.GetBeatState().status == Status::Disabled && first.DrainBeatEvents().empty(),
          "disable fences pending events");
  first.SetBeatTracking(true);
  require(first.GetBeatState().generation > state.generation && !first.GetBeatState().last,
          "re-enable starts new generation");
  std::printf("submitted total=%llu retained=%zu evicted=%llu rate=%u first=%u end=%llu\n",
              (unsigned long long)state.eventCount, events.size(), (unsigned long long)state.droppedEvents,
              rate, prefix, (unsigned long long)state.frame);
}

void controls()
{
  constexpr unsigned rate = 44100;
  std::vector<float> pcm(24 * rate);
  fill(pcm.data(),pcm.size(),0,rate);
  AudioCollector audio(512,rate,nullptr);
  require(audio.EnableBeatObservations(),"enable controlled collector");
  BeatProcessor reference(rate);
  using Mode = BeatProcessor::TempoMode;
  // Compare every confirmed prediction at the same PCM boundaries, including
  // the upstream lock against a conflicting 120 BPM input, then its release.
  for (auto control : {BeatProcessor::Tempo{Mode::Fixed,45}, {Mode::Free,0}, {Mode::Hint,240}}) {
    require(audio.QueueBeatTempo(control),"queue tempo on analysis thread");
    if (control.mode != Mode::Free) control.bpm = control.mode == Mode::Fixed ? 90 : 120;
    reference.applyTempo(control);
    std::vector<BeatProcessor::Beat> expected;
    reference.process(pcm,[&](auto beat){ expected.push_back(beat); });
    audio.SubmitSamples(pcm.data(),pcm.size());
    const auto observed = audio.DrainBeatEvents();
    require(observed.size() == expected.size(),"tempo control changed event count");
    for (size_t i = 0; i < expected.size(); ++i)
      require(observed[i].beat == expected[i],"tempo control application order or folding");
    if (control.mode == Mode::Free)
      require(!expected.empty() && std::abs(expected.back().bpm-120) < 3,"released tempo did not reacquire");
    if (control.mode == Mode::Fixed)
      require(expected.empty() || expected.back().bpm < 100,"fixed tempo followed conflicting input");
  }
}

void capture()
{
  constexpr unsigned rate = 48000;
  constexpr uint64_t origin = (uint64_t{1} << 32) - 100000;
  uint64_t frame = origin;
  auto *device = PipeWireClient::Get();
  require(device->Attach("test"), "open fixture");
  {
    AudioCollector audio(127, 44100, device);
    require(!Fixture::count && audio.SetBeatTracking(true) && Fixture::count == 1,
            "beat-only collector registers its input");
    BeatProcessor reference(rate, origin);
    std::vector<BeatProcessor::Beat> beats;
    auto &port = Fixture::ports[0];
    for (unsigned block = 0; block < 3200; ++block) {
      // The legacy latest-window mailbox can skip several 127-frame windows.
      // Alternating graph quantum is still a continuous source for beats.
      const unsigned n = block % 2 ? 256 : 137;
      fill(port.pcm.data(), n, frame, rate);
      reference.process({port.pcm.data(), n}, [&](auto b) { beats.push_back(b); });
      Fixture::cycle(n, uint32_t(frame), rate);
      frame += n;
      if (block % 16 == 15) await([&] { return audio.GetBeatState().frame == frame; });
    }
    const auto state = audio.GetBeatState();
    const auto events = audio.DrainBeatEvents();
    require(events.size() == beats.size() && beats.size() > 16 && !state.droppedInputFrames &&
            !state.droppedEvents && state.rate == rate && state.last == reference.trackedBeat(),
            "worker retained every beat through stalled polling");
    for (size_t i = 0; i < beats.size(); ++i)
      require(events[i].beat == beats[i] && events[i].generation == state.generation,
              "wrap/variable quantum changed event stream");

    // Leave genuine events undrained before inducing the gap.
    for (unsigned i = 0; i < 256; ++i) {
      fill(port.pcm.data(), 256, frame, rate);
      Fixture::cycle(256, uint32_t(frame), rate);
      frame += 256;
      if (i % 16 == 15) await([&] { return audio.GetBeatState().frame == frame; });
    }
    const auto pending = audio.GetBeatState().eventCount - state.eventCount;
    require(pending > 0, "missing pre-gap events");
    // One forward hole invalidates old phase and reports its source-frame size.
    frame += 997;
    port.pcm.fill(0);
    Fixture::cycle(256, uint32_t(frame), rate);
    frame += 256;
    await([&] { return audio.GetBeatState().frame == frame; });
    auto reset = audio.GetBeatState();
    require(reset.generation > state.generation && reset.droppedInputFrames == 997 &&
            reset.droppedEvents == pending &&
            reset.status == Status::Warming && !reset.last && audio.DrainBeatEvents().empty(),
            "source hole did not invalidate history");

    // A single quantum larger than the queue must be rejected as a unit.
    std::vector<float> excess(BeatCaptureQueue::capacity * BeatCaptureQueue::blockFrames + 1);
    port.externalPcm = excess.data();
    Fixture::cycle(excess.size(), uint32_t(frame), rate);
    frame += excess.size();
    port.externalPcm = nullptr;
    auto overrun = audio.GetBeatState();
    require(overrun.droppedInputFrames == reset.droppedInputFrames + excess.size() &&
            overrun.generation > reset.generation && !overrun.last, "capture overrun not visible");

    Fixture::cycle(256, uint32_t(frame), 44100);
    frame += 256;
    await([&] { return audio.GetBeatState().frame == frame; });
    require(audio.GetBeatState().rate == 44100 && !audio.GetBeatState().last, "rate change reset");
    *port.linked = false;
    Fixture::cycle(256, uint32_t(frame), 44100);
    frame += 256;
    require(audio.GetBeatState().status == Status::Disconnected && audio.DrainBeatEvents().empty(),
            "unlink invalidates snapshot");
    *port.linked = true;
    // The restarted low-word clock establishes a new local epoch.
    Fixture::cycle(256, 2000, rate);
    await([&] { return audio.GetBeatState().frame == 2256; });
    require(audio.GetBeatState().status == Status::Warming, "reconnect must reacquire");
    Fixture::shutdown(Fixture::graph);
    require(audio.GetBeatState().status == Status::Disconnected && audio.DrainBeatEvents().empty(),
            "daemon shutdown fences delivery");
    std::printf("capture rate=%u start=%llu end=%llu exact_beats=%zu hole_frames=997 overrun_frames=%zu\n",
                rate, (unsigned long long)origin, (unsigned long long)state.frame, beats.size(), excess.size());
  }
  device->Detach();
}

void profile(bool enabled)
{
  auto *device = PipeWireClient::Get();
  require(device->Attach("timing"), "profile graph");
  {
    AudioCollector audio(1024, 48000, device);
    require(audio.AddAnalysisInput() >= 0 && audio.SetBeatTracking(enabled), "profile input");
    std::vector<double> ns;
    unsigned frame = 0;
    for (int i = 0; i < 2048; ++i) {
      fill(Fixture::ports[0].pcm.data(), 256, frame, 48000);
      auto start = Clock::now();
      Fixture::cycle(256, frame, 48000);
      ns.push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count());
      frame += 256;
      if (i % 16 == 15) await([&] {
        AudioCapture::Position pos;
        audio.GetFFT();
        return audio.CapturePosition(pos) && pos.first == frame - 1024;
      });
    }
    std::sort(ns.begin(), ns.end());
    require(!audio.GetBeatState().droppedInputFrames, "profile capture dropped PCM");
    AudioCollector submitted(1024, 48000, nullptr);
    submitted.SetBeatTracking(enabled);
    std::vector<float> pcm(frame);
    fill(pcm.data(), pcm.size(), 0, 48000);
    const auto start = Clock::now();
    for (unsigned at = 0; at < frame; at += 256) submitted.SubmitSamples(pcm.data() + at, 256);
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    std::printf("profile enabled=%d quantum=256 rate=48000 calls=%zu callback_p50_ns=%.0f "
                "p95_ns=%.0f max_ns=%.0f analysis_ms=%.3f source_s=%.3f\n",
                enabled, ns.size(), ns[ns.size()/2], ns[ns.size()*95/100], ns.back(), ms, frame/48000.0);
  }
  device->Detach();
}
}

int main()
{
  try {
    stalledConsumer();
    submitted();
    controls();
    capture();
    profile(false);
    profile(true);
    PipeWireClient::PackUpAndGoHome();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
  }
}
