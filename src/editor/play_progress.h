#pragma once
#include "../engine/work_observer.h"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace freej_edit {

// Interactive startup only. The worker reads reporting state, never player or
// decoder state; destruction wakes and joins it before state is released.
class PlayProgress : public freej_engine::WorkObserver {
  using Clock=std::chrono::steady_clock;
  struct Advance {
    Clock::time_point at;
    std::string phase,unit;
    std::uint64_t count;
  };
  struct Operation {
    std::string phase,unit,context,location,note;
    int stream=-1;
    Clock::time_point began=Clock::now(),last_line{};
    std::uint64_t parent=0,count=0,high_water=0;
    std::optional<std::uint64_t> total;
    std::optional<double> source_time;
    std::optional<Advance> last;
    bool contradicted=false;
  };
  std::mutex mutex_;
  std::condition_variable changed_;
  std::map<std::uint64_t,Operation> operations_;
  std::uint64_t next_=0;
  Clock::time_point startup_=Clock::now();
  const bool terminal_=::isatty(STDERR_FILENO);
  bool in_place_=false;
  bool enabled_=true,stopping_=false,presented_=false,reload_=false;
  std::thread worker_;
  std::map<std::filesystem::path,std::string> names_;
  freej_engine::WorkObserver::Binding binding_{this};
  struct StderrLock {
    StderrLock() { ::flockfile(stderr); }
    ~StderrLock() { ::funlockfile(stderr); }
  };

