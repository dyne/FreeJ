#include "blender_raster.hpp"
#include "blender_backend.hpp"
#include "blender_scene_runtime.hpp"

#include <threepp/cameras/PerspectiveCamera.hpp>
#include <threepp/cameras/OrthographicCamera.hpp>
#include <threepp/lights/HemisphereLight.hpp>
#include <threepp/lights/DirectionalLight.hpp>
#include <threepp/lights/PointLight.hpp>
#include <threepp/lights/SpotLight.hpp>
#include <threepp/math/Box3.hpp>
#include <threepp/math/Sphere.hpp>
#include <threepp/scenes/Scene.hpp>
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <thread>
#include <cmath>
#include <stdexcept>
#include <algorithm>

namespace freej::blender {
namespace {
void target_size(unsigned w, unsigned h) {
    if (!w || !h || w > 8192 || h > 8192 || std::uint64_t(w) * h > 64*1024*1024)
        throw std::invalid_argument("Blender target must be 1..8192, at most 64 megapixels");
}
struct View {
    // Reverse destruction leaves the context alive until every scene/GL object
    // has been retired. This entire object is born and dies on the worker.
    OffscreenRenderer renderer;
    Scene::Now now;
    Scene scene;
    std::shared_ptr<threepp::Scene> root;
    std::shared_ptr<threepp::Camera> selected;
    std::optional<Handle> camera_node;
    threepp::Sphere rest_bounds;
    unsigned width, height;

    View(unsigned w, unsigned h, bool software, Scene::Now clock)
        : renderer(w,h,software), now(std::move(clock)), scene(now), width(w), height(h) {}

