#include <blender_layer.h>
#ifdef FREEJ_WITH_BLENDER
#include "media/blender_raster.hpp"
#include "media/blender_transport_clock.hpp"
#include "blender_layer_test.h"
#include "blender_layer_js.h"
#include <factory.h>
#include <condition_variable>
#include <thread>
#include <mutex>
#include <map>
#include <cmath>
#include <limits>
#include <algorithm>
#include <utility>
#include <stdexcept>
#include <cstdlib>

using namespace freej::blender;
namespace {
bool size_ok(unsigned w,unsigned h) { return w && h && w<=8192 && h<=8192 && std::uint64_t(w)*h<=64*1024*1024; }
void* make_blender() {
    const auto* software=std::getenv("LIBGL_ALWAYS_SOFTWARE");
    return static_cast<Layer*>(new BlenderLayer(BlenderLayer::Clock::now,software && std::string(software)=="1"));
}
}
void register_blender_layer() {
    static const int registered=Factory<Layer>::register_instantiator("BlenderLayer","egl",make_blender);
    (void)registered;
}
struct BlenderLayer::State {
    struct Request {
        FrameInfo info;
        bool exact{};
        std::optional<Handle> clip,camera;
        std::map<std::uint32_t,PartControls> controls;
        std::shared_ptr<RasterSession> session;
        Clock::time_point requested_at;
    };
    struct Ready { Request request; RasterFrame frame; };
    BlenderLayer& owner;
    Now now;
    bool software;
    mutable std::mutex mutex;
    std::mutex publication; // only producers; never held while waiting for GL
    std::condition_variable changed;
    std::thread dispatcher;
    bool stopping{}, changing{};
    std::uint64_t epoch{},revision{},sequence{},failed{},generation{};
    unsigned width{},height{};
    std::optional<Handle> clip,camera;
    TransportClock clock;
    std::map<std::uint32_t,PartControls> overrides;
    std::vector<Part> parts;
    std::vector<Clip> clips;
    std::vector<CameraDefinition> cameras;
    std::shared_ptr<RasterSession> session;
    std::optional<Request> pending;
    std::shared_ptr<const Ready> ready;
    FrameInfo published;
    Statistics stats;
    std::string error,renderer;
    std::vector<std::uint32_t> filter_input;
    std::function<void()> after_render;
    std::function<void()> before_open_commit,before_resize_commit;

