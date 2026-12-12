#include "blender_backend.hpp"

#include <EGL/egl.h>
#include <threepp/canvas/EglContext.hpp>
#include <threepp/renderers/GLRenderer.hpp>
#include <threepp/renderers/RenderTarget.hpp>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <thread>
#include <chrono>

namespace freej::blender {
namespace {
int dimension(unsigned value) {
    if (!value || value > static_cast<unsigned>(std::numeric_limits<int>::max()))
        throw std::invalid_argument("render dimensions must be positive signed integers");
    return static_cast<int>(value);
}
std::vector<std::uint32_t> normalize_rgba(const std::vector<unsigned char>& bottom_up,
                                         unsigned width, unsigned height) {
    std::vector<std::uint32_t> result(static_cast<std::size_t>(width) * height);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const auto offset = (static_cast<std::size_t>(height - y - 1) * width + x) * 4;
            const unsigned alpha = bottom_up[offset + 3];
            std::uint32_t pixel = alpha << 24;
            if (alpha) {
                // Normal source-over GL blending into clear produces associated
                // RGB. Convert once, after RGBA8 quantization, for FreeJ.
                for (unsigned channel = 0; channel < 3; ++channel) {
                    const unsigned straight = std::min(255u, (bottom_up[offset + channel] * 255u + alpha / 2) / alpha);
                    pixel |= straight << (16 - channel * 8);
                }
            }
            result[static_cast<std::size_t>(y) * width + x] = pixel;
        }
    }
    return result;
}
} // namespace

namespace {
struct Device {
    threepp::EglContext context;
    threepp::GLRenderer renderer;
    bool software;
    const std::thread::id owner=std::this_thread::get_id();
    ~Device() { if(std::this_thread::get_id()!=owner) std::terminate(); }
    Device(unsigned w,unsigned h,bool allow_software)
        : context({dimension(w),dimension(h),-1,!allow_software,false}),
          renderer(std::pair{dimension(w),dimension(h)},{false}), software(allow_software) {
        if (eglGetCurrentContext()==EGL_NO_CONTEXT) throw std::runtime_error("EGL has no current context");
        renderer.toneMapping=threepp::ToneMapping::None;
        renderer.outputColorSpace=threepp::ColorSpace::sRGB;
        renderer.setClearColor(threepp::Color(0),0);
    }
};
std::shared_ptr<Device> device(unsigned w,unsigned h,bool software) {
    // All native sessions use one designated thread. Weak ownership permits
    // the final layer to release the driver on that thread, without a leak.
    static thread_local std::weak_ptr<Device> current;
    auto shared=current.lock();
    if (!shared) { shared=std::make_shared<Device>(w,h,software); current=shared; }
    if (!software && shared->software) throw std::runtime_error("software EGL requires explicit opt-in");
    return shared;
}
}
struct OffscreenRenderer::Impl {
    // Targets die before the last shared context/renderer on their owner.
    std::shared_ptr<Device> gpu;
    threepp::RenderTarget target;
    unsigned width, height;
    std::vector<unsigned char> rgba;
    double readback_ms{};
    const std::thread::id owner=std::this_thread::get_id();
    ~Impl() {
        if(std::this_thread::get_id()!=owner) std::terminate();
        // The shared renderer must not retain a pointer to a retired target.
        if(gpu->renderer.getRenderTarget()==&target) gpu->renderer.setRenderTarget(nullptr);
    }

    Impl(unsigned w, unsigned h, bool software)
        : gpu(device(w,h,software)),
          target(w, h, options()), width(w), height(h) {
        if (static_cast<std::size_t>(w) > std::numeric_limits<std::size_t>::max() / 4 / h)
            throw std::invalid_argument("render dimensions exceed RGBA buffer size");
        rgba.resize(static_cast<std::size_t>(w) * h * 4);
        target.displayTarget = true;
    }
    static threepp::RenderTarget::Options options() {
        threepp::RenderTarget::Options result;
        result.format = threepp::Format::RGBA;
        result.type = threepp::Type::UnsignedByte;
        result.encoding = threepp::ColorSpace::sRGB;
        result.depthBuffer = true;
        result.stencilBuffer = false;
        result.samples = 0;
        return result;
    }
};

OffscreenRenderer::OffscreenRenderer(unsigned width, unsigned height, bool allow_software)
    try : impl_(std::make_unique<Impl>(width, height, allow_software)) {}
    catch (const std::exception& error) {
        throw std::runtime_error(std::string("Blender backend: ") + error.what());
    }
OffscreenRenderer::~OffscreenRenderer() = default;
std::string OffscreenRenderer::renderer_name() const { return impl_->gpu->context.renderer(); }
std::uintptr_t OffscreenRenderer::context_id() const { return reinterpret_cast<std::uintptr_t>(eglGetCurrentContext()); }
double OffscreenRenderer::readback_ms() const { return impl_->readback_ms; }

void OffscreenRenderer::resize(unsigned width, unsigned height) {
    dimension(width); dimension(height);
    if (static_cast<std::size_t>(width) > std::numeric_limits<std::size_t>::max() / 4 / height)
        throw std::invalid_argument("render dimensions exceed RGBA buffer size");
    std::vector<unsigned char> rgba(static_cast<std::size_t>(width) * height * 4);
    impl_->gpu->context.makeCurrent();
    impl_->target.setSize(width, height);
    impl_->width = width; impl_->height = height;
    impl_->rgba.swap(rgba);
}

std::vector<std::uint32_t> OffscreenRenderer::render(threepp::Object3D& scene, threepp::Camera& camera) {
    impl_->gpu->context.makeCurrent();
    impl_->gpu->renderer.setRenderTarget(&impl_->target);
    impl_->gpu->renderer.clear(true, true, false);
    impl_->gpu->renderer.render(scene, camera);
    const auto started=std::chrono::steady_clock::now();
    impl_->gpu->renderer.readPixels({0, 0}, {static_cast<int>(impl_->width), static_cast<int>(impl_->height)},
                              threepp::Format::RGBA, impl_->rgba.data());
    impl_->readback_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    return normalize_rgba(impl_->rgba, impl_->width, impl_->height);
}

} // namespace freej::blender