    void fitted() {
        // A 45-degree vertical FOV, 10% sphere margin, +Z viewing direction.
        // Fit the narrower FOV so every transformed rest-bound corner fits.
        const double half = std::min(std::atan(std::tan(M_PI/8) * width/height), M_PI/8);
        const double radius = std::max(double(rest_bounds.radius), .01);
        const double distance = radius * 1.1 / std::sin(half);
        auto camera = threepp::PerspectiveCamera::create(45, float(width)/height,
            std::max(.001, distance-radius*1.2), distance+radius*1.2);
        camera->position.copy(rest_bounds.center);
        camera->position.z += distance;
        selected = camera;
    }
    void projection() {
        if (!camera_node) { fitted(); return; }
        const auto& cameras = scene.cameras();
        const auto it = std::find_if(cameras.begin(),cameras.end(),[&](const auto& c) { return c.node == *camera_node; });
        if (it == cameras.end()) throw std::runtime_error("stale Blender camera");
        const auto& c = *it;
        if (c.perspective) {
            auto camera = threepp::PerspectiveCamera::create();
            camera->nearPlane=c.near; camera->farPlane=c.far;
            const double top=c.near*std::tan(c.yfov/2);
            const double right=top*(c.aspect ? c.aspect : double(width)/height);
            camera->projectionMatrix.makePerspective(-right,right,top,-top,c.near,c.far);
            // glTF permits an infinite far plane; avoid inf/inf in Matrix4.
            if (std::isinf(c.far)) {
                camera->projectionMatrix.elements[10]=-1;
                camera->projectionMatrix.elements[14]=-2*c.near;
            }
            selected=camera;
        } else {
            auto camera=threepp::OrthographicCamera::create(-c.xmag,c.xmag,c.ymag,-c.ymag,c.near,c.far);
            selected=camera;
        }
        selected->projectionMatrixInverse.copy(selected->projectionMatrix).invert();
        selected->matrixAutoUpdate=false;
    }
    void prepare() {
        auto candidate=threepp::Scene::create();
        candidate->add(scene.runtime().model.scene);
        scene.runtime().model.scene->updateMatrixWorld(true);
        threepp::Box3 bounds;
        bounds.setFromObject(*scene.runtime().model.scene);
        bounds.getBoundingSphere(rest_bounds);
        if (bounds.isEmpty() || !std::isfinite(rest_bounds.radius)) {
            rest_bounds.center.set(0,0,0); rest_bounds.radius=1;
        }
        // A neutral preview rig only when the selected scene has no authored
        // lights: white sky/ground .6 plus white directional 2 from +Z. Materials,
        // textures and depth use the normal renderer path; alpha stays clear.
        if (scene.lights().empty()) {
            candidate->add(threepp::HemisphereLight::create(0xffffff,0xffffff,.6f));
            auto light=threepp::DirectionalLight::create(0xffffff,2.f);
            light->position.set(0,0,1); candidate->add(light);
        } else for (const auto& definition : scene.lights()) {
            const threepp::Color color(definition.color[0],definition.color[1],definition.color[2]);
            std::shared_ptr<threepp::Light> light;
            std::shared_ptr<threepp::Object3D> target;
            if (definition.kind==LightDefinition::Kind::directional) {
                auto d=threepp::DirectionalLight::create(color,definition.intensity);
                target=std::make_shared<threepp::Object3D>(); d->setTarget(*target); light=d;
            } else if (definition.kind==LightDefinition::Kind::point) {
                light=threepp::PointLight::create(color,definition.intensity,definition.range,2);
            } else {
                auto s=threepp::SpotLight::create(color,definition.intensity,definition.range,
                    definition.outer_cone,1-definition.inner_cone/definition.outer_cone,2);
                target=std::make_shared<threepp::Object3D>(); s->setTarget(*target); light=s;
            }
            // Attach in local space to the *source* node. Parents, evaluated
            // animation, scale and visibility then use the regular scene graph.
            light->position.set(0,0,0);
            auto node=scene.runtime().model.nodes.at(definition.node.index);
            node->add(light);
            if (target) { target->position.set(0,0,-1); node->add(target); }
        }
        root=std::move(candidate); camera_node.reset(); projection();
    }
    bool open(const std::filesystem::path& path, std::string& error) {
        Scene candidate(now);
        if (!candidate.open(path,error)) return false;
        const auto old_root=root;
        const auto old_selected=selected;
        const auto old_camera=camera_node;
        const auto old_bounds=rest_bounds;
        std::swap(scene.runtime(),candidate.runtime());
        try { prepare(); }
        catch(const std::exception& e) {
            std::swap(scene.runtime(),candidate.runtime());
            root=old_root; selected=old_selected; camera_node=old_camera; rest_bounds=old_bounds;
            error=e.what(); return false;
        }
        return true;
    }
    RasterFrame draw(double seconds,bool evaluate=true) {
        if (!root) throw std::runtime_error("Blender scene is not open");
        if(evaluate) seconds=scene.sample(seconds);
        if (camera_node) {
            const auto pose=scene.pose(*camera_node);
            if (!pose) throw std::runtime_error("stale Blender camera");
            for (int i=0;i<16;++i) selected->matrix->elements[i]=pose->world[i];
            selected->matrixWorldNeedsUpdate=true;
        }
        auto pixels=renderer.render(*root,*selected);
        return {width,height,scene.generation(),seconds,std::move(pixels),renderer.readback_ms()};
    }
};
} // namespace

namespace {
class RenderThread {
public:
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::function<void()>> jobs;
    bool stopping{};
    std::thread worker;

