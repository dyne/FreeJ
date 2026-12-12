#include "blender_backend.hpp"

#include <EGL/egl.h>
#include <threepp/canvas/EglContext.hpp>
#include <threepp/renderers/GLRenderer.hpp>
#include <threepp/renderers/RenderTarget.hpp>
#include <algorithm>
#include <limits>
#include <stdexcept>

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

struct OffscreenRenderer::Impl {
    // Destruction is reversed: keep the current context alive for GL cleanup.
    threepp::EglContext context;
    threepp::GLRenderer renderer;
    threepp::RenderTarget target;
    unsigned width, height;
    std::vector<unsigned char> rgba;

    Impl(unsigned w, unsigned h, bool software)
        : context({dimension(w), dimension(h), -1, !software, false}),
          renderer(std::pair{dimension(w), dimension(h)}, {false}),
          target(w, h, options()), width(w), height(h) {
        if (eglGetCurrentContext() == EGL_NO_CONTEXT)
            throw std::runtime_error("EGL has no current context");
        if (static_cast<std::size_t>(w) > std::numeric_limits<std::size_t>::max() / 4 / h)
            throw std::invalid_argument("render dimensions exceed RGBA buffer size");
        rgba.resize(static_cast<std::size_t>(w) * h * 4);
        target.displayTarget = true;
        renderer.toneMapping = threepp::ToneMapping::None;
        renderer.outputColorSpace = threepp::ColorSpace::sRGB;
        renderer.setClearColor(threepp::Color(0), 0);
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
std::string OffscreenRenderer::renderer_name() const { return impl_->context.renderer(); }

std::vector<std::uint32_t> OffscreenRenderer::render(threepp::Object3D& scene, threepp::Camera& camera) {
    impl_->context.makeCurrent();
    impl_->renderer.setRenderTarget(&impl_->target);
    impl_->renderer.clear(true, true, false);
    impl_->renderer.render(scene, camera);
    impl_->renderer.readPixels({0, 0}, {static_cast<int>(impl_->width), static_cast<int>(impl_->height)},
                              threepp::Format::RGBA, impl_->rgba.data());
    return normalize_rgba(impl_->rgba, impl_->width, impl_->height);
}

} // namespace freej::blender
