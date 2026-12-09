#include "composition_tick.h"
#include "work_observer.h"
#include "preparation_watchdog.h"
#include <algorithm>
#include <atomic>
#include <limits>
#include <thread>

namespace freej_engine {
namespace {
// Aliasing leases retain both immutable storage and the request admission.
// Copying just a view's FrameLease therefore cannot bypass consumer bounds.
struct TaggedPicture {
  FrameLease storage;
  std::shared_ptr<const CompositionRequest> identity;
};
FrameLease tagged(FrameLease storage,const std::shared_ptr<const CompositionRequest> &identity) {
  auto owner=std::make_shared<TaggedPicture>(TaggedPicture{std::move(storage),identity});
  const auto *picture=owner->storage.get();
  return FrameLease(std::move(owner),picture);
}
bool private_completion(const CompletedComposition &completed) {
  std::size_t identities=1;
  for (const auto &part:completed.contributions) if (part.picture) {
    ++identities; if (part.picture.use_count()!=1) return false;
  }
  for (const auto &view:completed.views) { ++identities; if (view.use_count()!=1) return false; }
  return completed.identity.use_count()==long(identities);
}
}
bool Preparation::cancelled() const {
  return stop.stop_requested() || (stalled ? stalled() : std::chrono::steady_clock::now()>=deadline) || (interrupted && interrupted());
}
void Preparation::checkpoint() const {
  if (stalled && stalled())
    throw CompositionFailure(CompositionError::deadline,"composition preparation deadline exceeded");
  if (stop.stop_requested() || (interrupted && interrupted()))
    throw CompositionFailure(CompositionError::cancelled,"composition cancelled");
  if (!stalled && std::chrono::steady_clock::now()>=deadline)
    throw CompositionFailure(CompositionError::deadline,"composition preparation deadline exceeded");
}
CompositionClock::CompositionClock(std::vector<std::shared_ptr<CompositionSource>> sources,
                                 std::vector<CompositionView> views,CompositionOptions options)
  : sources_(std::move(sources)), views_(std::move(views)),options_(std::move(options)) {
  if (!options_.workers || options_.workers>64 || !options_.retained_ticks || options_.timeout.count()<=0)
    throw std::invalid_argument("invalid composition queue/worker limits");
  for (std::size_t i=0;i<sources_.size();++i) {
    if (!sources_[i]) throw std::invalid_argument("null composition source");
    for (std::size_t j=0;j<i;++j) if (sources_[j]==sources_[i])
      throw std::invalid_argument("reuse a source index instead of duplicating its instance");
  }
  for (const auto &view:views_) {
    if (!view.width || !view.height) throw std::invalid_argument("empty composition view");
    for (auto source:view.sources) if (source>=sources_.size()) throw std::invalid_argument("unknown composition source");
  }
}
void CompositionClock::cancel() {
  std::lock_guard lock(control_);
  ++cancellation_generation_;
  cancellation_.request_stop();
}

bool CompositionClock::requires_sequential_frames() const {
  return std::any_of(sources_.begin(),sources_.end(),[](const auto &source) { return source->stateful(); });
}

CompositionLease CompositionClock::evaluate(const CompositionRequest &request) {
  const auto admitted_generation=cancellation_generation_.load();
  // One admitted request and no pending request queue. Busy callers receive
  // backpressure instead of accumulating captured media or waiting on locks.
  std::unique_lock evaluation(evaluation_,std::try_to_lock);
  if (!evaluation.owns_lock()) throw CompositionFailure(CompositionError::busy,"composition already preparing a request");
  if (request.frame<0 || request.begin<Rational() || !(request.begin<request.end) ||
      request.first_sample<0 || request.end_sample<request.first_sample)
    throw std::invalid_argument("invalid composition interval");
  if (completed_ && completed_->request==request && !damaged_) return completed_;
  retained_.erase(std::remove_if(retained_.begin(),retained_.end(),[](const auto &lease) { return lease.expired(); }),retained_.end());
  auto live=retained_.size();
  if (completed_ && completed_.use_count()==1 && private_completion(*completed_)) --live;
  if (live>=options_.retained_ticks) throw CompositionFailure(CompositionError::capacity,"composition consumer lease capacity exhausted");
  WorkObserver::Phase request_progress("request revision "+std::to_string(request.revision)+
      " epoch "+std::to_string(request.epoch)+" frame "+std::to_string(request.frame));
  Preparation preparation;
  std::stop_source request_cancellation;
  std::unique_ptr<PreparationWatchdog> watchdog;
  {
    std::lock_guard lock(control_);
    cancellation_=std::stop_source();
    if (admitted_generation!=cancellation_generation_.load()) cancellation_.request_stop();
    preparation={cancellation_.get_token(),std::chrono::steady_clock::now()+options_.timeout,options_.interrupted};
    request_cancellation=cancellation_;
  }
  if (options_.stall_watchdog) {
    watchdog=std::make_unique<PreparationWatchdog>(WorkObserver::active,WorkObserver::operation,options_.timeout,request_cancellation);
    preparation.stalled=[&] { return watchdog->expired(); };
  }
  auto *observer=WorkObserver::active;
  const auto operation=WorkObserver::operation;
  preparation.checkpoint();
  auto next=std::make_shared<CompletedComposition>(); next->request=request;
  next->identity=std::make_shared<const CompositionRequest>(request);
  next->contributions.resize(sources_.size());
  std::vector<FrameLease> storage(sources_.size());
  std::vector<std::size_t> active;
  for (const auto &view:views_) for (auto source:view.sources)
    if (std::find(active.begin(),active.end(),source)==active.end()) active.push_back(source);
  const bool sequential=previous_ && previous_->revision==request.revision && previous_->epoch==request.epoch &&
      request.frame>0 && previous_->frame==request.frame-1 && previous_->end==request.begin &&
      previous_->end_sample==request.first_sample;
  const bool replay=damaged_ || !sequential;
  damaged_=true;
  try {
    for (auto index:active) {
      preparation.checkpoint();
      auto &contribution=next->contributions[index];
      contribution.request=request;
      WorkObserver::Phase resolving("resolving source "+std::to_string(index));
      contribution.snapshot=sources_[index]->resolve(request);
      resolving.work("resolved sources",1); resolving.update(1);
    }
    std::atomic<std::size_t> cursor{0};
    std::exception_ptr error;
    std::mutex errors;
    auto prepare_one=[&](std::size_t index) {
      WorkObserver::Phase source_progress("source "+std::to_string(index));
      auto &source=*sources_[index]; auto &contribution=next->contributions[index];
      preparation.checkpoint();
      if (replay) {
        WorkObserver::Phase resetting("resetting source "+std::to_string(index));
        source.reset(preparation);
        resetting.work("resets",1); resetting.update(1);
      }
      if (source.stateful() && replay) {
        WorkObserver::Phase replaying("replaying source "+std::to_string(index));
        replaying.work("replay steps",request.frame);
        if (request.frame>options_.replay_limit || (request.frame && !options_.request_at))
          throw CompositionFailure(CompositionError::source,"stateful random access requires a bounded rational replay clock");
        for (std::int64_t n=0;n<request.frame;++n) {
          preparation.checkpoint();
          auto historical=options_.request_at(n,request);
          if (historical.frame!=n || historical.revision!=request.revision || historical.epoch!=request.epoch)
            throw CompositionFailure(CompositionError::source,"replay clock returned a different timeline identity");
          auto snapshot=source.resolve(historical);
          if (snapshot.availability!=SourceSnapshot::Availability::ready)
            throw CompositionFailure(CompositionError::source,"stateful replay encountered missing input");
          source.prepare(historical,snapshot,preparation);
          source.audio(historical,snapshot,preparation);
          replaying.update(n+1);
        }
      }
      if (contribution.snapshot.availability!=SourceSnapshot::Availability::ready) {
        auto policy=source.missing(contribution.snapshot.availability);
        if (policy==MissingPicture::hold && completed_ && !replay)
          contribution.picture=holds_[index];
        else if (policy==MissingPicture::transparent) {
          const auto &view=*std::find_if(views_.begin(),views_.end(),[&](const auto &v) {
            return std::find(v.sources.begin(),v.sources.end(),index)!=v.sources.end(); });
          auto empty=std::make_shared<Frame>();
          empty->layout={view.width,view.height,std::size_t(view.width)*4,FrameFormat::rgba32};
          empty->pixels.resize(std::size_t(view.width)*view.height); contribution.picture=empty;
        }
        if (!contribution.picture) throw CompositionFailure(
            contribution.snapshot.availability==SourceSnapshot::Availability::eof ? CompositionError::eof : CompositionError::gap,
            "composition source has no picture under its declared gap/EOF policy");
      } else {
        WorkObserver::Phase picture("preparing source "+std::to_string(index));
        contribution.picture=source.prepare(request,contribution.snapshot,preparation);
      }
      {
        WorkObserver::Phase audio("preparing contribution audio "+std::to_string(index));
        contribution.audio=source.audio(request,contribution.snapshot,preparation);
      }
      preparation.checkpoint();
      if (!contribution.picture) throw CompositionFailure(CompositionError::source,"composition source returned no picture");
      storage[index]=contribution.picture;
      contribution.picture=tagged(std::move(contribution.picture),next->identity);
      const auto &audio=contribution.audio;
      auto span=request.end_sample-request.first_sample;
      if (audio.channels<0 || audio.channels>64 ||
          (audio.channels && (std::uint64_t(span)>std::numeric_limits<std::size_t>::max()/audio.channels ||
           audio.samples.size()!=std::size_t(span)*audio.channels)) || (!audio.channels && !audio.samples.empty()))
        throw CompositionFailure(CompositionError::source,"source PCM does not match the requested sample span");
      source_progress.work("completed contributions",1); source_progress.update(1);
    };
    auto worker=[&] {
      WorkObserver::Binding observing(observer,operation);
      try {
        for (;;) {
          auto slot=cursor.fetch_add(1);
          if (slot>=active.size()) break;
          prepare_one(active[slot]);
        }
      } catch (...) {
        std::lock_guard lock(errors);
        if (!error) error=std::current_exception();
        cancel();
      }
    };
    if (options_.workers==1) worker();
    else {
      std::vector<std::jthread> workers;
      for (std::size_t n=0;n<std::min<std::size_t>(options_.workers,active.size());++n) workers.emplace_back(worker);
      // Join all admitted work before touching source state or exposing output.
    }
    if (error) {
      if (watchdog && watchdog->expired()) preparation.checkpoint();
      std::rethrow_exception(error);
    }
    preparation.checkpoint();
    WorkObserver::Phase mixing_audio("mixing contribution audio");
    mixing_audio.work("mixed samples",std::nullopt);
    std::uint64_t mixed_samples=0;
    for (const auto &contribution:next->contributions) if (contribution.audio.channels) {
      if (!next->audio.channels) {
        next->audio=contribution.audio;
        mixed_samples+=next->audio.samples.size(); mixing_audio.update(mixed_samples);
        continue;
      }
      if (next->audio.channels!=contribution.audio.channels)
        throw CompositionFailure(CompositionError::source,"composition PCM channel layouts differ");
      for (std::size_t n=0;n<next->audio.samples.size();++n) {
        next->audio.samples[n]+=contribution.audio.samples[n];
        if ((n+1)%8192==0 || n+1==next->audio.samples.size()) {
          preparation.checkpoint(); mixing_audio.update(mixed_samples+n+1);
        }
      }
      mixed_samples+=next->audio.samples.size();
    }
    mixing_audio.finish();
    for (const auto &view:views_) {
      WorkObserver::Phase compositing("compositing view "+std::to_string(next->views.size()));
      preparation.checkpoint(); next->views.push_back(tagged(compose_software(view,next->contributions,
          [&] { preparation.checkpoint(); }),next->identity));
    }
    preparation.checkpoint();
    completed_=std::move(next); holds_=std::move(storage); previous_=request; damaged_=false;
    retained_.push_back(completed_->identity);
    return completed_;
  } catch (...) {
    damaged_=true;
    throw;
  }
}
}
