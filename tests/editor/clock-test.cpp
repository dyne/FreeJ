#include "composition_tick.h"
#include "../editor/project.h"
#include <filter.h>
#include <context.h>
#include <layer.h>
#include <soft_screen.h>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>

using namespace freej_engine;
using namespace std::chrono_literals;
namespace {
void require(bool condition,const char *message) {
  if (!condition) throw std::runtime_error(message);
}
class TemporalFilter final : public Filter {
public:
  double expected=0, gain=0;
  int calls=0;
  int type() override { return 0; }
private:
  void init_parameters(Linklist<Parameter> &) override {}
  void update(FilterInstance *,double seconds,uint32_t *input,uint32_t *output) override {
    require(seconds==expected,"effect received a rate or source time instead of output seconds");
    ++calls;
    output[0]=input[0]|(std::uint32_t(gain)<<8);
  }
};
class TestLayer final : public Layer {
  void *feed() override { return nullptr; }
};
class Source final : public CompositionSource {
public:
  int rate, resolves=0, advances=0;
  unsigned alpha;
  double control=17;
  TemporalFilter effect;
  TestLayer layer;
  FilterInstance *filter;
  std::function<void()> delayed;
  Source(int fps,unsigned opacity=255) : rate(fps),alpha(opacity) {
    layer.init(1,1,32);
    filter=effect.apply(&layer);
    require(filter!=nullptr,"create temporal filter instance");
  }
  SourceSnapshot resolve(const CompositionRequest &r) override {
    ++resolves;
    auto time=r.begin+Rational(5); // Different source and output origins.
    auto value=time*Rational(rate);
    return {value.num/value.den,time,{control}};
  }
  FrameLease prepare(const CompositionRequest &r,const SourceSnapshot &snapshot) override {
    if (delayed) delayed();
    ++advances;
    effect.expected=r.seconds(); effect.gain=snapshot.parameters.at(0);
    std::uint32_t pixel=(alpha<<24)|std::uint32_t(snapshot.frame%256);
    auto *filtered=filter->process_at(r.seconds(),&pixel);
    FrameStore store;
    auto result=store.prepare(filtered,{1,1,4,FrameFormat::rgba32});
    std::cout<<"TRACE revision="<<r.revision<<" epoch="<<r.epoch<<" tick="<<r.frame
        <<" requested="<<r.begin.num<<'/'<<r.begin.den<<" source="<<snapshot.frame
        <<" source_time="<<snapshot.source_time.num<<'/'<<snapshot.source_time.den
        <<" parameter="<<snapshot.parameters[0]<<" samples=["<<r.first_sample<<','<<r.end_sample
        <<") complete=1\n";
    return result;
  }
};
CompositionRequest request(std::int64_t n,std::uint64_t revision=1,std::uint64_t epoch=0) {
  return {revision,epoch,n,n*1600,(n+1)*1600,Rational(n,30),Rational(n+1,30)};
}
}
int main() {
  try {
    Context context;
    auto a=std::make_shared<Source>(24),b=std::make_shared<Source>(30,0);
    auto inactive=std::make_shared<Source>(30);
    CompositionClock clock({a,b,inactive},{{1,1,{0,1}},{1,1,{0,1}}});
    SoftScreen first,second;
    require(first.init(1,1,32) && second.init(1,1,32),"create two software viewports");
    CompositionLease held;
    for (int n=0;n<60;++n) {
      auto completed=clock.evaluate(request(n));
      require(completed->contributions[0].snapshot.frame==120+n*24/30,"24fps PTS hold differs");
      require(completed->contributions[1].snapshot.frame==150+n,"30fps input differs");
      require(completed->views[0]->pixels==completed->views[1]->pixels,"views resolved different inputs");
      require(completed->views[0]->pixels[0]==(0xff001100u|unsigned((120+n*24/30)%256)),
              "transparent top contribution or parameter snapshot changed the result");
      present_composition(first,*completed,0); present_composition(second,*completed,1);
      require(*static_cast<uint32_t *>(first.get_surface())==*static_cast<uint32_t *>(second.get_surface()),
              "software viewport presentations disagree");
      auto again=clock.evaluate(request(n));
      require(again==completed && a->advances==n+1 && b->advances==n+1,"duplicate tick advanced a shared source");
      if (!n) held=completed;
    }
    require(inactive->advances==0 && inactive->resolves==0,"inactive contributor was prepared");
    require(held->views[0]->pixels[0]==0xff001178u,"retained immutable completion changed");
    std::cout<<"PASS shared 24/30fps sources, transparent layer, seconds filter, two viewports, inactive source and leases\n";

    auto scrub=clock.evaluate(request(0));
    require(scrub->views[0]->pixels==held->views[0]->pixels,"scrubbing same tick changed its result");
    int before=a->advances;
    clock.evaluate(request(0,2)); clock.evaluate(request(0,2,1));
    require(a->advances==before+2,"revision or seek epoch reused obsolete completion");
    auto conflicting=request(0,2,1); conflicting.end_sample=1599;
    require(clock.evaluate(conflicting)->request.end_sample==1599,"interval was omitted from request identity");
    std::cout<<"PASS scrubbing and full request identity\n";

    // Both controls must be captured before the first source starts work.
    a->delayed=[&] { b->control=99; };
    auto snapshot=clock.evaluate(request(61)); a->delayed={};
    require(snapshot->contributions[1].snapshot.parameters[0]==17,"control resolved during preparation");
    std::cout<<"PASS controls resolved once before preparation\n";

    std::promise<void> entered,release;
    auto gate=release.get_future().share();
    b->delayed=[&] { entered.set_value(); require(gate.wait_for(3s)==std::future_status::ready,"held source not released"); };
    auto work=std::async(std::launch::async,[&] { return clock.evaluate(request(62)); });
    bool started=entered.get_future().wait_for(2s)==std::future_status::ready;
    bool withheld=work.wait_for(0s)!=std::future_status::ready;
    release.set_value();
    bool settled=work.wait_for(3s)==std::future_status::ready;
    auto completed=work.get(); b->delayed={};
    require(started && withheld && settled,"delayed source completion barrier failed");
    require(completed->request.frame==62 && completed->views.size()==2,"delayed completion has wrong tick");
    std::cout<<"PASS delayed source withholds completion; all gates released and work settled\n";

    freej_edit::Project grid;
    grid.sample_rate=48000; grid.finish=Rational(1001); grid.cadence=Rational(30000,1001);
    grid.document=freej_edit::Json::Object{{"revision",1}};
    std::int64_t total=0,end=0;
    for (std::int64_t n=0;n<30000;++n) {
      auto tick=grid.request(n);
      require(tick.begin==Rational(n*1001,30000) && tick.end==Rational((n+1)*1001,30000),"tick time accumulated drift");
      auto first=tick.first_sample;
      auto last=tick.end_sample;
      require(first==end,"sample spans are discontinuous");
      total+=last-first; end=last;
    }
    require(total==48048000,"30000 NTSC ticks accumulated sample drift");
    std::cout<<"PASS 30000 ticks at 30000/1001fps produce exactly 48048000 contiguous 48kHz samples\n";

    // Native alpha-over ordering has an independently calculated one-pixel oracle.
    auto under=std::make_shared<Frame>(),over=std::make_shared<Frame>();
    under->layout=over->layout={1,1,4,FrameFormat::rgba32};
    under->pixels={0xff0000ff}; over->pixels={0x80ff0000};
    std::vector<Contribution> colors{{{},under},{{},over}};
    require(compose_software({1,1,{0,1}},colors)->pixels[0]==0xff80007f,"alpha-over or declared order differs");
    require(compose_software({1,1,{1,0}},colors)->pixels[0]==0xff0000ff,"opaque top ordering differs");
    std::cout<<"PASS ordered straight-alpha composition\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr<<"FAIL "<<error.what()<<'\n'; return 1;
  }
}