    State(BlenderLayer& owner,Now now,bool software):owner(owner),now(std::move(now)),software(software) {}
    double duration() const {
        if(!clip) return 0;
        const auto i=std::find_if(clips.begin(),clips.end(),[&](auto& c){return c.id==*clip;});
        return i==clips.end()?0:i->duration;
    }
    bool valid(Handle id) const { return session && std::any_of(parts.begin(),parts.end(),[&](auto& p){return p.id==id;}); }
    bool owns_resize(std::uint64_t token,const std::shared_ptr<RasterSession>& source) const {
        return changing && epoch==token && session==source;
    }
    Request snapshot(bool exact) {
        const auto time=now();
        return {{epoch,revision,generation,++sequence,width,height,
                 clock.position(time,duration()),0,0},exact,clip,camera,overrides,session,Clock::now()};
    }
    Request queue(bool exact) { // mutex held; at most one waiting request
        if(changing) return {};
        if(pending && pending->exact && !exact && pending->info.epoch==epoch && pending->session==session) {
            ++stats.coalesced;return *pending;
        }
        auto request=snapshot(exact);
        ++stats.requested;
        if(pending) ++stats.coalesced;
        pending=request; changed.notify_all(); return request;
    }
    bool wait(const Request& request) {
        std::unique_lock lock(mutex);
        changed.wait(lock,[&] { return stopping || epoch!=request.info.epoch ||
            failed>=request.info.request || published.request>=request.info.request; });
        if(epoch==request.info.epoch && published.request>=request.info.request) return true;
        if(epoch==request.info.epoch && error.empty())error="Blender frame request cancelled";
        return false;
    }
    void run() {
        for(;;) {
            Request request; std::function<void()> hook;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock,[&]{return stopping || pending.has_value();});
                if(stopping) return;
                request=std::move(*pending); pending.reset(); hook=after_render;
            }
            try {
                const auto started=Clock::now();
                auto result=request.session->snapshot(request.info.scene,request.clip,request.controls,request.camera,request.info.seconds);
                if(result.pose_evaluations!=1) throw std::runtime_error("Blender request must evaluate one pose");
                if(result.width!=request.info.width || result.height!=request.info.height || result.generation!=request.info.scene)
                    throw std::runtime_error("Blender render request cancelled by source/target change");
                request.info.seconds=result.seconds;
                request.info.readback_ms=result.readback_ms;
                request.info.render_ms=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
                if(hook) hook(); // delayed result, no graphics/Layer locks
                {
                    std::lock_guard lock(mutex);
                    ++stats.rendered;
                    if(epoch!=request.info.epoch || session!=request.session || changing) { ++stats.stale; continue; }
                    ready=std::make_shared<Ready>(Ready{request,std::move(result)});
                }
                owner.publishReady();
                {
                    std::lock_guard lock(mutex);
                    if(epoch==request.info.epoch && revision>request.info.revision && !pending && !changing) queue(false);
                }
            } catch(const std::exception& e) {
                std::lock_guard lock(mutex);
                if(epoch==request.info.epoch) { error=e.what(); failed=request.info.request; changed.notify_all(); }
            }
        }
    }
};
BlenderLayer::BlenderLayer(Now now,bool software):state_(std::make_unique<State>(*this,std::move(now),software)) {
    if(!state_->now) throw std::invalid_argument("BlenderLayer requires a monotonic clock");
    set_name("Blender"); type=UNKNOWN;
    jsclass=&blender_layer_class;
    state_->dispatcher=std::thread([this]{state_->run();});
}
BlenderLayer::~BlenderLayer() {
    close();
    { std::lock_guard lock(state_->mutex); state_->stopping=true; state_->pending.reset(); state_->changed.notify_all(); }
    state_->dispatcher.join();
}
bool BlenderLayer::init(int w,int h,int bpp) {
    if(w<=0 || h<=0 || !size_ok(w,h) || (bpp && bpp!=32)) return false;
    std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
    if(opened || screen || is_running() || state_->changing) return false;
    state_->width=w; state_->height=h;
    return Layer::init(w,h,32);
}
bool BlenderLayer::open(const char* path) {
    unsigned w,h; std::uint64_t epoch; Now now; bool software; std::function<void()> before_commit;
    {
        std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
        if(state_->changing) {state_->error="Blender resize in progress";return false;}
        w=state_->width;h=state_->height;epoch=state_->epoch;now=state_->now;software=state_->software;
        before_commit=state_->before_open_commit;
    }
    const auto still_current=[&] {return epoch==state_->epoch && !state_->changing && w==state_->width && h==state_->height;};
    try {
        auto session=std::make_shared<RasterSession>(w,h,software,std::move(now));
        std::string diagnostic;
        if(!session->open(path?path:"",diagnostic)) { std::lock_guard lock(state_->mutex); if(still_current())state_->error=diagnostic; return false; }
        std::vector<Part> parts; std::vector<Clip> clips; std::vector<CameraDefinition> cameras;
        session->edit([&](Scene& scene){parts=scene.parts();clips=scene.clips();cameras=scene.cameras();});
        auto frame=session->render(0); auto renderer=session->renderer_name();
        // Allocate publication storage before replacing the active source.
        auto candidate=std::make_shared<State::Ready>();
        candidate->frame=std::move(frame);
        if(before_commit)before_commit(); // no Layer/State/graphics lock held
        std::shared_ptr<RasterSession> retired; State::Request request;
        {
            std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
            if(!still_current() || geo.w!=w || geo.h!=h) return false;
            request={{state_->epoch+1,state_->revision+1,candidate->frame.generation,state_->sequence+1,w,h,0,0,0},
                     true,{},{},{},session,Clock::now()};
            candidate->request=request;
            retired=std::exchange(state_->session,session);
            state_->parts=std::move(parts); state_->clips=std::move(clips); state_->cameras=std::move(cameras);
            state_->generation=candidate->frame.generation;
            state_->clock={}; state_->clip.reset(); state_->camera.reset(); state_->overrides.clear();
            ++state_->epoch; ++state_->revision; ++state_->sequence; state_->pending.reset(); state_->error.clear(); state_->renderer=std::move(renderer);
            opened=true; set_filename(path?path:"");
            state_->ready=std::move(candidate);
            state_->changed.notify_all();
        }
        publishReady();
        std::lock_guard lock(state_->mutex);
        const bool published=state_->epoch==request.info.epoch && state_->published.request>=request.info.request;
        if(!published && state_->epoch==request.info.epoch)state_->error="Blender open publication cancelled";
        return published;
    } catch(const std::exception& e) { std::lock_guard lock(state_->mutex); if(still_current())state_->error=e.what(); return false; }
}
void BlenderLayer::close() {
    std::shared_ptr<RasterSession> retired;
    {
        std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
        ++state_->epoch; opened=false; state_->changing=false; state_->pending.reset(); state_->ready.reset();
        retired=std::move(state_->session); state_->parts.clear(); state_->clips.clear(); state_->cameras.clear();
        state_->generation=0;
        state_->overrides.clear(); state_->clip.reset(); state_->camera.reset(); state_->clock={};
        clear_frame(); state_->changed.notify_all();
    }
    stop(); // filters may finish; their final predicate rejects this epoch
    {
        std::lock_guard producer(state_->publication);
        std::vector<std::uint32_t>().swap(state_->filter_input);
    }
}
bool BlenderLayer::resize(unsigned w,unsigned h) {
    if(!size_ok(w,h)) return false;
    std::shared_ptr<RasterSession> session; std::uint64_t epoch;unsigned old_width,old_height;
    std::function<void()> before_commit;
    {
        std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
        if(!opened || state_->changing) return false;
        state_->changing=true; epoch=++state_->epoch; session=state_->session;
        old_width=state_->width;old_height=state_->height;before_commit=state_->before_resize_commit;
        state_->error.clear();
        state_->pending.reset(); state_->changed.notify_all();
    }
    try {session->resize(w,h);if(before_commit)before_commit();}
    catch(const std::exception& e) {
        {
            std::lock_guard lock(state_->mutex);
            if(!state_->owns_resize(epoch,session))return false;
        }
        std::string diagnostic=e.what();
        // A failure after target allocation must preserve the published source
        // geometry too. Rollback waits happen outside Layer/State locks. A
        // close/reopen may cancel this owner while the old target is restored.
        try {session->resize(old_width,old_height);}
        catch(const std::exception& rollback) {diagnostic+="; target restore failed: ";diagnostic+=rollback.what();}
        std::lock_guard lock(state_->mutex);
        if(state_->owns_resize(epoch,session)) {state_->changing=false;state_->error=std::move(diagnostic);state_->changed.notify_all();}
        return false;
    }
    State::Request request;
    {
        std::lock_guard producer(state_->publication);
        std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
        if(!state_->owns_resize(epoch,session))return false;
        clear_frame(); state_->ready.reset(); geo.init(w,h,32); need_crop=true;
        state_->width=w; state_->height=h; state_->changing=false; ++state_->revision;
        state_->error.clear();
        { std::lock_guard filters_lock(filters); for(auto* f=filters.begin();f;f=static_cast<FilterInstance*>(f->next)) f->prepare_frame(w,h); }
        request=state_->queue(true);
    }
    return state_->wait(request);
}
void BlenderLayer::requestLive() {
    std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
    if(opened && !state_->changing && state_->clock.playing && !(state_->pending && state_->pending->exact)) state_->queue(false);
}
void BlenderLayer::publishReady() {
    std::lock_guard producer(state_->publication);
    std::shared_ptr<const State::Ready> ready;
    { std::lock_guard lock(state_->mutex); ready=state_->ready; }
    if(!ready) return;
    state_->filter_input=ready->frame.pixels;
    publish_frame_if(state_->filter_input.data(),[&] {
        std::lock_guard lock(state_->mutex);
        const auto& info=ready->request.info;
        if(!opened || state_->changing || info.epoch!=state_->epoch || info.width!=geo.w || info.height!=geo.h ||
           ready->frame.generation!=info.scene || info.scene!=state_->generation ||
           ready->request.session!=state_->session || info.request<state_->published.request) { ++state_->stats.stale; return false; }
        return true;
    },[&] {
        std::lock_guard lock(state_->mutex);
        const auto& info=ready->request.info;
        if(info.request==state_->published.request) ++state_->stats.repeated;
        state_->published=info;
        state_->published.end_to_end_ms=std::chrono::duration<double,std::milli>(Clock::now()-ready->request.requested_at).count();
        ++state_->stats.published; state_->changed.notify_all();
    });
}
void* BlenderLayer::feed() { return nullptr; } // custom loop publishes with epoch fence
void BlenderLayer::thread_loop() { requestLive(); publishReady(); fps.calc(); fps.delay(); }
std::vector<Part> BlenderLayer::parts() const { std::lock_guard lock(state_->mutex);return state_->parts; }
std::vector<Clip> BlenderLayer::clips() const { std::lock_guard lock(state_->mutex);return state_->clips; }
std::vector<CameraDefinition> BlenderLayer::cameras() const { std::lock_guard lock(state_->mutex);return state_->cameras; }
bool BlenderLayer::selectClip(Handle id) {
    std::lock_guard<Layer> layer(*this); std::lock_guard lock(state_->mutex);
    if(state_->changing) {state_->error="Blender resize in progress";return false;}
    if(!state_->session || std::none_of(state_->clips.begin(),state_->clips.end(),[&](auto& c){return c.id==id;})) { state_->error="invalid or stale clip";return false; }
    state_->clip=id; state_->clock.playing=false; state_->clock.seek(0,state_->now(),state_->duration());
    ++state_->epoch; ++state_->revision; state_->queue(false); return true;
}
bool BlenderLayer::selectClip(const std::string& name) {
    const auto inventory=clips(); std::optional<Handle> id;
    for(auto& c:inventory) if(c.name==name) { if(id) {std::lock_guard lock(state_->mutex);state_->error="ambiguous clip name";return false;} id=c.id; }
    if(id) return selectClip(*id);
    std::lock_guard lock(state_->mutex);state_->error="clip name not found";return false;
}
bool BlenderLayer::selectCamera(std::optional<Handle> id) {
    std::lock_guard<Layer> layer(*this);std::lock_guard lock(state_->mutex);
    if(!state_->session || (id && std::none_of(state_->cameras.begin(),state_->cameras.end(),[&](auto& c){return c.node==*id;}))) {state_->error="invalid or stale camera";return false;}
    state_->camera=id; ++state_->revision;state_->queue(false);return true;
}
bool BlenderLayer::setControls(Handle id,const PartControls& controls) {
    std::lock_guard<Layer> layer(*this);std::lock_guard lock(state_->mutex);
    if(!state_->valid(id)) {state_->error="invalid or stale part";return false;}
    for(auto* values:{&controls.position,&controls.rotation,&controls.scale}) for(auto& v:*values)
        if(v && (!std::isfinite(*v) || std::abs(*v)>std::numeric_limits<float>::max())) {state_->error="controls must be finite floats";return false;}
    state_->overrides[id.index]=controls; ++state_->revision; state_->queue(false);return true;
}
std::optional<PartControls> BlenderLayer::controls(Handle id) const {
    std::lock_guard lock(state_->mutex);if(!state_->valid(id)) return {};
    const auto i=state_->overrides.find(id.index);return i==state_->overrides.end()?PartControls{}:i->second;
}
bool BlenderLayer::clearControls(Handle id) { return setControls(id,{}); }
void BlenderLayer::play() { std::lock_guard<Layer> layer(*this);std::lock_guard lock(state_->mutex);if(state_->session){state_->clock.play(state_->now());state_->queue(false);} }
void BlenderLayer::pause() { std::lock_guard<Layer> layer(*this);std::lock_guard lock(state_->mutex);if(state_->session){state_->clock.pause(state_->now(),state_->duration());++state_->revision;state_->queue(false);} }
void BlenderLayer::setLoop(bool value) { std::lock_guard<Layer> layer(*this);std::lock_guard lock(state_->mutex);state_->clock.looping(value,state_->now(),state_->duration());if(state_->session){++state_->revision;state_->queue(false);} }
bool BlenderLayer::playing() const {std::lock_guard lock(state_->mutex);return state_->clock.playing;}
double BlenderLayer::playhead() const {std::lock_guard lock(state_->mutex);return state_->clock.position(state_->now(),state_->duration());}
bool BlenderLayer::seek(double seconds) {
    State::Request request;
    {
        std::lock_guard<Layer> layer(*this);std::lock_guard lock(state_->mutex);
        if(!state_->session || state_->changing || !std::isfinite(seconds) || seconds<0) {state_->error="invalid seek or closed BlenderLayer";return false;}
        state_->clock.seek(seconds,state_->now(),state_->duration());++state_->epoch;++state_->revision;state_->error.clear();
        request=state_->queue(true);
    }
    return state_->wait(request);
}
BlenderLayer::FrameInfo BlenderLayer::frameInfo() const {std::lock_guard lock(state_->mutex);return state_->published;}
BlenderLayer::Statistics BlenderLayer::statistics() const {std::lock_guard lock(state_->mutex);return state_->stats;}
std::string BlenderLayer::lastError() const {std::lock_guard lock(state_->mutex);return state_->error;}
std::string BlenderLayer::rendererName() const {std::lock_guard lock(state_->mutex);return state_->renderer;}
void BlenderLayerTestAccess::afterRender(BlenderLayer& layer,std::function<void()> hook) {std::lock_guard lock(layer.state_->mutex);layer.state_->after_render=std::move(hook);}
void BlenderLayerTestAccess::tick(BlenderLayer& layer) {layer.requestLive();layer.publishReady();}
void BlenderLayerTestAccess::clock(BlenderLayer& layer,BlenderLayer::Now now) {std::lock_guard lock(layer.state_->mutex);if(!layer.state_->session)layer.state_->now=std::move(now);}
std::uint64_t BlenderLayerTestAccess::epoch(BlenderLayer& layer) {std::lock_guard lock(layer.state_->mutex);return layer.state_->epoch;}
bool BlenderLayerTestAccess::changing(BlenderLayer& layer) {std::lock_guard lock(layer.state_->mutex);return layer.state_->changing;}
void BlenderLayerTestAccess::beforeOpenCommit(BlenderLayer& layer,std::function<void()> hook) {std::lock_guard lock(layer.state_->mutex);layer.state_->before_open_commit=std::move(hook);}
void BlenderLayerTestAccess::beforeResizeCommit(BlenderLayer& layer,std::function<void()> hook) {std::lock_guard lock(layer.state_->mutex);layer.state_->before_resize_commit=std::move(hook);}
void BlenderLayerTestAccess::owner(BlenderLayer& layer,const std::function<void(std::thread::id,std::uintptr_t)>& f) {
    std::shared_ptr<RasterSession> session;
    {std::lock_guard lock(layer.state_->mutex);session=layer.state_->session;}
    if(session) session->edit([&](Scene&) {f(std::this_thread::get_id(),session->context_id());});
}
#endif
