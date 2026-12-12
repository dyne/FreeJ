#include <blender_layer.h>
#include <context.h>
#include <sdl_screen.h>
#include <blitter.h>
#include "blender_layer_test.h"
#include "engine/frame_storage.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <future>
#include <iostream>
#include <mutex>
#include <numeric>
#include <thread>
#include <stdexcept>
#include <filesystem>

using namespace std::chrono_literals;
using namespace freej::blender;
using Clock=BlenderLayer::Clock;
using freej_engine::FrameAccess;
namespace {
int checks{};
void check(bool value,const std::string& reason) {++checks;if(!value)throw std::runtime_error(reason);}
template<class P> bool await(P p) {
    const auto end=Clock::now()+4s;
    while(!p()) {if(Clock::now()>end)return false;std::this_thread::sleep_for(1ms);}return true;
}
struct Gate {
    std::mutex mutex; std::condition_variable changed;
    bool entered{},released{},settled{},timeout{};
    void hold() {
        std::unique_lock lock(mutex);if(entered)return;
        entered=true;changed.notify_all();
        timeout=!changed.wait_for(lock,8s,[&]{return released;});settled=true;changed.notify_all();
    }
    void wait() {std::unique_lock lock(mutex);check(changed.wait_for(lock,4s,[&]{return entered;}),"gate entered");}
    void release() {std::lock_guard lock(mutex);released=true;changed.notify_all();}
    void done() {std::unique_lock lock(mutex);check(changed.wait_for(lock,4s,[&]{return settled;})&&!timeout,"gate released and settled");}
};
struct Held {
    BlenderLayer& layer;std::shared_ptr<Gate> gate=std::make_shared<Gate>();
    Held(BlenderLayer& layer):layer(layer) {BlenderLayerTestAccess::afterRender(layer,[g=gate]{g->hold();});}
    ~Held(){gate->release();BlenderLayerTestAccess::afterRender(layer,{});}
    void release(){gate->release();gate->done();BlenderLayerTestAccess::afterRender(layer,{});}
};
struct Release {std::shared_ptr<Gate> gate;~Release(){gate->release();}};
struct StallFilter : Filter {
    std::shared_ptr<Gate> gate;
    explicit StallFilter(std::shared_ptr<Gate> gate):gate(std::move(gate)) {set_name("native publication gate");}
    int type() override{return 0;}
    FilterInstance* new_instance() override{return new Instance(*this);}
    void init_parameters(Linklist<Parameter>&) override{}
    struct Instance:FilterInstance {
        StallFilter& owner;
        explicit Instance(StallFilter& owner):FilterInstance(&owner),owner(owner){}
        std::uint32_t* process(float,std::uint32_t* pixels) override{owner.gate->hold();return pixels;}
    };
};
std::unique_ptr<BlenderLayer> make(std::atomic<long long>& ns,unsigned w=128,unsigned h=96) {
    std::unique_ptr<Layer> layer(Factory<Layer>::new_instance("BlenderLayer"));
    auto* native=dynamic_cast<BlenderLayer*>(layer.get());check(native,"normal BlenderLayer factory");
    layer.release();std::unique_ptr<BlenderLayer> result(native);
    BlenderLayerTestAccess::clock(*result,[&]{return Clock::time_point(std::chrono::nanoseconds(ns.load()));});
    check(result->init(w,h),"native init");return result;
}
void setup(BlenderLayer& layer,const std::filesystem::path& file) {
    check(layer.open(file.c_str()),"native open: "+layer.lastError());
    check(layer.cameras().size()==1 && layer.clips().size()==1,"native inventories");
    check(layer.selectCamera(layer.cameras()[0].node) && layer.selectClip(layer.clips()[0].id),"select native camera/clip");
    check(layer.seek(0),"publish initial exact frame: "+layer.lastError());
}
std::pair<unsigned,unsigned> sentinel(const Layer& layer) {
    // Independent orthographic projection of world (1.1,.2): eye(3,1,6),
    // xmag4/ymag2 gives NDC(-.475,-.4).
    return {unsigned((1-.475)*layer.geo.w/2),unsigned((1+.4)*layer.geo.h/2)};
}
std::uint32_t pixel(BlenderLayer& layer) {
    std::lock_guard<Layer> lock(layer);const auto frame=FrameAccess::layer(layer);
    if(!frame)return 0;const auto [x,y]=sentinel(layer);return frame->pixels[y*frame->layout.width+x];
}
void expected(BlenderLayer& layer,std::uint32_t color) {check(pixel(layer)==color,"independent native pixel oracle actual="+std::to_string(pixel(layer))+" expected="+std::to_string(color));}
void ticks(SdlScreen& screen,BlenderLayer& a,BlenderLayer& b,std::uint32_t color,
           std::atomic<long long>& ns,unsigned count=12) {
    const auto epoch=a.frameInfo().epoch;std::uint64_t last=0;unsigned repeated=0;
    for(unsigned i=0;i<count;++i) {
        ns+=16666667;
        screen.clear();screen.blit_layers();
        const auto info=a.frameInfo();check(info.epoch==epoch,"successive viewport tick retained new timeline");
        if(info.request==last)++repeated;last=info.request;
        const double scale=std::min(128./a.geo.w,96./a.geo.h);
        const unsigned x=(128-a.geo.w*scale)/2+.2625*a.geo.w*scale;
        const unsigned y=(96-a.geo.h*scale)/2+.7*a.geo.h*scale;
        check(*static_cast<std::uint32_t*>(screen.coords(x,y))==color,"successive real composite after exact acknowledgment");
        check(FrameAccess::layer(b)!=nullptr,"other layer remains published");
        std::this_thread::sleep_for(16ms);
    }
    std::cout<<"presentation 60Hz ticks="<<count<<" repeated-source="<<repeated<<" worker=25Hz\n";
}
struct LifecycleHooks {
    BlenderLayer& layer;
    ~LifecycleHooks(){BlenderLayerTestAccess::beforeOpenCommit(layer,{});BlenderLayerTestAccess::beforeResizeCommit(layer,{});}
};
void lifecycle_races(const std::filesystem::path& file,std::atomic<long long>& ns) {
    auto a=make(ns);setup(*a,file);check(a->seek(.5),"resize overlap starting pose");
    {
        LifecycleHooks hooks{*a};auto resize_gate=std::make_shared<Gate>(),open_gate=std::make_shared<Gate>();
        const auto lease=FrameAccess::layer(*a);const auto generation=a->parts()[0].id.generation;
        BlenderLayerTestAccess::beforeResizeCommit(*a,[g=resize_gate]{g->hold();});
        BlenderLayerTestAccess::beforeOpenCommit(*a,[g=open_gate]{g->hold();});
        auto resize=std::async(std::launch::async,[&]{return a->resize(192,96);});Release release_resize{resize_gate};resize_gate->wait();
        const auto epoch=BlenderLayerTestAccess::epoch(*a);
        check(BlenderLayerTestAccess::changing(*a),"resize owns changing before commit");
        check(!a->selectClip(a->clips()[0].id),"clip selection refuses active resize");
        check(BlenderLayerTestAccess::epoch(*a)==epoch && a->playhead()==.5,"refused clip preserves epoch and transport");
        auto open=std::async(std::launch::async,[&]{return a->open(file.c_str());});Release release_open{open_gate};
        check(open.wait_for(1s)==std::future_status::ready && !open.get(),"open refuses resize before staging candidate");
        {std::lock_guard lock(open_gate->mutex);check(!open_gate->entered,"refused open never invokes staged callback");}
        check(a->parts()[0].id.generation==generation && a->geo.w==128 && FrameAccess::layer(*a)==lease,"refusals preserve active source/publication/geometry");
        resize_gate->release();resize_gate->done();check(resize.get(),"resize continues after overlap refusals");
        check(!BlenderLayerTestAccess::changing(*a) && a->geo.w==192 && a->frameInfo().width==192 && a->frameInfo().scene==generation && a->frameInfo().seconds==.5,"resize commits its exact geometry/generation/pose");
        check(a->seek(0),"exact progress after refused overlap");
    }
    {
        LifecycleHooks hooks{*a};auto gate=std::make_shared<Gate>();
        const auto generation=a->parts()[0].id.generation;
        BlenderLayerTestAccess::beforeOpenCommit(*a,[g=gate]{g->hold();});
        auto open=std::async(std::launch::async,[&]{return a->open(file.c_str());});Release release{gate};gate->wait();
        check(a->resize(128,96),"resize may invalidate an already-staged open");
        gate->release();gate->done();check(!open.get(),"old-size staged open cannot replace resized source");
        check(a->parts()[0].id.generation==generation && a->geo.w==128 && a->frameInfo().width==128 && a->seek(0),"staged refusal preserves resized generation and later progress");
    }
    {
        auto closed=make(ns);LifecycleHooks hooks{*closed};auto gate=std::make_shared<Gate>();
        BlenderLayerTestAccess::beforeOpenCommit(*closed,[g=gate]{g->hold();});
        auto open=std::async(std::launch::async,[&]{return closed->open(file.c_str());});Release release{gate};gate->wait();
        const auto epoch=BlenderLayerTestAccess::epoch(*closed);
        check(closed->init(256,96) && BlenderLayerTestAccess::epoch(*closed)==epoch,"closed init changes geometry without a scene epoch");
        gate->release();gate->done();check(!open.get(),"open rechecks captured dimensions before source swap");
        check(!closed->opened && closed->parts().empty() && !FrameAccess::layer(*closed) && closed->geo.w==256,"old-size candidate leaves closed source untouched");
        BlenderLayerTestAccess::beforeOpenCommit(*closed,{});setup(*closed,file);
        check(closed->frameInfo().width==256 && closed->seek(.25),"fresh open/exact progress on changed closed geometry");
    }
    {
        check(a->seek(.9),"prepare old clip timeline");expected(*a,0);
        Held held(*a);auto inflight=std::async(std::launch::async,[&]{return a->seek(.9);});Release release_inflight{held.gate};held.gate->wait();
        const auto epoch=BlenderLayerTestAccess::epoch(*a);
        auto waiting=std::async(std::launch::async,[&]{return a->seek(.5);});Release release_waiting{held.gate};
        check(await([&]{return BlenderLayerTestAccess::epoch(*a)>epoch;}),"old-timeline exact request is waiting");
        check(a->selectClip(a->clips()[0].id),"clip selection replaces obsolete waiting exact work");
        const auto selected_epoch=BlenderLayerTestAccess::epoch(*a);
        check(waiting.wait_for(1s)==std::future_status::ready && !waiting.get(),"clip selection cancels obsolete exact wait");
        held.release();check(!inflight.get(),"old in-flight seek remains cancelled");
        check(await([&]{return a->frameInfo().epoch==selected_epoch && a->frameInfo().seconds==0;}),"paused clip selection publishes without a Layer worker");
        expected(*a,0xffff0000);check(a->seek(.25),"exact progress after replacing obsolete exact priority");
    }
    {
        LifecycleHooks hooks{*a};const auto lease=FrameAccess::layer(*a);const auto generation=a->parts()[0].id.generation;
        const auto width=a->geo.w;
        BlenderLayerTestAccess::beforeResizeCommit(*a,[]{throw std::runtime_error("owned resize failure");});
        check(!a->resize(width+64,96),"owned post-target resize failure reports failure");
        check(!BlenderLayerTestAccess::changing(*a) && a->geo.w==width && FrameAccess::layer(*a)==lease && a->parts()[0].id.generation==generation,"owned failure restores target and preserves source publication");
        BlenderLayerTestAccess::beforeResizeCommit(*a,{});
        check(a->seek(.25) && a->frameInfo().width==width,"owned failure permits later exact request without repair");
    }
    {
        LifecycleHooks hooks{*a};auto old_gate=std::make_shared<Gate>(),new_gate=std::make_shared<Gate>();
        BlenderLayerTestAccess::beforeResizeCommit(*a,[g=old_gate]{g->hold();throw std::runtime_error("obsolete resize failure");});
        auto old_resize=std::async(std::launch::async,[&]{return a->resize(192,96);});Release release_old{old_gate};old_gate->wait();
        const auto previous=a->parts()[0].id.generation;a->close();setup(*a,file);
        const auto generation=a->parts()[0].id.generation;check(generation!=previous,"close/reopen replaces resize session generation");
        BlenderLayerTestAccess::beforeResizeCommit(*a,[g=new_gate]{g->hold();});
        auto new_resize=std::async(std::launch::async,[&]{return a->resize(256,96);});Release release_new{new_gate};new_gate->wait();
        const auto epoch=BlenderLayerTestAccess::epoch(*a);
        old_gate->release();old_gate->done();check(!old_resize.get(),"obsolete resize exception reports cancellation");
        check(BlenderLayerTestAccess::changing(*a) && BlenderLayerTestAccess::epoch(*a)==epoch && a->lastError().empty(),"obsolete cleanup cannot clear newer owner or overwrite its error");
        check(!a->open(file.c_str()) && !a->selectClip(a->clips()[0].id),"new resize retains overlap protection after obsolete cleanup");
        new_gate->release();new_gate->done();check(new_resize.get(),"new resize completes after obsolete exception");
        check(a->geo.w==256 && a->frameInfo().width==256 && a->frameInfo().scene==generation && a->seek(.25),"new session geometry/generation/exact progress remain coherent");
        BlenderLayerTestAccess::beforeResizeCommit(*a,{});
        check(a->selectClip(a->clips()[0].id) && a->seek(0) && a->open(file.c_str()),"later clip/seek/reopen remain usable");
    }
    std::cout<<"resize ownership gates: all entered gates released/settled; held=0 inflight=0\n";
}
void benchmark(const std::filesystem::path& file,std::atomic<long long>& ns) {
    auto a=make(ns,1280,720);setup(*a,file);
    std::vector<double> one,read,two,two_read;
    for(int i=0;i<8;++i) {const auto t=Clock::now();check(a->seek(i*.07),"720p one exact");one.push_back(std::chrono::duration<double,std::milli>(Clock::now()-t).count());read.push_back(a->frameInfo().readback_ms);}
    auto b=make(ns,1280,720);setup(*b,file);
    for(int i=0;i<8;++i) {
        const auto t=Clock::now();auto future=std::async(std::launch::async,[&]{return a->seek(i*.07);});
        check(b->seek(i*.08)&&future.get(),"720p two exact");
        two.push_back(std::chrono::duration<double,std::milli>(Clock::now()-t).count());
        two_read.push_back(a->frameInfo().readback_ms);two_read.push_back(b->frameInfo().readback_ms);
    }
    auto summary=[](const char* label,std::vector<double> values) {
        const double mean=std::accumulate(values.begin(),values.end(),0.)/values.size();
        std::sort(values.begin(),values.end());std::cout<<label<<" n="<<values.size()<<" mean_ms="<<mean<<" p95_ms="<<values.back()<<'\n';
    };
    summary("720p one RGBA glReadPixels",read);summary("720p one end-to-end",one);
    summary("720p two RGBA glReadPixels",two_read);summary("720p two pair end-to-end",two);
    std::cout<<"driver="<<a->rendererName()<<" software=explicit context=shared targets=independent\n";
}
void run(const std::filesystem::path& file) {
    Context context;SdlScreen screen;std::atomic<long long> ns{};
    check(screen.init(256,96,32),"native viewport");
    auto a=make(ns),b=make(ns);setup(*a,file);setup(*b,file);
    std::thread::id thread_a,thread_b;std::uintptr_t context_a{},context_b{};
    BlenderLayerTestAccess::owner(*a,[&](auto t,auto c){thread_a=t;context_a=c;});
    BlenderLayerTestAccess::owner(*b,[&](auto t,auto c){thread_b=t;context_b=c;});
    check(thread_a==thread_b && thread_a!=std::this_thread::get_id() && context_a && context_a==context_b,"one actual EGL context/owner for both native layers");
    check(screen.add_layer(a.get())&&screen.add_layer(b.get()),"attach normal native layers");
    check(a->set_blit("SRCALPHA")&&b->set_blit("SRCALPHA"),"normal native alpha blits");
    a->blitter->set_placement(SDL_Rect{0,0,128,96},LayoutFit::contain,255);
    b->blitter->set_placement(SDL_Rect{128,0,128,96},LayoutFit::contain,255);
    expected(*a,0xffff0000);expected(*b,0xffff0000);
    check(a->seek(.9),"independent old timeline sample");expected(*a,0);
    check(a->seek(0),"restore independent red timeline");expected(*a,0xffff0000);
    check(a->start()==0&&b->start()==0,"normal native worker start");
    a->play();b->play();ticks(screen,*a,*b,0xffff0000,ns);
    a->pause();b->setLoop(true);b->play();
    const auto b_first=b->frameInfo().request;
    // A real completed readback is held outside graphics/Layer locks. The
    // other native layer continues to render using that SAME EGL context.
    {
        Held held(*a);a->play();ns=900000000;BlenderLayerTestAccess::tick(*a);held.gate->wait();
        check(await([&]{return b->frameInfo().request>b_first;}),"other layer progressed during stalled result");
        PartControls accent;accent.visible=false;check(a->setControls(a->parts()[0].id,accent),"queue accent");
        auto exact=std::async(std::launch::async,[&]{return a->seek(0);});
        Release release{held.gate};
        check(exact.wait_for(30ms)==std::future_status::timeout,"exact seek waits for requested publication");
        held.release();check(exact.get(),"backward exact seek after stale render");a->pause();check(a->seek(0),"freeze new timeline");
        expected(*a,0xff0000ff);ticks(screen,*a,*b,0xff0000ff,ns);
    }
    // A paused edit redraws the same time. Its first eligible new revision
    // already has the cue; the frozen playhead does not advance with workers.
    const auto old=a->frameInfo();check(a->clearControls(a->parts()[0].id),"paused clear cue");
    check(await([&]{const auto info=a->frameInfo();if(info.revision<=old.revision)return false;expected(*a,0xffff0000);return true;}),"first eligible paused cue publication");
    check(a->frameInfo().seconds==0,"paused edit retains frozen sample time");
    const auto frozen=FrameAccess::layer(*a);
    const auto camera_revision=a->frameInfo().revision;
    check(a->selectCamera(std::nullopt),"paused fitted camera cue");
    check(await([&]{return a->frameInfo().revision>camera_revision;}),"paused camera redraw published");
    check(a->frameInfo().seconds==0 && FrameAccess::layer(*a)->pixels!=frozen->pixels,"camera redraw changes pixels at frozen time");
    check(a->selectCamera(a->cameras()[0].node)&&a->seek(0),"restore authored camera");
    const auto cue_revision=a->frameInfo().revision;
    a->play();PartControls live;live.visible=false;
    check(a->setControls(a->parts()[0].id,live),"live visibility cue");
    check(await([&]{if(a->frameInfo().revision<=cue_revision)return false;expected(*a,0xff0000ff);return true;}),"first eligible live cue frame");
    ns+=100000000;
    check(std::abs(a->playhead()-.1)<1e-9,"rendering preserves live transport anchor");
    a->pause();check(a->clearControls(a->parts()[0].id)&&a->seek(0),"restore frozen red before filter race");
    // Hold the existing Layer worker inside a real in-place filter. Both an
    // old exact request and old repeated feed must fail the final epoch fence.
    {
        auto gate=std::make_shared<Gate>();StallFilter filter(gate);auto* instance=filter.apply(a.get());check(instance,"install publication gate filter");
        struct Cleanup {BlenderLayer& layer;std::shared_ptr<Gate> gate;FilterInstance* filter;~Cleanup(){gate->release();std::lock_guard lock(layer.filters);delete filter;}} cleanup{*a,gate,instance};
        gate->wait();
        const auto previous_epoch=BlenderLayerTestAccess::epoch(*a);
        auto old_seek=std::async(std::launch::async,[&]{return a->seek(.9);});Release release_old{gate};
        check(await([&]{return BlenderLayerTestAccess::epoch(*a)>previous_epoch;}),"old exact request queued behind held filter");
        auto exact=std::async(std::launch::async,[&]{return a->seek(0);});
        Release release_new{gate};
        check(await([&]{return BlenderLayerTestAccess::epoch(*a)>previous_epoch+1;}),"replacement exact invalidated held publication");
        gate->release();gate->done();
        check(!old_seek.get(),"superseded exact request reports cancellation");check(exact.get(),"new exact request published after filter fence");
        expected(*a,0xffff0000);ticks(screen,*a,*b,0xffff0000,ns,6);
    }
    // Reopen while an old result is retained; generation handles and old
    // filtered work cannot retire the replacement's published frame.
    const auto old_part=a->parts()[0].id;
    {
        Held held(*a);auto old=std::async(std::launch::async,[&]{return a->seek(.9);});Release release{held.gate};held.gate->wait();
        setup(*b,file);b->play(); // shared graphics owner remains available
        check(a->open(file.c_str()),"reopen during stalled old result");
        held.release();check(!old.get(),"reopen cancels old exact");
        check(!a->setControls(old_part,{}),"reopen invalidates old handles");
        check(a->selectCamera(a->cameras()[0].node)&&a->selectClip(a->clips()[0].id)&&a->seek(0),"replacement exact setup");
        expected(*a,0xffff0000);ticks(screen,*a,*b,0xffff0000,ns,6);
    }
    // Repeat the publication fence for all remaining lifecycle changes while
    // the normal worker still borrows its filter input, rather than only while
    // a completed render is delayed.
    for(const std::string action:{"reopen","resize","close"}) {
        a->pause();check(a->seek(0),"prepare lifecycle filter fence");
        auto gate=std::make_shared<Gate>();StallFilter filter(gate);
        auto* instance=filter.apply(a.get());check(instance,"lifecycle held filter");
        {
            struct Cleanup {BlenderLayer& layer;std::shared_ptr<Gate> gate;FilterInstance* filter;~Cleanup(){gate->release();std::lock_guard lock(layer.filters);delete filter;}} cleanup{*a,gate,instance};
            gate->wait();const auto epoch=BlenderLayerTestAccess::epoch(*a),other=b->frameInfo().request;
            auto operation=std::async(std::launch::async,[&] {
                if(action=="reopen")return a->open(file.c_str());
                if(action=="resize")return a->resize(128,96);
                a->close();return true;
            });Release release{gate};
            check(await([&]{return BlenderLayerTestAccess::epoch(*a)>epoch;}),"lifecycle invalidated held filter before waiting");
            check(await([&]{return b->frameInfo().request>other;}),"other layer progressed during lifecycle held filter");
            gate->release();gate->done();check(operation.get(),"lifecycle operation settled after filter release");
        }
        if(action=="close") {check(!FrameAccess::layer(*a),"held-filter close retires frame");setup(*a,file);check(a->start()==0,"restart closed native worker");}
        else if(action=="reopen") {check(a->selectCamera(a->cameras()[0].node)&&a->selectClip(a->clips()[0].id)&&a->seek(0),"restore reopened authored view");}
        else check(a->seek(0),"resized filter timeline");
        expected(*a,0xffff0000);ticks(screen,*a,*b,0xffff0000,ns,3);
    }
    {
        Held held(*a);auto old=std::async(std::launch::async,[&]{return a->seek(.9);});Release release{held.gate};held.gate->wait();
        auto resize=std::async(std::launch::async,[&]{return a->resize(192,96);});
        Release release_resize{held.gate};
        check(old.wait_for(1s)==std::future_status::ready&&!old.get(),"resize cancels old exact before release");
        held.release();check(resize.get(),"resize exact new target");
        check(FrameAccess::layer(*a)->layout.width==192,"resized lease layout");
        check(a->seek(0),"resized exact timeline");expected(*a,0xffff0000);
        ticks(screen,*a,*b,0xffff0000,ns,6);
    }
    {
        Held held(*a);auto old=std::async(std::launch::async,[&]{return a->seek(.9);});Release release{held.gate};held.gate->wait();
        const auto previous=b->frameInfo().request;a->close();
        check(!FrameAccess::layer(*a)&&!a->opened,"close retires frame immediately");
        check(!old.get(),"close cancels exact wait");
        check(await([&]{return b->frameInfo().request>previous;}),"other layer continues during close");held.release();
    }
    screen.rem_layer(a.get());screen.rem_layer(b.get());b->stop();
    const auto stats=a->statistics();check(stats.stale>0&&stats.coalesced>0,"observed stale discard and coalescing");
    std::cout<<"native requested="<<stats.requested<<" rendered="<<stats.rendered<<" published="<<stats.published<<" coalesced="<<stats.coalesced<<" stale="<<stats.stale<<" repeats="<<stats.repeated<<'\n';
    a.reset();b.reset();lifecycle_races(file,ns);
    auto upper=file.parent_path()/"native.GLB";
    std::filesystem::copy_file(file,upper,std::filesystem::copy_options::overwrite_existing);
    for(auto path:{file,upper}) {
        std::string name=path.string();std::unique_ptr<Layer> dispatched(context.open(name.data(),128,96));
        check(dynamic_cast<BlenderLayer*>(dispatched.get())&&FrameAccess::layer(*dispatched),"Context GLB dispatch publishes a native frame");
    }
    const auto many_file=file.parent_path()/"native-many.glb";
    auto many=make(ns);setup(*many,many_file);check(many->parts().size()==204,"multi-node snapshot regression");
    PartControls sparse;sparse.visible=false;check(many->setControls(many->parts()[0].id,sparse)&&many->seek(.5),"one sparse snapshot evaluation");
    check(many->clearControls(many->parts()[0].id)&&many->seek(.5),"one cleared snapshot evaluation");
    many.reset();benchmark(file,ns);
}
}
int main(int argc,char** argv) {
    try {check(argc==3,"source and derived directories required");
        if(std::string(argv[1])=="--expect-no-context") {
            Context context;std::atomic<long long> ns{};auto layer=make(ns);
            check(!layer->open(argv[2])&&layer->lastError().find("EglContext:")!=std::string::npos,"native named missing-context error");
            std::cout<<"native unavailable EGL: "<<checks<<" checks passed; 1 executed, 0 failed, 0 skipped\n";return 0;
        }
        run(std::filesystem::path(argv[2])/"native.glb");
        std::cout<<"blender-layer-native: "<<checks<<" checks passed; 1 executed, 0 failed, 0 skipped; held=0 inflight=0\n";
    }catch(const std::exception& e){std::cerr<<"check "<<checks<<": "<<e.what()<<'\n';return 1;}
}
