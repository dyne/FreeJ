#include "composition_tick.h"
#include "../editor/render.h"
#include <atomic>
#include <condition_variable>
#include <future>
#include <iostream>

using namespace freej_engine;
using namespace std::chrono_literals;
namespace {
void require(bool v,const char *m) { if (!v) throw std::runtime_error(m); }
CompositionRequest tick(std::int64_t n,std::uint64_t epoch=0) {
  return {1,epoch,n,n*4,(n+1)*4,Rational(n,25),Rational(n+1,25)};
}
CompositionOptions options(unsigned workers) {
  CompositionOptions result; result.workers=workers; result.timeout=2s;
  result.request_at=[](auto n,const auto &r) { return tick(n,r.epoch); }; return result;
}
struct Gate {
  std::mutex mutex;
  std::condition_variable changed;
  bool released=false;
  int entered=0,settled=0,active=0,peak=0;
  void release() { std::lock_guard lock(mutex); released=true; changed.notify_all(); }
  ~Gate() { release(); }
  void wait(const Preparation &p) {
    std::unique_lock lock(mutex);
    ++entered; ++active; peak=std::max(peak,active); changed.notify_all();
    std::stop_callback wake(p.stop,[&] { changed.notify_all(); });
    changed.wait_until(lock,p.deadline,[&] { return released || p.cancelled(); });
    --active; ++settled; changed.notify_all(); lock.unlock(); p.checkpoint();
  }
  bool started(int count=1) {
    std::unique_lock lock(mutex); return changed.wait_for(lock,1s,[&] { return entered>=count; });
  }
};
struct Source final : CompositionSource {
  int tag,next=0,sum=0,resets=0,advances=0,fail=-1,end=64,gap=-1;
  bool temporal=true;
  MissingPicture policy=MissingPicture::error;
  Gate *gate=nullptr;
  std::function<void()> completed;
  explicit Source(int tag) : tag(tag) {}
  bool stateful() const override { return temporal; }
  void reset(const Preparation &p) override { p.checkpoint(); ++resets; next=sum=0; }
  SourceSnapshot resolve(const CompositionRequest &r) override {
    SourceSnapshot result{r.frame,Rational(r.frame,24),{double(tag)}};
    if (r.frame>=end) result.availability=SourceSnapshot::Availability::eof;
    else if (r.frame==gap) result.availability=SourceSnapshot::Availability::gap;
    return result;
  }
  MissingPicture missing(SourceSnapshot::Availability) const override { return policy; }
  FrameLease prepare(const CompositionRequest &,const SourceSnapshot &) override {
    throw std::runtime_error("controlled source invoked without its cancellation/deadline contract");
  }
  FrameLease prepare(const CompositionRequest &r,const SourceSnapshot &,const Preparation &p) override {
    if (gate) gate->wait(p);
    p.checkpoint();
    if (temporal) require(next==r.frame,"temporal source was not replayed from its reset point");
    ++advances; next=int(r.frame)+1; sum=temporal ? sum+next : next;
    if (r.frame==fail) throw CompositionFailure(CompositionError::source,"injected source failure after temporal advance");
    auto result=std::make_shared<Frame>(); result->layout={1,1,4,FrameFormat::rgba32};
    result->pixels={tag==1 ? 0xff000000u|unsigned(sum) : 0x80000000u|(unsigned(sum)<<16)};
    if (completed) completed();
    return result;
  }
  PreparedAudio audio(const CompositionRequest &r,const SourceSnapshot &snapshot,const Preparation &p) override {
    p.checkpoint(); PreparedAudio result; result.channels=1;
    for (auto n=r.first_sample;n<r.end_sample;++n)
      result.samples.push_back(snapshot.availability==SourceSnapshot::Availability::ready ? float(sum*tag+n%4)/128 : 0.0f);
    return result;
  }
};
CompositionClock clock(const std::shared_ptr<Source> &a,const std::shared_ptr<Source> &b,unsigned workers) {
  return CompositionClock({a,b},{{1,1,{0,1}},{1,1,{0,1}}},options(workers));
}
void oracle(const CompletedComposition &c) {
  auto n=c.request.frame; unsigned sum=unsigned((n+1)*(n+2)/2);
  unsigned expected=0xff000000u|((sum*128+127)/255)<<16|((sum*127+127)/255);
  require(c.views.size()==2 && c.views[0]->pixels[0]==expected && c.views[1]->pixels[0]==expected,"independent temporal pixel oracle differs");
  require(c.audio.channels==1 && c.audio.samples.size()==4,"PCM span differs");
  for (int i=0;i<4;++i) require(c.audio.samples[i]==float(3*sum+2*i)/128,"independent temporal PCM oracle differs");
  for (const auto &part:c.contributions) require(part.request==c.request,"contribution lost its request identity");
}
template<class F> void failure(CompositionError code,F run) {
  try { run(); } catch (const CompositionFailure &e) { require(e.code==code,"wrong explicit composition failure"); return; }
  throw std::runtime_error("expected composition failure did not occur");
}
// Every asynchronous harness operation owns a cleanup path, even if an assertion fails.
struct Running {
  CompositionClock &clock;
  Gate &gate;
  std::future<CompositionLease> work;
  Running(CompositionClock &c,Gate &g,CompositionRequest r) : clock(c),gate(g),
      work(std::async(std::launch::async,[&c,r] { return c.evaluate(r); })) {}
  ~Running() { gate.release(); clock.cancel(); if (work.valid()) work.wait(); }
  CompositionLease get() {
    require(work.wait_for(3s)==std::future_status::ready,"worker failed to settle within harness deadline");
    return work.get();
  }
};
void engine_cases() {
  auto a=std::make_shared<Source>(1),b=std::make_shared<Source>(2);
  auto x=std::make_shared<Source>(1),y=std::make_shared<Source>(2);
  auto serial=clock(a,b,1),parallel=clock(x,y,2);
  for (int n=0;n<10;++n) { auto s=serial.evaluate(tick(n)),p=parallel.evaluate(tick(n)); oracle(*s); oracle(*p); }
  for (int n: {7,2,9,0,5}) { auto s=serial.evaluate(tick(n,1)),p=parallel.evaluate(tick(n,1)); oracle(*s); oracle(*p); }
  require(a->resets>1 && x->resets>1,"backward/random access did not reset temporal state");
  std::cout<<"PASS serial/parallel/random-access frames and PCM match independent temporal oracles with tagged two-view completions\n";

  Gate held; std::promise<void> other;
  x->gate=&held; y->completed=[&] { other.set_value(); };
  { Running running(parallel,held,tick(0,2));
    require(held.started(),"delayed source did not enter");
    require(other.get_future().wait_for(1s)==std::future_status::ready,"independent source could not finish out of order");
    require(running.work.wait_for(0s)!=std::future_status::ready,"partial composition escaped the barrier");
    failure(CompositionError::busy,[&] { parallel.evaluate(tick(1,2)); });
    held.release(); oracle(*running.get());
  }
  x->gate=nullptr; y->completed={};
  require(held.active==0 && held.entered==held.settled,"reorder harness left held work");
  std::cout<<"PASS reordered independent completion withholds picture/PCM; busy requests receive backpressure; gates released/settled\n";

  Gate cancel; x->gate=&cancel;
  { Running running(parallel,cancel,tick(1,2));
    require(cancel.started(),"cancel source did not enter"); parallel.cancel();
    failure(CompositionError::cancelled,[&] { running.get(); });
  }
  x->gate=nullptr;
  require(cancel.active==0 && cancel.entered==cancel.settled,"cancelled source did not settle");
  oracle(*parallel.evaluate(tick(1,3)));
  std::cout<<"PASS cancellation mid-wait discards obsolete work, settles all jobs and resets/replays on the new seek epoch\n";

  x->fail=2;
  failure(CompositionError::source,[&] { parallel.evaluate(tick(2,3)); });
  x->fail=-1; oracle(*parallel.evaluate(tick(2,3)));
  std::cout<<"PASS partial temporal source failure invalidates history and retry replays exact frames/PCM\n";

  auto deadlineSource=std::make_shared<Source>(1); Gate deadline;
  deadlineSource->gate=&deadline;
  auto limits=options(2); limits.timeout=100ms;
  CompositionClock deadlineClock({deadlineSource},{{1,1,{0}}},limits);
  { Running running(deadlineClock,deadline,tick(0)); require(deadline.started(),"deadline precondition absent");
    failure(CompositionError::deadline,[&] { running.get(); }); }
  deadlineSource->gate=nullptr;
  require(deadline.active==0 && deadline.entered==deadline.settled,"deadline harness did not settle");
  std::cout<<"PASS cooperative deadline bounds a stalled source; all held work released/settled\n";

  auto missing=std::make_shared<Source>(1); missing->temporal=false; missing->gap=1; missing->end=3;
  CompositionClock gaps({missing},{{1,1,{0}}}); gaps.evaluate(tick(0));
  failure(CompositionError::gap,[&] { gaps.evaluate(tick(1)); });
  missing->policy=MissingPicture::transparent;
  auto transparent=gaps.evaluate(tick(1));
  require(transparent->views[0]->pixels[0]==0 && transparent->audio.samples==std::vector<float>(4,0),"declared gap transparency/silence differs");
  auto last=gaps.evaluate(tick(2)); missing->policy=MissingPicture::hold;
  auto heldEof=gaps.evaluate(tick(3));
  require(last->views[0]->pixels==heldEof->views[0]->pixels,"declared EOF hold differs");
  missing->policy=MissingPicture::error;
  failure(CompositionError::eof,[&] { gaps.evaluate(tick(4)); });
  std::cout<<"PASS explicit gap/EOF error, transparent/silent gap and EOF hold policies\n";

  auto consumer=std::make_shared<Source>(1); auto bounded=options(2); bounded.retained_ticks=2;
  CompositionClock leases({consumer},{{1,1,{0}}},bounded);
  auto first=leases.evaluate(tick(0)),second=leases.evaluate(tick(1));
  auto advances=consumer->advances;
  failure(CompositionError::capacity,[&] { leases.evaluate(tick(2)); });
  require(consumer->advances==advances,"stalled consumer admitted more source work");
  first.reset(); auto third=leases.evaluate(tick(2));
  require(second->views[0]->pixels[0]==0xff000003 && third->views[0]->pixels[0]==0xff000006,"lease backpressure mutated retained output");
  auto extracted=std::make_shared<Source>(1);
  CompositionClock frameLeases({extracted},{{1,1,{0}}},bounded);
  auto frame0=frameLeases.evaluate(tick(0))->views[0];
  auto frame1=frameLeases.evaluate(tick(1))->views[0];
  failure(CompositionError::capacity,[&] { frameLeases.evaluate(tick(2)); });
  frame0.reset(); frameLeases.evaluate(tick(2));
  require(frame1->pixels[0]==0xff000003,"extracted view lease changed after backpressure");
  auto one=options(1); one.retained_ticks=1;
  CompositionClock consumed({std::make_shared<Source>(1)},{{1,1,{0}}},one);
  consumed.evaluate(tick(0)); consumed.evaluate(tick(1));
  std::cout<<"PASS stalled consumer retains at most the configured completed-tick bound and resumes after release\n";

  Gate pool; std::vector<std::shared_ptr<CompositionSource>> sources;
  for (int i=0;i<6;++i) { auto source=std::make_shared<Source>(1); source->gate=&pool; sources.push_back(source); }
  CompositionClock workers(sources,{{1,1,{0,1,2,3,4,5}}},options(2));
  { Running running(workers,pool,tick(0)); require(pool.started(2),"worker-bound precondition absent");
    { std::lock_guard lock(pool.mutex); require(pool.entered==2 && pool.peak==2,"preparation exceeded its worker bound"); }
    pool.release(); running.get(); }
  require(pool.active==0 && pool.entered==6 && pool.settled==6 && pool.peak<=2,"bounded worker pool failed to settle");
  std::cout<<"PASS one admitted request, no pending request queue, at most two independent preparations, all six jobs settled\n";
}
void project_case(const char *path) {
  auto p=freej_edit::load_project(path);
  auto serialOptions=options(1),parallelOptions=options(4);
  CompositionClock serial({freej_edit::project_source(p)},{{unsigned(p.width),unsigned(p.height),{0}}},serialOptions);
  CompositionClock parallel({freej_edit::project_source(p)},{{unsigned(p.width),unsigned(p.height),{0}}},parallelOptions);
  freej_edit::Json::Array records;
  for (auto n: {0,5,11,2,7,0}) {
    auto r=p.request(n,unsigned(n+1)); auto a=serial.evaluate(r),b=parallel.evaluate(r);
    require(a->views[0]->pixels==b->views[0]->pixels && a->audio.samples==b->audio.samples,"file-project serial/parallel/random access differs");
    records.push_back(freej_edit::Json::Object{{"frame",n},{"source_frame",a->contributions[0].snapshot.frame},
        {"first_sample",r.first_sample},{"end_sample",r.end_sample},
        {"picture",freej_edit::digest_bytes(reinterpret_cast<const uint8_t *>(a->views[0]->pixels.data()),a->views[0]->pixels.size()*4)},
        {"pcm",freej_edit::digest_pcm(a->audio.samples.data(),a->audio.samples.size())}});
  }
  bool interrupted=false;
  try { freej_edit::read_picture(p.source.path,p.video_stream,p.frames,0,false,[]{ return true; }); }
  catch (const freej_edit::Error &e) { interrupted=e.code=="interrupted"; }
  require(interrupted,"file decoder ignored cooperative cancellation");
  std::cout<<freej_edit::Json(records).dump()<<'\n';
}
}
int main(int argc,char **argv) {
  try { if (argc==2) project_case(argv[1]); else engine_cases(); return 0; }
  catch (const std::exception &error) { std::cerr<<"FAIL "<<error.what()<<'\n'; return 1; }
}
