#pragma once
#include <cstdint>
#include <exception>
#include <filesystem>
#include <optional>
#include <string>

namespace freej_engine {
// Optional observation of actual work; no cancellation or publication policy.
// Bindings borrow an observer. All bound workers join before its destruction.
class WorkObserver {
public:
  virtual std::uint64_t begin(const std::string &,const std::filesystem::path &,int,std::uint64_t)=0;
  virtual void end(std::uint64_t,bool)=0;
  virtual void units(std::uint64_t,const std::string &,std::optional<std::uint64_t>)=0;
  virtual void advance(std::uint64_t,std::uint64_t,std::optional<double>)=0;
  virtual void diagnostic(std::uint64_t,const std::string &) {}
  // Display a retained counter without claiming new work or renewing a timer.
  virtual void baseline(std::uint64_t,std::uint64_t) {}
  virtual ~WorkObserver()=default;
  inline static thread_local WorkObserver *active=nullptr;
  inline static thread_local std::uint64_t operation=0;
  class Binding {
    WorkObserver *previous_=active;
    std::uint64_t previous_operation_=operation;
  public:
    explicit Binding(WorkObserver *observer,std::uint64_t parent=0) { active=observer; operation=parent; }
    ~Binding() { active=previous_; operation=previous_operation_; }
    Binding(const Binding &)=delete;
    Binding &operator=(const Binding &)=delete;
  };
  class Phase {
    WorkObserver *owner_=active;
    std::uint64_t id_=0,parent_=operation;
    int exceptions_=std::uncaught_exceptions();
  public:
    explicit Phase(const std::string &label,const std::filesystem::path &path={},int stream=-1) {
      if (owner_) id_=owner_->begin(label,path,stream,parent_);
      if (id_) operation=id_;
    }
    ~Phase() { finish(); }
    Phase(const Phase &)=delete;
    Phase &operator=(const Phase &)=delete;
    void finish() {
      if (!id_) return;
      owner_->end(id_,std::uncaught_exceptions()>exceptions_);
      if (operation==id_) operation=parent_;
      id_=0;
    }
    void work(const std::string &unit,std::optional<std::uint64_t> total) {
      if (id_) owner_->units(id_,unit,total);
    }
    void update(std::uint64_t count,std::optional<double> source_time=std::nullopt) {
      if (id_) owner_->advance(id_,count,source_time);
    }
    void baseline(std::uint64_t count) { if (id_) owner_->baseline(id_,count); }
  };
};
}
