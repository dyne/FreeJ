#include "playback.h"
#include "../editor/project.h"
#include <context.h>
#include <controller.h>
#include <soft_screen.h>
#include <sdl_screen.h>
#include <video_layer.h>
#include <condition_variable>
#include <future>
#include <iostream>

using namespace freej_engine;
using namespace std::chrono_literals;
namespace {
void require(bool v,const char *m) { if (!v) throw std::runtime_error(m); }
struct Gate {
  std::mutex mutex; std::condition_variable changed;
  bool released=false,entered=false; int published=0,settled=0;
  void release() { std::lock_guard lock(mutex); released=true; changed.notify_all(); }
  void wait() {
    std::unique_lock lock(mutex); entered=true; changed.notify_all();
    bool done=changed.wait_for(lock,3s,[&] { return released; }); ++settled;
    require(done,"test source gate was never released");
  }
  bool started() { std::unique_lock lock(mutex); return changed.wait_for(lock,2s,[&] { return entered; }); }
  void publication() { std::lock_guard lock(mutex); ++published; changed.notify_all(); }
  bool complete(int n) { std::unique_lock lock(mutex); return changed.wait_for(lock,2s,[&] { return published>=n; }); }
};
class HeldLayer final : public Layer {
public:
  Gate &gate; int calls=0; uint32_t pixel=0xff112233;
  explicit HeldLayer(Gate &g) : gate(g) { init(1,1,32); opened=true; }
  ~HeldLayer() override { gate.release(); stop(); }
  void *feed() override {
    ++calls;
    if (calls==2) { gate.publication(); gate.wait(); pixel=0xff445566; }
    if (calls==3) gate.publication(); // Entering another feed proves the prior publish settled.
    return &pixel;
  }
};
class HeldSource final : public CompositionSource {
public:
  HeldLayer layer;
  explicit HeldSource(Gate &g) : layer(g) {}
  SourceSnapshot resolve(const CompositionRequest &r) override { return {r.frame,r.begin,{}}; }
  FrameLease prepare(const CompositionRequest &,const SourceSnapshot &) override {
    FrameStore storage; return storage.prepare(layer.feed(),{1,1,4,FrameFormat::rgba32});
  }
};
SoftScreen *screen(Context &context,int width=1,int height=1) {
  auto target=std::make_unique<SoftScreen>(); require(target->init(width,height,32),"screen init");
  require(context.add_screen(target.get()),"screen attachment"); return target.release();
}
std::shared_ptr<freej_edit::Project> project() {
  auto p=std::make_shared<freej_edit::Project>();
  p->document=freej_edit::Json::Object{{"revision",1}};
  p->width=p->height=1; p->finish=Rational(1); p->cadence=Rational(25); return p;
}
FrameHost host(int &count) { return {{},[&](ViewPort &) { ++count; },[] { return timeval{1,0}; }}; }
void held_policies() {
  Gate gate;
  PlaybackSession live(std::make_unique<Context>(),SchedulerMode::live);
  auto *view=screen(live.context());
  auto layer=std::make_unique<HeldLayer>(gate);
  require(view->add_layer(layer.get()) && layer->start()==0,"live worker startup");
  // Cleanup owns release even when any precondition/assertion fails.
  struct Release { Gate &gate; ~Release() { gate.release(); } } cleanup{gate};
  require(gate.started(),"live source did not enter its second feed");
  int presented=0; auto output=host(presented);
  live.step(output); live.step(output);
  require(presented==2 && *static_cast<uint32_t *>(view->get_surface())==0xff112233,
          "live waited for new source work or discarded its last available frame");
  gate.release(); require(gate.complete(2),"released live worker did not publish");
  live.step(output);
  require(*static_cast<uint32_t *>(view->get_surface())==0xff445566,"live did not consume the released worker picture");
  layer->stop(); require(!layer->is_running() && gate.settled==1,"live worker did not join");
  std::cout<<"PASS live presents another refresh from its last available frame while the next feed is held; release publishes and shutdown joins\n";

  Gate barrier;
  auto source=std::make_shared<HeldSource>(barrier);
  PlaybackSession timeline(std::make_unique<Context>(),SchedulerMode::timeline,project(),{source});
  auto *target=screen(timeline.context()); int frames=0; auto targetHost=host(frames);
  timeline.step(targetHost);
  auto work=std::async(std::launch::async,[&] { return timeline.step(targetHost); });
  struct Settle {
    Gate &gate; std::future<timeval> &work;
    ~Settle() { gate.release(); if (work.valid()) work.wait(); }
  } settle{barrier,work};
  require(barrier.started(),"timeline source did not enter its second preparation");
  require(work.wait_for(0s)!=std::future_status::ready && frames==1 &&
          *static_cast<uint32_t *>(target->get_surface())==0xff112233,"timeline presented a stale/incomplete second tick");
  barrier.release(); require(work.wait_for(2s)==std::future_status::ready,"released timeline did not settle"); work.get();
  require(frames==2 && barrier.settled==1 && timeline.last()->request.frame==1 &&
          *static_cast<uint32_t *>(target->get_surface())==0xff445566,"timeline completion differs after release");
  std::cout<<"PASS timeline withholds the held tick, then presents its exact requested composite; gate released and work settled\n";
}
class Counter final : public Controller {
public:
  int calls=0;
  int poll() override { ++calls; return 0; }
  int dispatch() override { return 0; }
};
void embedding(const char *path) {
  auto p=std::make_shared<freej_edit::Project>(freej_edit::load_project(path));
  for (int n=0;n<8;++n) {
    auto mode=n%2 ? SchedulerMode::timeline : SchedulerMode::live;
    PlaybackSession session(std::make_unique<Context>(),mode,mode==SchedulerMode::timeline ? p : nullptr);
    auto &context=session.context(); auto *target=screen(context,p->width,p->height);
    context.fps.set(1000);
    auto controller=std::make_unique<Counter>(); require(context.register_controller(controller.get()),"controller registration");
    std::unique_ptr<VideoLayer> layer;
    if (mode==SchedulerMode::live) {
      layer=std::make_unique<VideoLayer>(); require(layer->open(p->source.path.c_str()),"live movie open");
      require(target->add_layer(layer.get()),"live movie attach");
      layer->buffer=layer->do_filters(layer->feed());
    }
    session.cafudda();
    require(session.mode()==mode && controller->calls==1,"context startup policy or controller delivery changed");
    if (mode==SchedulerMode::timeline) require(session.last()->request.frame==0,"new context inherited a prior timeline position");
  }
  std::cout<<"PASS eight live/timeline context create/destroy cycles reopen the same movie, deliver controllers and reset all timeline positions\n";
  // SDL and software viewports use the same native mask raster.
  PlaybackSession sdl(std::make_unique<Context>(),SchedulerMode::timeline,p);
  auto viewport=std::make_unique<SdlScreen>(); require(viewport->init(p->width,p->height,32),"SDL viewport init");
  auto *target=viewport.get(); require(sdl.context().add_screen(viewport.release()),"SDL viewport attach");
  int count=0; sdl.step(host(count));
  auto completion=sdl.last();
  require(*static_cast<uint32_t *>(target->get_surface())==completion->views[0]->pixels[0],"SDL timeline raster differs from software completion");
  std::cout<<"PASS SDL timeline viewport consumes the same completed native raster\n";
}
}
int main(int argc,char **argv) {
  try { if (argc==2) embedding(argv[1]); else held_policies(); return 0; }
  catch (const std::exception &error) { std::cerr<<"FAIL "<<error.what()<<'\n'; return 1; }
}
