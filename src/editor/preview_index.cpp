#include "preview_index.h"
#include "play_diagnostics.h"
#include "play_profile.h"
#include "play_progress.h"
#include "project.h"
#include "review_inputs.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <csignal>

namespace freej_edit {
namespace {
volatile std::sig_atomic_t interrupted=0;
thread_local bool poll_window=false;
thread_local std::stop_token background_stop;
void interrupt(int) { interrupted=1; }

struct ClipRange {
  Rational begin,end;
};
void check_handles(const std::vector<ClipRange> &ranges,Rational begin,Rational end,const char *kind) {
  for (const auto &range:ranges) if (range.begin<begin || end<range.end)
    throw Error("invalid_request","/clips/range",std::string(kind)+" trim exceeds decoded source handles");
}

bool same_stamp(const FrameStamp &a,const FrameStamp &b) {
  return a.pts==b.pts && a.duration==b.duration && a.time_base==b.time_base &&
      a.begin==b.begin && a.end==b.end && a.key_frame==b.key_frame;
}
bool same_stamp(const AudioSeekPoint &a,const AudioSeekPoint &b) {
  return a.pts==b.pts && a.begin==b.begin && a.samples==b.samples && a.rate==b.rate &&
      a.skip==b.skip && a.discard==b.discard;
}

void index_event(const char *kind,const char *event,const MediaInfo &source,std::size_t count) {
  PlayDiagnostics::print("Preview %s index %s | %s | %llu frames",kind,event,source.path.filename().c_str(),
      static_cast<unsigned long long>(count));
}
std::unique_lock<std::timed_mutex> foreground_lock(std::timed_mutex &mutex) {
  std::unique_lock lock(mutex,std::defer_lock);
  while (!lock.try_lock_for(std::chrono::milliseconds(8))) check_preview_interrupt();
  return lock;
}
}

bool preview_interrupted() {
  if (interrupted || background_stop.stop_requested()) return true;
  if (!poll_window) return false;
  using Clock=std::chrono::steady_clock;
  static thread_local auto last=Clock::time_point{};
  const auto now=Clock::now();
  if (now-last>=std::chrono::milliseconds(8)) {
    SDL_PumpEvents();
    last=now;
  }
  return SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
}
void check_preview_interrupt() {
  if (preview_interrupted()) throw Error("interrupted","/preview","preview closed");
}

struct PreviewInterrupt::State {
  struct sigaction previous{};
};
PreviewInterrupt::PreviewInterrupt():state_(std::make_unique<State>()) {
  interrupted=0;
  struct sigaction action{};
  action.sa_handler=interrupt;
  sigemptyset(&action.sa_mask);
  if (::sigaction(SIGINT,&action,&state_->previous)<0)
    throw Error("playback_error","/preview","could not install preview interrupt handler");
}
PreviewInterrupt::~PreviewInterrupt() {
  poll_window=false;
  ::sigaction(SIGINT,&state_->previous,nullptr);
  interrupted=0;
}
void PreviewInterrupt::watch_window() { poll_window=true; }
int PreviewInterrupt::exit_status() const { return interrupted ? 130 : 0; }

struct PreviewVideoIndex::State {
  MediaInfo source;
  int stream;
  std::timed_mutex mutex;
  std::vector<FrameStamp> frames;
  std::vector<ClipRange> ranges;
  std::unique_ptr<VideoIndexScan> scan;
  std::size_t last_key=0,previous_key=0,saved=0;
  bool complete=false,table_checked=false;

  State(const MediaInfo &source,int stream,std::vector<FrameStamp> retained)
      :source(source),stream(stream),frames(std::move(retained)) {
    if (frames.empty()) if (auto partial=read_video_checkpoint(source,stream)) {
      frames=std::move(*partial);
      saved=frames.size();
    }
    if (!frames.empty()) {
      table_checked=true;
      for (const auto &f:frames) if (f.key_frame) {
        previous_key=last_key;
        last_key=f.index;
      }
      index_event("video","resuming",source,frames.size());
    }
    source.review_input->verify();
  }