    RenderThread() {
        worker=std::thread([this] {
            for (;;) {
                std::function<void()> job;
                {
                    std::unique_lock lock(mutex);
                    changed.wait(lock,[&] { return stopping || !jobs.empty(); });
                    if (jobs.empty()) break;
                    job=std::move(jobs.front()); jobs.pop_front();
                }
                job(); // packaged tasks retain exceptions for the caller
            }
        });
    }
    ~RenderThread() {
        { std::lock_guard lock(mutex); stopping=true; }
        changed.notify_one(); worker.join();
    }
    template<class F> auto call(F f) {
        using Result=std::invoke_result_t<F>;
        if (std::this_thread::get_id()==worker.get_id()) return f();
        auto job=std::make_shared<std::packaged_task<Result()>>(std::move(f));
        auto result=job->get_future();
        {
            std::lock_guard lock(mutex);
            jobs.emplace_back([job] { (*job)(); });
        }
        changed.notify_one(); return result.get();
    }
};
std::shared_ptr<RenderThread> render_thread() {
    static auto thread=std::make_shared<RenderThread>();
    return thread;
}
}
struct RasterSession::Impl {
    std::shared_ptr<RenderThread> thread=render_thread();
    std::unique_ptr<View> view;
    Impl(unsigned w,unsigned h,bool software,Scene::Now now) {
        target_size(w,h);
        thread->call([&] { view=std::make_unique<View>(w,h,software,std::move(now)); });
    }
    ~Impl() { thread->call([&] { view.reset(); }); }
    template<class F> auto call(F f) { return thread->call([&] { return f(*view); }); }
};
RasterSession::RasterSession(unsigned w,unsigned h,bool software,Scene::Now now)
    : impl_(std::make_unique<Impl>(w,h,software,std::move(now))) {}
RasterSession::~RasterSession()=default;
bool RasterSession::open(const std::filesystem::path& path,std::string& error) {
    return impl_->call([&](View& v) { return v.open(path,error); });
}
void RasterSession::close() {
    impl_->call([](View& v) { v.root.reset(); v.selected.reset(); v.camera_node.reset();
        // Release source GPU resources now, on the context owner.
        v.scene.runtime()=SceneRuntime{}; });
}
void RasterSession::edit(const std::function<void(Scene&)>& f) { impl_->call([&](View& v) { f(v.scene); }); }
bool RasterSession::camera(std::optional<Handle> id,std::string& error) {
    return impl_->call([&](View& v) {
        if (!v.root) { error="Blender scene is not open"; return false; }
        if (id && std::none_of(v.scene.cameras().begin(),v.scene.cameras().end(),[&](auto& c) { return c.node==*id; })) {
            error="invalid or stale Blender camera"; return false;
        }
        v.camera_node=id; v.projection(); error.clear(); return true;
    });
}
void RasterSession::resize(unsigned w,unsigned h) {
    target_size(w,h);
    impl_->call([=](View& v) { v.renderer.resize(w,h); v.width=w; v.height=h; if (v.root) v.projection(); });
}
RasterFrame RasterSession::render(std::optional<double> seconds) {
    return impl_->call([=](View& v) {
        std::string error;
        if (seconds && !v.scene.seek(*seconds,error)) throw std::runtime_error(error);
        const double sampled=v.scene.playhead(); // exactly one clock snapshot
        return v.draw(sampled);
    });
}
RasterFrame RasterSession::sample(double seconds) { return impl_->call([=](View& v) { return v.draw(seconds); }); }
RasterFrame RasterSession::snapshot(std::uint64_t generation,std::optional<Handle> clip,
    const std::map<std::uint32_t,PartControls>& controls,std::optional<Handle> camera,double seconds) {
    return impl_->call([&](View& v) {
        if(camera && std::none_of(v.scene.cameras().begin(),v.scene.cameras().end(),[&](auto& c){return c.node==*camera;}))
            throw std::invalid_argument("invalid or stale Blender snapshot camera");
        const auto before=v.scene.pose_evaluations();
        const double sampled=v.scene.sample_snapshot(generation,clip,controls,seconds);
        v.camera_node=camera;v.projection();
        auto frame=v.draw(sampled,false);
        frame.pose_evaluations=v.scene.pose_evaluations()-before;
        return frame;
    });
}
std::string RasterSession::renderer_name() { return impl_->call([](View& v) { return v.renderer.renderer_name(); }); }
std::uintptr_t RasterSession::context_id() { return impl_->call([](View& v) { return v.renderer.context_id(); }); }
} // namespace freej::blender
