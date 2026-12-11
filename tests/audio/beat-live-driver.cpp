#include <audio_collector.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

int main()
{
  char port[] = "replay_pcm:pulse";
  AudioCollector audio(port, 127, 44100);
  if (!audio.IsConnected() || !audio.SetBeatTracking(true)) return 1;
  // No encoder, playback, GetFFT or controller polling while events accumulate.
  std::this_thread::sleep_for(std::chrono::seconds(11));
  const auto state = audio.GetBeatState();
  const auto events = audio.DrainBeatEvents();
  int aligned = 0;
  double worst = 0;
  uint64_t previous = 0;
  for (const auto &event : events) {
    std::printf("live beat frame=%llu rate=%u bpm=%.3f sequence=%llu generation=%llu\n",
                (unsigned long long)event.beat.frame, event.rate, event.beat.bpm,
                (unsigned long long)event.sequence, (unsigned long long)event.generation);
    if (event.generation != state.generation || event.rate != 48000 || event.beat.frame <= previous)
      return 2;
    previous = event.beat.frame;
    const double ms = std::abs(std::remainder(double(event.beat.frame), 24000.0)) / 48;
    if (ms <= 60 && std::abs(event.beat.bpm - 120) <= 3) ++aligned;
    worst = std::max(worst, ms);
  }
  std::printf("live beats=%zu aligned=%d worst_ms=%.2f dropped_frames=%llu dropped_events=%llu\n",
              events.size(), aligned, worst, (unsigned long long)state.droppedInputFrames,
              (unsigned long long)state.droppedEvents);
  for (const auto &later : audio.DrainBeatEvents()) {
    if (later.beat.frame <= previous) return 2;
    previous = later.beat.frame;
  }
  return state.status == AudioCollector::BeatStatus::Tracking && aligned >= 12 &&
         aligned >= 0.9 * events.size() && !state.droppedInputFrames && !state.droppedEvents ? 0 : 3;
}
