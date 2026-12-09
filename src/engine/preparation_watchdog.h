#pragma once
#include "work_observer.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <stop_token>
#include <thread>

namespace freej_engine {
// Interactive policy adapter. Every unfinished branch has its own forward-work
// clock. Children inherit it; only higher real counts renew their ancestors.
// Neither a new phase nor progress in a sibling branch renews an existing leaf.
class PreparationWatchdog final : public WorkObserver {
  using Clock=std::chrono::steady_clock;
  struct Operation {
    std::uint64_t parent=0,forwarded=0,high_water=0;
    Clock::time_point advanced;
  };
  WorkObserver *output_;
  const std::uint64_t parent_;
  const std::chrono::milliseconds budget_;
  std::stop_source cancellation_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::map<std::uint64_t,Operation> operations_;
  std::uint64_t next_=0;
  std::atomic<bool> expired_{false};
  bool stopping_=false,cancellation_reported_=false;
  std::optional<Clock::time_point> detected_;
  Binding binding_{this};
  std::thread watcher_;

  bool leaf(std::uint64_t id) const {
    for (const auto &[other,op]:operations_) if (other!=id && op.parent==id) return false;
    return true;
  }
  std::string budget() const { return " | configured budget "+std::to_string(budget_.count())+"ms"; }
  void watch() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
      const auto now=Clock::now();
      if (cancellation_.stop_requested() && !cancellation_reported_) {
        cancellation_reported_=true;
        if (!detected_) detected_=now;
        if (output_) for (const auto &[id,op]:operations_) if (leaf(id))
          output_->diagnostic(op.forwarded,"cancellation requested; settling admitted work"+budget());
      }
      if (!cancellation_.stop_requested() && !expired_.load(std::memory_order_relaxed)) {
        for (const auto &[id,op]:operations_) if (leaf(id) && now-op.advanced>=budget_) {
          expired_.store(true,std::memory_order_release); detected_=now;
          if (output_) output_->diagnostic(op.forwarded,"composition preparation deadline exceeded; stall detected; settling admitted work"+budget());
          // A stop callback may itself call an observer. Never request it while
          // holding the observation mutex. The expired flag is already visible.
          lock.unlock(); cancellation_.request_stop(); lock.lock();
          break;
        }
      }
      changed_.wait_for(lock,std::chrono::milliseconds(5),[&] { return stopping_; });
    }
  }
public:
  PreparationWatchdog(WorkObserver *output,std::uint64_t parent,std::chrono::milliseconds budget,std::stop_source cancellation)
      :output_(output),parent_(parent),budget_(budget),cancellation_(std::move(cancellation)) {
    operations_[0]={0,parent,0,Clock::now()};
    watcher_=std::thread([this] { watch(); });
  }
  ~PreparationWatchdog() override {
    { std::lock_guard lock(mutex_); stopping_=true; }
    changed_.notify_all(); watcher_.join();
    if (output_ && detected_) output_->diagnostic(parent_,"preparation settled "+
        std::to_string(std::chrono::duration<double,std::milli>(Clock::now()-*detected_).count())+
        "ms after cancellation/stall observation"+budget());
  }
  bool expired() const { return expired_.load(std::memory_order_acquire); }
  std::uint64_t begin(const std::string &label,const std::filesystem::path &path,int stream,std::uint64_t parent) override {
    std::lock_guard lock(mutex_);
    if (!operations_.count(parent)) parent=0;
    const auto &ancestor=operations_.at(parent);
    const auto forwarded=output_ ? output_->begin(label,path,stream,ancestor.forwarded):0;
    const auto id=++next_;
    operations_[id]={parent,forwarded,0,ancestor.advanced};
    return id;
  }
  void end(std::uint64_t id,bool failed) override {
    std::lock_guard lock(mutex_);
    const auto found=operations_.find(id);
    if (found==operations_.end()) return;
    if (output_) output_->end(found->second.forwarded,failed);
    operations_.erase(found);
  }
  void units(std::uint64_t id,const std::string &unit,std::optional<std::uint64_t> total) override {
    std::lock_guard lock(mutex_);
    if (const auto found=operations_.find(id);found!=operations_.end() && output_)
      output_->units(found->second.forwarded,unit,total);
  }
  void advance(std::uint64_t id,std::uint64_t count,std::optional<double> source_time) override {
    std::lock_guard lock(mutex_);
    auto found=operations_.find(id);
    if (found==operations_.end()) return;
    if (count>found->second.high_water && !expired()) {
      found->second.high_water=count;
      const auto now=Clock::now();
      for (auto cursor=id;;) {
        auto &op=operations_.at(cursor); op.advanced=now;
        if (!cursor) break;
        cursor=op.parent;
      }
    }
    if (output_) output_->advance(found->second.forwarded,count,source_time);
  }
  void baseline(std::uint64_t id,std::uint64_t count) override {
    std::lock_guard lock(mutex_);
    if (const auto found=operations_.find(id);found!=operations_.end()) {
      if (count>found->second.high_water) found->second.high_water=count;
      if (output_) output_->baseline(found->second.forwarded,count);
    }
  }
};
}
