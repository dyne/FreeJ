#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>

namespace freej_edit {

// Interactive startup only. The worker reads reporting state, never player or
// decoder state; destruction wakes and joins it before any state is released.
class PlayProgress {
  using Clock=std::chrono::steady_clock;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::string phase_;
  Clock::time_point began_=Clock::now();
  Clock::time_point last_update_{};
  struct WorkState {
    std::string unit;
    std::uint64_t count=0;
    std::optional<std::uint64_t> total;
    std::optional<double> source_time;
    bool contradicted=false;
  } work_;
  const bool terminal_=::isatty(STDERR_FILENO);
  bool in_place_=false;
  bool enabled_=true,stopping_=false,presented_=false,reload_=false;
  std::thread worker_;
  std::map<std::filesystem::path,std::string> names_;

  void end_line() {
    if (in_place_) { std::fputc('\n',stderr); in_place_=false; }
  }
  void line(const char *state,bool update=false) {
    const auto now=Clock::now();
    const auto interval=terminal_ ? std::chrono::milliseconds(250) : std::chrono::milliseconds(1000);
    if (update && now-last_update_<interval) return;
    if (in_place_ || (update && terminal_)) std::fputs("\r\033[2K",stderr);
    std::fprintf(stderr,"Startup: %s | %s | elapsed %.1fs",phase_.c_str(),state,
        std::chrono::duration<double>(now-began_).count());
    if (!work_.unit.empty()) {
      std::fprintf(stderr," | %llu",(unsigned long long)work_.count);
      if (work_.total) std::fprintf(stderr,"/%llu",(unsigned long long)*work_.total);
      std::fprintf(stderr," %s",work_.unit.c_str());
      if (work_.source_time) std::fprintf(stderr," | source %.3fs",*work_.source_time);
      if (work_.contradicted) std::fputs(" | total unavailable",stderr);
      if (terminal_ && work_.total && *work_.total) {
        const auto fraction=static_cast<long double>(work_.count)/ *work_.total;
        const auto filled=static_cast<unsigned>(fraction*20);
        std::fputs(" | [",stderr);
        for (unsigned i=0;i<20;++i) std::fputc(i<filled ? '#' : '-',stderr);
        std::fprintf(stderr,"] %.0Lf%%",fraction*100);
      }
    }
    in_place_=update && terminal_;
    if (!in_place_) std::fputc('\n',stderr);
    last_update_=now;
    std::fflush(stderr);
  }
public:
  inline static thread_local PlayProgress *active=nullptr;
  explicit PlayProgress(const std::string &phase):phase_(phase) {
    line("starting");
    worker_=std::thread([this] {
      std::unique_lock lock(mutex_);
      while (!stopping_) {
        if (!enabled_) changed_.wait(lock,[this] { return stopping_ || enabled_; });
        if (stopping_) break;
        if (changed_.wait_for(lock,std::chrono::seconds(1))==std::cv_status::timeout && enabled_)
          line("working",true);
      }
    });
    active=this;
  }
  ~PlayProgress() {
    active=nullptr;
    { std::lock_guard lock(mutex_);
      if (enabled_) line(std::uncaught_exceptions() ? "failed" : "finished without presentation");
      end_line();
      stopping_=true;
    }
    changed_.notify_all();
    worker_.join();
  }
  static std::string clean(std::string value) {
    for (auto &c:value) if (static_cast<unsigned char>(c)<32 || c==127) c='?';
    return value;
  }
  void remember(const std::filesystem::path &opened,const std::filesystem::path &original) {
    names_[opened]=clean(original.filename().string());
  }
  std::string name(const std::filesystem::path &path) const {
    if (const auto found=names_.find(path);found!=names_.end()) return found->second;
    return clean(path.filename().string());
  }
  void event(const std::string &message) {
    std::lock_guard lock(mutex_);
    if (!enabled_) return;
    end_line();
    std::fprintf(stderr,"Startup: %s\n",message.c_str());
    std::fflush(stderr);
  }
  void reload() {
    std::lock_guard lock(mutex_);
    enabled_=true; reload_=true; phase_="loading reload"; began_=Clock::now(); work_={};
    line("starting"); changed_.notify_all();
  }
  void failed() {
    std::lock_guard lock(mutex_);
    if (enabled_) line("failed");
    enabled_=false; reload_=false; changed_.notify_all();
  }
  void presented() {
    std::lock_guard lock(mutex_);
    if (presented_ && !reload_) return;
    end_line();
    std::fprintf(stderr,"Startup: %s picture presented\n",reload_ ? "reload" : "first");
    std::fflush(stderr);
    presented_=true; reload_=false; enabled_=false; changed_.notify_all();
  }
  class Phase {
    PlayProgress *owner_;
    std::string previous_;
    Clock::time_point previous_begin_;
    WorkState previous_work_;
    int exceptions_=std::uncaught_exceptions();
  public:
    explicit Phase(const std::string &label,const std::filesystem::path &path={}) :owner_(active) {
      if (!owner_) return;
      std::lock_guard lock(owner_->mutex_);
      if (!owner_->enabled_) { owner_=nullptr; return; }
      previous_=owner_->phase_; previous_begin_=owner_->began_;
      previous_work_=std::move(owner_->work_); owner_->work_={};
      owner_->phase_=label+(path.empty() ? "" : " | "+owner_->name(path));
      owner_->began_=Clock::now(); owner_->line("starting"); owner_->changed_.notify_all();
    }
    void finish() {
      if (!owner_) return;
      std::lock_guard lock(owner_->mutex_);
      const bool failed=std::uncaught_exceptions()>exceptions_;
      if (!failed && owner_->work_.total && owner_->work_.count!=*owner_->work_.total) {
        owner_->work_.total.reset(); owner_->work_.contradicted=true;
      }
      if (owner_->enabled_) owner_->line(failed ? "failed" : "done");
      owner_->phase_=std::move(previous_); owner_->began_=previous_begin_;
      owner_->work_=std::move(previous_work_);
      owner_->changed_.notify_all();
      owner_=nullptr;
    }
    ~Phase() { finish(); }
    Phase(const Phase &)=delete;
    Phase &operator=(const Phase &)=delete;
    void work(const std::string &unit,std::optional<std::uint64_t> total) {
      if (!owner_) return;
      std::lock_guard lock(owner_->mutex_);
      owner_->work_.unit=unit; owner_->work_.total=total;
    }
    void update(std::uint64_t count,std::optional<double> source_time=std::nullopt) {
      if (!owner_) return;
      std::lock_guard lock(owner_->mutex_);
      if (!owner_->enabled_) return;
      auto &work=owner_->work_;
      work.count=count; work.source_time=source_time;
      if (work.total && count>*work.total) { work.total.reset(); work.contradicted=true; }
      owner_->line("working",true);
    }
  };
};
}
