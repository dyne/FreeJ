#pragma once

#include "video_index.h"
#include "../engine/interrupt_signal.h"
#include <mutex>
#include <thread>

namespace freej_edit {

bool preview_interrupted();
void check_preview_interrupt();

class PreviewVideoIndex {
public:
  PreviewVideoIndex(const MediaInfo &source,int stream,std::vector<FrameStamp> retained);
  ~PreviewVideoIndex();
  void expect(Rational begin,Rational end);
  std::unique_lock<std::timed_mutex> through(Rational time);
  std::unique_lock<std::timed_mutex> through_frame(std::size_t frame);
  const std::vector<FrameStamp> &frames() const;
  VideoIndex completed();
  std::vector<FrameStamp> checkpoint();
  bool step();
  void save() noexcept;
private:
  struct State;
  std::unique_ptr<State> state_;
};

class PreviewAudioIndex {
public:
  PreviewAudioIndex(const MediaInfo &source,int stream);
  ~PreviewAudioIndex();
  void expect(Rational begin,Rational end);
  std::unique_lock<std::timed_mutex> through(Rational time);
  const AudioIndex &index() const;
  bool step();
  void save() noexcept;
private:
  struct State;
  std::unique_ptr<State> state_;
};

class PreviewInterrupt {
public:
  PreviewInterrupt()=default;
  ~PreviewInterrupt();
  void watch_window();
  int exit_status() const;
  PreviewInterrupt(const PreviewInterrupt &)=delete;
  PreviewInterrupt &operator=(const PreviewInterrupt &)=delete;
private:
  freej_engine::InterruptSignal signal_;
};

struct Project;
class PreviewIndexWorker {
public:
  PreviewIndexWorker()=default;
  ~PreviewIndexWorker();
  void start(const Project &project);
  void check() const;
  void stop();
private:
  std::jthread worker_;
  mutable std::mutex mutex_;
  std::exception_ptr error_;
};
}
