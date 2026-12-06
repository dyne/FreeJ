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
  std::uint64_t hash_bytes=0,index_frames=0,audio_samples=0,pcm_bytes=0,picture_frames=0;
  std::uint64_t tap_request_bytes=0;
  std::uint64_t mix_peak_bytes=0,decode_block_peak_bytes=0,source_window_peak_bytes=0,reader_cache_peak_bytes=0;
  std::uint64_t caption_rasterizations=0,caption_raster_peak_bytes=0;
  bool mix_attempted=false,mix_ready=false;
  explicit PlayProfile(bool enabled) { if (enabled) active=this; }
  ~PlayProfile() {
    if (active!=this) return;
    active=nullptr;
    std::fprintf(stderr,"play_profile load_ms=%.3f hash_ms=%.3f hash_bytes=%llu index_ms=%.3f "
        "index_frames=%llu audio_ms=%.3f audio_samples=%llu pcm_materialized_bytes=%llu "
        "picture_ms=%.3f picture_frames=%llu first_mix_attempted=%d first_mix_ready=%d "
        "first_mix_ms=%.3f tap_request_bytes=%llu mix_peak_bytes=%llu decode_block_peak_bytes=%llu "
        "source_window_peak_bytes=%llu reader_cache_peak_bytes=%llu "
        "caption_rasterizations=%llu caption_raster_peak_bytes=%llu\n",load_ms,hash_ms,(unsigned long long)hash_bytes,
        index_ms,(unsigned long long)index_frames,audio_ms,(unsigned long long)audio_samples,
        (unsigned long long)pcm_bytes,picture_ms,(unsigned long long)picture_frames,
        int(mix_attempted),int(mix_ready),first_mix_ms,(unsigned long long)tap_request_bytes,
        (unsigned long long)mix_peak_bytes,(unsigned long long)decode_block_peak_bytes,
        (unsigned long long)source_window_peak_bytes,(unsigned long long)reader_cache_peak_bytes,
        (unsigned long long)caption_rasterizations,(unsigned long long)caption_raster_peak_bytes);
  }
};

struct PlayTimer {
  double *total;
  PlayProfile::Clock::time_point start;
  explicit PlayTimer(double *destination):total(destination) {
    if (total) start=PlayProfile::Clock::now();
  }
  ~PlayTimer() {
    if (total) *total+=std::chrono::duration<double,std::milli>(PlayProfile::Clock::now()-start).count();
  }
};
}
