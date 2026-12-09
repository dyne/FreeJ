#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>

namespace freej_edit {

// Scoped to the synchronous play command. Write completed work even when
// opening the project or the first mix throws before the window is presented.
struct PlayProfile {
  using Clock=std::chrono::steady_clock;
  inline static thread_local PlayProfile *active=nullptr;
  double hash_ms=0,index_ms=0,audio_ms=0,picture_ms=0,first_mix_ms=0,load_ms=0;
  double probe_ms=0,device_open_ms=0,first_decode_ms=0,first_evaluate_ms=0;
  Clock::time_point entered,loaded{},ready{},reload_requested{};
  bool presented_once=false,reload_pending=false;
  struct Work {
    double probe,hash,index,audio,picture;
    std::uint64_t bytes,frames,memory_hits,disk_hits,builds;
  };
  Work reload_before{};
  Work work() const { return {probe_ms,hash_ms,index_ms,audio_ms,picture_ms,hash_bytes,index_frames,index_memory_hits,index_disk_hits,index_builds}; }
  static double ms(Clock::time_point a,Clock::time_point b) {
    return std::chrono::duration<double,std::milli>(b-a).count();
  }
  void presented() {
    if (presented_once && !reload_pending) return;
    // Called only after SDL_RenderPresent succeeds. These snapshots exclude
    // subsequent playback; cumulative play_profile counters remain unchanged.
    const auto now=Clock::now();
    const auto monotonic=ms(Clock::time_point{},now);
    if (!presented_once) {
      presented_once=true;
      std::fprintf(stderr,"first_picture_ms=%.3f load_project_ms=%.3f setup_ms=%.3f "
          "first_tick_and_present_ms=%.3f present_monotonic_ms=%.3f command_entry_monotonic_ms=%.3f "
          "startup_probe_ms=%.3f startup_hash_ms=%.3f startup_hash_bytes=%llu "
          "startup_index_ms=%.3f startup_index_frames=%llu startup_audio_ms=%.3f "
          "device_open_ms=%.3f first_decode_ms=%.3f first_evaluate_ms=%.3f "
          "startup_index_memory_hits=%llu startup_index_disk_hits=%llu startup_index_builds=%llu "
          "retained_indexes=%llu\n",
          ms(entered,now),ms(entered,loaded),ms(loaded,ready),ms(ready,now),monotonic,ms(Clock::time_point{},entered),
          probe_ms,hash_ms,(unsigned long long)hash_bytes,index_ms,(unsigned long long)index_frames,
          audio_ms,device_open_ms,first_decode_ms,first_evaluate_ms,
          (unsigned long long)index_memory_hits,(unsigned long long)index_disk_hits,
          (unsigned long long)index_builds,(unsigned long long)retained_indexes);
      std::fflush(stderr);
    } else if (reload_pending) {
      reload_pending=false;
      std::fprintf(stderr,"reload_picture_ms=%.3f present_monotonic_ms=%.3f "
          "reload_probe_ms=%.3f reload_hash_ms=%.3f reload_hash_bytes=%llu "
          "reload_index_ms=%.3f reload_index_frames=%llu reload_audio_ms=%.3f "
          "reload_decode_ms=%.3f reload_index_memory_hits=%llu reload_index_disk_hits=%llu "
          "reload_index_builds=%llu retained_indexes=%llu\n",ms(reload_requested,now),monotonic,
          probe_ms-reload_before.probe,hash_ms-reload_before.hash,
          (unsigned long long)(hash_bytes-reload_before.bytes),index_ms-reload_before.index,
          (unsigned long long)(index_frames-reload_before.frames),audio_ms-reload_before.audio,
          picture_ms-reload_before.picture,(unsigned long long)(index_memory_hits-reload_before.memory_hits),
          (unsigned long long)(index_disk_hits-reload_before.disk_hits),(unsigned long long)(index_builds-reload_before.builds),
          (unsigned long long)retained_indexes);
      std::fflush(stderr);
    }
  }
  std::uint64_t hash_bytes=0,index_frames=0,audio_samples=0,pcm_bytes=0,picture_frames=0;
  std::uint64_t index_disk_hits=0,index_cache_misses=0,index_builds=0,index_publications=0,index_publication_failures=0;
  std::uint64_t index_memory_hits=0,retained_indexes=0;
  std::uint64_t tap_request_bytes=0;
  std::uint64_t device_mix_samples=0,device_queue_samples=0,device_clock_reads=0,monotonic_clock_reads=0;
  std::uint64_t mix_peak_bytes=0,decode_block_peak_bytes=0,source_window_peak_bytes=0,reader_cache_peak_bytes=0;
  std::uint64_t caption_rasterizations=0,caption_raster_peak_bytes=0;
  bool mix_attempted=false,mix_ready=false;
  explicit PlayProfile(bool enabled,Clock::time_point entry=Clock::now()):entered(entry) { if (enabled) active=this; }
  ~PlayProfile() {
    if (active!=this) return;
    active=nullptr;
    std::fprintf(stderr,"play_profile load_ms=%.3f hash_ms=%.3f hash_bytes=%llu index_ms=%.3f "
        "index_frames=%llu audio_ms=%.3f audio_samples=%llu pcm_materialized_bytes=%llu "
        "picture_ms=%.3f picture_frames=%llu first_mix_attempted=%d first_mix_ready=%d "
        "first_mix_ms=%.3f tap_request_bytes=%llu mix_peak_bytes=%llu decode_block_peak_bytes=%llu "
        "source_window_peak_bytes=%llu reader_cache_peak_bytes=%llu "
        "caption_rasterizations=%llu caption_raster_peak_bytes=%llu probe_ms=%.3f device_open_ms=%.3f "
        "command_entry_monotonic_ms=%.3f command_elapsed_ms=%.3f "
        "device_mix_samples=%llu device_queue_samples=%llu device_clock_reads=%llu monotonic_clock_reads=%llu\n",load_ms,hash_ms,(unsigned long long)hash_bytes,
        index_ms,(unsigned long long)index_frames,audio_ms,(unsigned long long)audio_samples,
        (unsigned long long)pcm_bytes,picture_ms,(unsigned long long)picture_frames,
        int(mix_attempted),int(mix_ready),first_mix_ms,(unsigned long long)tap_request_bytes,
        (unsigned long long)mix_peak_bytes,(unsigned long long)decode_block_peak_bytes,
        (unsigned long long)source_window_peak_bytes,(unsigned long long)reader_cache_peak_bytes,
        (unsigned long long)caption_rasterizations,(unsigned long long)caption_raster_peak_bytes,probe_ms,device_open_ms,
        ms(Clock::time_point{},entered),ms(entered,Clock::now()),
        (unsigned long long)device_mix_samples,(unsigned long long)device_queue_samples,
        (unsigned long long)device_clock_reads,(unsigned long long)monotonic_clock_reads);
  }
};

struct PlayTimer {
  double *total;
  PlayProfile::Clock::time_point start;
  explicit PlayTimer(double *destination):total(destination) {
    if (total) start=PlayProfile::Clock::now();
  }
  void finish() {
    if (total) {
      *total+=std::chrono::duration<double,std::milli>(PlayProfile::Clock::now()-start).count();
      total=nullptr;
    }
  }
  ~PlayTimer() { finish(); }
};
}