  std::unique_ptr<VideoIndexScan> open_scan() const {
    return std::make_unique<VideoIndexScan>(source.input_path(),stream,preview_interrupted);
  }
  void resume_video() {
    scan=open_scan();
    if (frames.empty()) return;
    // Restart at the conservative seek point already used by the picture
    // reader. Match the overlapping displayed frames before extending it.
    FrameStamp f;
    try {
      scan->seek(frames.back().seek_pts);
      while (scan->next(f) && f.pts<frames.back().pts) {
        auto it=std::lower_bound(frames.begin(),frames.end(),f.pts,
            [](const FrameStamp &stamp,std::int64_t pts) { return stamp.pts<pts; });
        if (it==frames.end() || !same_stamp(*it,f)) break;
        while (++it!=frames.end() && scan->next(f) && same_stamp(*it,f)) {}
        if (it==frames.end()) {
          index_event("video","continued from seek point",source,frames.size());
          return;
        }
        break;
      }
    } catch (const Error &e) {
      if (e.code=="interrupted") throw;
    }
    // Some demuxers cannot reproduce a seek anchor. A linear replay can
    // validate that same saved prefix without publishing duplicate stamps.
    scan=open_scan();
    for (const auto &stamp:frames)
      if (!scan->next(f) || !same_stamp(stamp,f))
        throw Error("media_error","/video_stream","saved video checkpoint differs from decoded source");
  }

  void step(std::size_t count) {
    if (complete) return;
    check_preview_interrupt();
    auto *profile=PlayProfile::active;
    PlayTimer timer(profile ? &profile->index_ms : nullptr);
    if (!scan) resume_video();
    FrameStamp stamp;
    for (std::size_t n=0;n<count;++n) {
      if (!scan->next(stamp)) {
        complete=true;
        scan.reset();
        if (frames.empty()) throw Error("invalid_request","/clips/range","video source has no displayed frames");
        const auto stored=store_preview_video_index(source,stream,frames,true);
        if (stored) index_event("video","saved",source,frames.size());
        check_handles(ranges,frames.front().begin,frames.back().end,"video");
        return;
      }
      if (!frames.empty() && (frames.back().end!=stamp.begin || frames.back().time_base!=stamp.time_base))
        throw Error("media_error","/video_stream","decoder did not continue the indexed presentation clock");
      stamp.index=frames.size();
      if (stamp.key_frame) { previous_key=last_key; last_key=frames.size(); }
      stamp.seek_pts=frames.empty() ? stamp.pts : frames[previous_key].pts;
      frames.push_back(stamp);
      if (profile) ++profile->index_frames;
    }
  }
  void try_mp4_table() {
    if (complete || table_checked) return;
    table_checked=true;
    auto table=mp4_video_index(source.input_path(),stream,preview_interrupted);
    if (table.empty() || table.size()<frames.size() ||
        !std::equal(frames.begin(),frames.end(),table.begin(),
            [](const FrameStamp &a,const FrameStamp &b) { return same_stamp(a,b); })) return;
    frames=std::move(table);
    complete=true;
    scan.reset();
    index_event("video","MP4 timing table",source,frames.size());
    if (store_preview_video_index(source,stream,frames,true)) index_event("video","saved",source,frames.size());
    check_handles(ranges,frames.front().begin,frames.back().end,"video");
  }
};
PreviewVideoIndex::PreviewVideoIndex(const MediaInfo &source,int stream,std::vector<FrameStamp> retained)
    :state_(std::make_unique<State>(source,stream,std::move(retained))) {}
PreviewVideoIndex::~PreviewVideoIndex() { save(); }
void PreviewVideoIndex::expect(Rational begin,Rational end) { state_->ranges.push_back({begin,end}); }
const std::vector<FrameStamp> &PreviewVideoIndex::frames() const { return state_->frames; }
std::unique_lock<std::timed_mutex> PreviewVideoIndex::through(Rational time) {
  auto &s=*state_;
  auto lock=foreground_lock(s.mutex);
  if (!s.complete && (s.frames.empty() || !(time<s.frames.back().end))) {
    PlayProgress::Phase progress("building video index to playback position",s.source.path,s.stream);
    progress.work("frames",std::nullopt);
    progress.baseline(s.frames.size());
    while (!s.complete && (s.frames.empty() || !(time<s.frames.back().end))) {
      s.step(16);
      if (!s.frames.empty()) progress.update(s.frames.size(),double(s.frames.back().end.num)/s.frames.back().end.den);
    }
  }
  return lock;
}
std::unique_lock<std::timed_mutex> PreviewVideoIndex::through_frame(std::size_t frame) {
  auto &s=*state_;
  auto lock=foreground_lock(s.mutex);
  if (!s.complete && s.frames.size()<=frame) {
    PlayProgress::Phase progress("building video index to frame trim",s.source.path,s.stream);
    progress.work("frames",frame+1);
    progress.baseline(s.frames.size());
    s.try_mp4_table();
    while (!s.complete && s.frames.size()<=frame) {
      s.step(std::min<std::size_t>(32,frame+1-s.frames.size()));
      progress.update(s.frames.size());
    }
  }
  return lock;
}
VideoIndex PreviewVideoIndex::completed() {
  auto &s=*state_;
  auto lock=foreground_lock(s.mutex);
  if (!s.complete || s.frames.empty()) return {};
  return std::make_shared<const std::vector<FrameStamp>>(s.frames);
}
std::vector<FrameStamp> PreviewVideoIndex::checkpoint() {
  auto lock=foreground_lock(state_->mutex);
  return state_->frames;
}
bool PreviewVideoIndex::step() {
  auto &s=*state_;
  std::lock_guard lock(s.mutex);
  s.try_mp4_table();
  s.step(32);
  return !s.complete;
}
void PreviewVideoIndex::save() noexcept {
  auto &s=*state_;
  try {
    std::lock_guard lock(s.mutex);
    if (!s.complete && s.saved<s.frames.size() && store_preview_video_index(s.source,s.stream,s.frames,false)) {
      s.saved=s.frames.size();
      index_event("video","checkpoint saved",s.source,s.saved);
    }
  } catch (...) {} // Cache is disposable, including on source replacement.
}

struct PreviewAudioIndex::State {
  MediaInfo source;
  int stream;
  std::timed_mutex mutex;
  AudioIndex audio,decoded;
  std::unique_ptr<AudioStreamReader> scan;
  std::vector<ClipRange> ranges;
  std::size_t checkpoint=0,saved=0,replayed=0;
  bool complete=false,has_samples=false;
  Rational origin,end;