  void end_line() {
    if (in_place_) { std::fputc('\n',stderr); in_place_=false; }
  }
  void line(Operation &op,const char *state,bool update=false) {
    const auto now=Clock::now();
    const auto interval=terminal_ ? std::chrono::milliseconds(250) : std::chrono::milliseconds(1000);
    if (update && now-op.last_line<interval) return;
    StderrLock output;
    if (in_place_ || (update && terminal_)) std::fputs("\r\033[2K",stderr);
    std::fprintf(stderr,"Startup: %s | %s | elapsed %.1fs",op.phase.c_str(),state,
        std::chrono::duration<double>(now-op.began).count());
    if (!op.unit.empty()) {
      std::fprintf(stderr," | %llu",(unsigned long long)op.count);
      if (op.total) std::fprintf(stderr,"/%llu",(unsigned long long)*op.total);
      std::fprintf(stderr," %s",op.unit.c_str());
      if (op.source_time) std::fprintf(stderr," | source %.3fs",*op.source_time);
      if (op.contradicted) std::fputs(" | total unavailable",stderr);
      if (terminal_ && op.total && *op.total) {
        const auto fraction=static_cast<long double>(op.count)/ *op.total;
        const auto filled=static_cast<unsigned>(fraction*20);
        std::fputs(" | [",stderr);
        for (unsigned i=0;i<20;++i) std::fputc(i<filled ? '#' : '-',stderr);
        std::fprintf(stderr,"] %.0Lf%%",fraction*100);
      }
    }
    std::fprintf(stderr," | startup elapsed %.1fs",std::chrono::duration<double>(now-startup_).count());
    if (op.stream>=0) std::fprintf(stderr," | stream %d",op.stream);
    if (!op.context.empty()) std::fprintf(stderr," | %s",op.context.c_str());
    if (!op.note.empty()) std::fprintf(stderr," | %s",op.note.c_str());
    if (op.last) std::fprintf(stderr," | last advance %.1fs ago: %s, %llu %s | advance monotonic %.3fs",
        std::chrono::duration<double>(now-op.last->at).count(),op.last->phase.c_str(),
        (unsigned long long)op.last->count,op.last->unit.c_str(),
        std::chrono::duration<double>(op.last->at.time_since_epoch()).count());
    else std::fputs(" | last advance none yet",stderr);
    in_place_=update && terminal_;
    if (!in_place_) std::fputc('\n',stderr);
    op.last_line=now; std::fflush(stderr);
  }
  void leaves(const char *state,bool update=false) {
    for (auto &[id,op]:operations_) {
      bool child=false;
      for (const auto &[other,value]:operations_) if (other!=id && value.parent==id) { child=true; break; }
      if (!child) line(op,state,update);
    }
  }
  std::uint64_t begin(const std::string &label,const std::filesystem::path &path,int stream,std::uint64_t parent) override {
    std::lock_guard lock(mutex_);
    if (!enabled_) return 0;
    Operation op;
    op.parent=operations_.count(parent) ? parent : 0;
    op.location=path.empty() ? operations_.at(op.parent).location : " | "+name(path);
    op.stream=stream>=0 ? stream : operations_.at(op.parent).stream;
    op.phase=clean(label)+op.location;
    op.context=label.starts_with("request revision ") ? label : operations_.at(op.parent).context;
    // Phase changes and heartbeats never count as work.
    op.last=operations_.at(op.parent).last;
    auto id=++next_;
    auto &stored=operations_.emplace(id,std::move(op)).first->second;
    line(stored,"starting");
    return id;
  }
  void end(std::uint64_t id,bool failed) override {
    std::lock_guard lock(mutex_);
    auto found=operations_.find(id);
    if (found==operations_.end()) return;
    auto &op=found->second;
    if (!failed && op.total && op.count!=*op.total) { op.total.reset(); op.contradicted=true; }
    if (enabled_) line(op,failed ? "failed" : "done");
    if (auto parent=operations_.find(op.parent);parent!=operations_.end() && op.last &&
        (!parent->second.last || parent->second.last->at<op.last->at)) parent->second.last=op.last;
    operations_.erase(found);
  }
  void units(std::uint64_t id,const std::string &unit,std::optional<std::uint64_t> total) override {
    std::lock_guard lock(mutex_);
    if (auto found=operations_.find(id);found!=operations_.end()) {
      found->second.unit=clean(unit); found->second.total=total;
    }
  }
  void advance(std::uint64_t id,std::uint64_t count,std::optional<double> source_time) override {
    std::lock_guard lock(mutex_);
    auto found=operations_.find(id);
    if (!enabled_ || found==operations_.end()) return;
    auto &op=found->second;
    if (count>op.high_water) { op.high_water=count; op.last=Advance{Clock::now(),op.phase,op.unit,count}; }
    op.count=count; op.source_time=source_time;
    if (op.total && count>*op.total) { op.total.reset(); op.contradicted=true; }
    line(op,"working",true);
  }
  void diagnostic(std::uint64_t id,const std::string &message) override {
    std::lock_guard lock(mutex_);
    if (const auto found=operations_.find(id);enabled_ && found!=operations_.end()) {
      found->second.note=clean(message); line(found->second,"diagnostic");
    }
  }
  void baseline(std::uint64_t id,std::uint64_t count) override {
    std::lock_guard lock(mutex_);
    if (const auto found=operations_.find(id);found!=operations_.end()) {
      found->second.count=count;
      if (count>found->second.high_water) found->second.high_water=count;
    }
  }
public:
  using Phase=freej_engine::WorkObserver::Phase;
  inline static thread_local PlayProgress *active=nullptr;
  explicit PlayProgress(const std::string &phase) {
    operations_[0].phase=phase; line(operations_.at(0),"starting");
    worker_=std::thread([this] {
      std::unique_lock lock(mutex_);
      while (!stopping_) {
        if (!enabled_) changed_.wait(lock,[this] { return stopping_ || enabled_; });
        if (stopping_) break;
        if (changed_.wait_for(lock,std::chrono::seconds(1))==std::cv_status::timeout && enabled_)
          leaves("working",true);
      }
    });
    active=this;
  }
  ~PlayProgress() {
    active=nullptr;
    { std::lock_guard lock(mutex_);
      if (enabled_) leaves(std::uncaught_exceptions() ? "failed" : "finished without presentation");
      end_line(); stopping_=true;
    }
    changed_.notify_all(); worker_.join();
  }
  static std::string clean(std::string value) {
    for (auto &c:value) if (static_cast<unsigned char>(c)<32 || c==127) c='?';
    return value;
  }
  void remember(const std::filesystem::path &opened,const std::filesystem::path &original) {
    std::lock_guard lock(mutex_);
    names_[opened]=clean(original.filename().string());
  }
  std::string name(const std::filesystem::path &path) const {
    if (const auto found=names_.find(path);found!=names_.end()) return found->second;
    return clean(path.filename().string());
  }
  void event(const std::string &message) {
    std::lock_guard lock(mutex_);
    if (!enabled_) return;
    StderrLock output;
    end_line(); std::fprintf(stderr,"Startup: %s\n",message.c_str()); std::fflush(stderr);
  }
  void reload() {
    std::lock_guard lock(mutex_);
    enabled_=true; reload_=true; startup_=Clock::now();
    operations_.clear(); operations_[0].phase="loading reload";
    line(operations_.at(0),"starting"); changed_.notify_all();
  }
  void failed() {
    std::lock_guard lock(mutex_);
    if (enabled_) leaves("failed");
    enabled_=false; reload_=false; changed_.notify_all();
  }
  void presented() {
    std::lock_guard lock(mutex_);
    if (presented_ && !reload_) return;
    StderrLock output;
    end_line(); std::fprintf(stderr,"Startup: %s picture presented\n",reload_ ? "reload" : "first");
    std::fflush(stderr);
    presented_=true; reload_=false; enabled_=false; changed_.notify_all();
  }
};
}
