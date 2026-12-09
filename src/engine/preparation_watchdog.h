#pragma once
#include "work_observer.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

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
        std::vector<std::uint64_t> unfinished;
        if (output_) for (const auto &[id,op]:operations_) if (leaf(id))
          unfinished.push_back(op.forwarded);
        lock.unlock();
        for (auto id:unfinished) output_->diagnostic(id,"cancellation requested; settling admitted work"+budget());
        lock.lock();
      }
      if (!cancellation_.stop_requested() && !expired_.load(std::memory_order_relaxed)) {
        for (const auto &[id,op]:operations_) if (leaf(id) && now-op.advanced>=budget_) {
          const auto stalled=op.forwarded;
          expired_.store(true,std::memory_order_release); detected_=now;
          // A stop callback may report progress. Deliver the stop without the
          // observation lock and before sending any optional diagnostics.
          lock.unlock();
          cancellation_.request_stop();
          if (output_) output_->diagnostic(stalled,"composition preparation deadline exceeded; stall detected; settling admitted work"+budget());
          lock.lock();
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
    std::unique_lock lock(mutex_);
    if (!operations_.count(parent)) parent=0;
    const auto &ancestor=operations_.at(parent);
    const auto forwarded=ancestor.forwarded;
    const auto id=++next_;
    operations_[id]={parent,forwarded,0,ancestor.advanced};
    if (output_) {
      lock.unlock();
      const auto child=output_->begin(label,path,stream,forwarded);
      lock.lock();
      operations_.at(id).forwarded=child;
    }
    return id;
  }
  void end(std::uint64_t id,bool failed) override {
    std::unique_lock lock(mutex_);
    const auto found=operations_.find(id);
    if (found==operations_.end()) return;
    const auto forwarded=found->second.forwarded;
    operations_.erase(found);
    lock.unlock();
    if (output_) output_->end(forwarded,failed);
  }
  void units(std::uint64_t id,const std::string &unit,std::optional<std::uint64_t> total) override {
    std::unique_lock lock(mutex_);
    const auto found=operations_.find(id);
    if (!output_ || found==operations_.end()) return;
    const auto forwarded=found->second.forwarded;
    lock.unlock();
    output_->units(forwarded,unit,total);
  }
  void advance(std::uint64_t id,std::uint64_t count,std::optional<double> source_time) override {
    std::unique_lock lock(mutex_);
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
    const auto forwarded=found->second.forwarded;
    lock.unlock();
    if (output_) output_->advance(forwarded,count,source_time);
  }
  void baseline(std::uint64_t id,std::uint64_t count) override {
    std::unique_lock lock(mutex_);
    if (const auto found=operations_.find(id);found!=operations_.end()) {
      if (count>found->second.high_water) found->second.high_water=count;
      const auto forwarded=found->second.forwarded;
      lock.unlock();
      if (output_) output_->baseline(forwarded,count);
    }
  }
};
}