  State(const MediaInfo &source,int stream):source(source),stream(stream) {
    audio.independent=true;
    if (auto full=read_preview_audio_index(source,stream,true)) {
      audio=std::move(*full);
      complete=true;
      index_event("audio","cache hit",source,audio.frames.size());
    } else if (auto partial=read_preview_audio_index(source,stream,false)) {
      audio=std::move(*partial);
      checkpoint=saved=audio.frames.size();
      index_event("audio","resuming",source,saved);
    }
    source.review_input->verify();
    for (const auto &frame:audio.frames) timing(frame);
  }

  void timing(const AudioSeekPoint &frame) {
    if (frame.samples==frame.skip+frame.discard) return;
    if (!has_samples) origin=frame.begin+Rational(frame.skip,frame.rate);
    has_samples=true;
    end=frame.begin+Rational(frame.samples-frame.discard,frame.rate);
  }

  void check_ranges() {
    if (!has_samples) throw Error("invalid_request","/clips/range","audio source has no decoded samples");
    check_handles(ranges,origin,end,"audio");
  }

  void append_decoded() {
    for (const auto &frame:decoded.frames) {
      if (replayed<checkpoint) {
        if (!same_stamp(audio.frames[replayed],frame))
          throw Error("media_error","/audio_stream","saved audio checkpoint differs from decoded source");
      } else {
        audio.frames.push_back(frame);
        timing(frame);
      }
      ++replayed;
    }
    audio.independent=audio.independent && decoded.independent;
    if (!audio.minimum_sample_rate || (decoded.minimum_sample_rate && decoded.minimum_sample_rate<audio.minimum_sample_rate))
      audio.minimum_sample_rate=decoded.minimum_sample_rate;
    decoded.frames.clear();
  }

  std::unique_ptr<AudioStreamReader> open_scan() {
    return std::make_unique<AudioStreamReader>(source.input_path(),stream,Rational(),Rational(),0,
        &decoded,check_preview_interrupt);
  }
  bool resume_audio() {
    constexpr std::size_t overlap=24;
    if (checkpoint<=overlap) return false;
    const auto first=checkpoint-overlap;
    const auto &anchor=audio.frames[first];
    if (!scan->seek_index(anchor.pts,anchor.rate,check_preview_interrupt)) return false;
    std::size_t matched=first;
    // Let the demuxer land slightly early. Require an exact run of prior
    // stamps before accepting the resumed codec clock, including discard.
    for (std::size_t i=0;i<256;++i) {
      if (!scan->scan_index(1,check_preview_interrupt)) return false;
      const auto frame=decoded.frames.back();
      decoded.frames.clear();
      if (matched==first && frame.pts<anchor.pts) continue;
      if (!same_stamp(audio.frames[matched],frame)) return false;
      if (++matched==checkpoint) {
        replayed=checkpoint;
        index_event("audio","continued from seek point",source,replayed);
        return true;
      }
    }
    return false;
  }
  void open_or_resume() {
    scan=open_scan();
    if (!checkpoint) return;
    try { if (resume_audio()) return; }
    catch (const Error &e) { if (e.code=="interrupted") throw; }
    decoded={};
    scan=open_scan();
  }

  void step(std::size_t count) {
    if (complete) return;
    check_preview_interrupt();
    // Decode timestamps/skip metadata from the original codec clock. An
    // empty selection avoids converting or retaining PCM for the index.
    if (!scan) open_or_resume();
    bool more;
    try { more=scan->scan_index(count,check_preview_interrupt); }
    catch (...) { append_decoded(); throw; }
    append_decoded();
    if (more) return;
    if (replayed<checkpoint) throw Error("media_error","/audio_stream","decoder ended before its saved audio checkpoint");
    complete=true;
    scan.reset();
    if (store_preview_audio_index(source,stream,audio,true)) index_event("audio","saved",source,audio.frames.size());
    check_ranges();
  }
};
PreviewAudioIndex::PreviewAudioIndex(const MediaInfo &source,int stream):state_(std::make_unique<State>(source,stream)) {}
PreviewAudioIndex::~PreviewAudioIndex() { save(); }
void PreviewAudioIndex::expect(Rational begin,Rational end) {
  auto &s=*state_;
  s.ranges.push_back({begin,end});
  if (s.complete) s.check_ranges();
}
const AudioIndex &PreviewAudioIndex::index() const { return state_->audio; }
std::unique_lock<std::timed_mutex> PreviewAudioIndex::through(Rational time) {
  auto &s=*state_;
  auto lock=foreground_lock(s.mutex);
  while (!s.complete && (!s.has_samples || s.end<time)) s.step(16);
  return lock;
}
bool PreviewAudioIndex::step() {
  auto &s=*state_;
  std::lock_guard lock(s.mutex);
  s.step(64);
  return !s.complete;
}
void PreviewAudioIndex::save() noexcept {
  auto &s=*state_;
  try {
    std::lock_guard lock(s.mutex);
    if (!s.complete && s.saved<s.audio.frames.size() && store_preview_audio_index(s.source,s.stream,s.audio,false)) {
      s.saved=s.audio.frames.size();
      index_event("audio","checkpoint saved",s.source,s.saved);
    }
  } catch (...) {} // Cache is disposable, including on source replacement.
}

PreviewIndexWorker::~PreviewIndexWorker() { stop(); }
void PreviewIndexWorker::stop() {
  worker_.request_stop();
  if (worker_.joinable()) worker_.join();
}
void PreviewIndexWorker::check() const {
  std::lock_guard lock(mutex_);
  if (error_) std::rethrow_exception(error_);
}
void PreviewIndexWorker::start(const Project &project) {
  stop();
  {
    std::lock_guard lock(mutex_);
    error_=nullptr;
  }
  std::vector<std::shared_ptr<PreviewVideoIndex>> videos;
  std::vector<std::shared_ptr<PreviewAudioIndex>> audios;
  for (const auto &clip:project.clips) {
    if (clip.preview_video && std::find(videos.begin(),videos.end(),clip.preview_video)==videos.end())
      videos.push_back(clip.preview_video);
    if (clip.preview_audio && std::find(audios.begin(),audios.end(),clip.preview_audio)==audios.end())
      audios.push_back(clip.preview_audio);
  }
  if (videos.empty() && audios.empty()) return;
  worker_=std::jthread([this,videos=std::move(videos),audios=std::move(audios)](std::stop_token stop) mutable {
    background_stop=stop;
    try {
      while ((!videos.empty() || !audios.empty()) && !preview_interrupted()) {
        std::erase_if(videos,[](const auto &index) { return !index->step(); });
        std::erase_if(audios,[](const auto &index) { return !index->step(); });
        std::this_thread::yield();
      }
    } catch (...) {
      if (!preview_interrupted()) {
        std::lock_guard lock(mutex_);
        error_=std::current_exception();
      }
    }
    for (const auto &index:videos) if (index) index->save();
    for (const auto &index:audios) if (index) index->save();
  });
}
}
