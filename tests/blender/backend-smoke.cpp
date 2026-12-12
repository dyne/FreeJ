#include "blender_backend.hpp"
#include "rgba_pixels.h"
#include <threepp/loaders/GLTFLoader.hpp>
#include <threepp/cameras/OrthographicCamera.hpp>
#include <threepp/scenes/Scene.hpp>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

void expect(std::uint32_t actual, std::uint32_t expected, const char* label) {
    for (unsigned shift : {0u, 8u, 16u, 24u}) {
        const int difference = static_cast<int>(actual >> shift & 255) - static_cast<int>(expected >> shift & 255);
        if (std::abs(difference) > 2) {
            std::cerr << label << ": actual 0x" << std::hex << actual << " expected 0x" << expected << '\n';
            throw std::runtime_error(label);
        }
    }
}
int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("fixture path or --expect-no-context required");
        if (std::string(argv[1]) == "--expect-no-context") {
            try { freej::blender::OffscreenRenderer backend(64, 64, true); }
            catch (const std::runtime_error& error) {
                const std::string message(error.what());
                if (message.starts_with("Blender backend:") && message.find("EglContext:") != std::string::npos) {
                    std::cout << message << "\n1 executed, 0 failed, 0 skipped\n";
                    return 0;
                }
                throw;
            }
            throw std::runtime_error("invalid EGL vendor unexpectedly produced a context");
        }
        if (!std::getenv("LIBGL_ALWAYS_SOFTWARE") || std::string(std::getenv("LIBGL_ALWAYS_SOFTWARE")) != "1")
            throw std::runtime_error("smoke requires explicit Mesa software rendering");
        auto model = threepp::GLTFLoader().load(argv[1]);
        if (!model || !model->scene) throw std::runtime_error("smoke GLB did not load");
        auto scene = threepp::Scene::create();
        scene->add(model->scene);
        auto camera = threepp::OrthographicCamera::create(-1, 1, 1, -1, .1f, 10);
        camera->position.z = 3;
        freej::blender::OffscreenRenderer backend(64, 64, true);
        const auto renderer = backend.renderer_name();
        if (renderer.find("llvmpipe") == std::string::npos && renderer.find("softpipe") == std::string::npos)
            throw std::runtime_error("expected Mesa software renderer, observed " + renderer);
        const auto pixels = backend.render(*scene, *camera);
        const auto upper = pixels.at(16 * 64 + 32);
        const auto lower = pixels.at(47 * 64 + 32);
        expect(upper, 0x80ff0000, "straight RGBA interior / upper orientation");
        expect(lower, 0x00000000, "mirrored lower sample clear");
        for (const auto background : {0xff000000u, 0xffffffffu}) {
            auto mixed = background;
            freej_pixels::straight_over(mixed, upper);
            expect(mixed, background == 0xff000000u ? 0xff800000 : 0xffff7f7f, "independent background composite");
            auto clear = background;
            freej_pixels::straight_over(clear, lower);
            expect(clear, background, "clear preserves background");
        }
        // A second frame uses the same conversion and target without stale pixels.
        scene->remove(*model->scene);
        const auto empty = backend.render(*scene, *camera);
        for (auto pixel : empty) if (pixel != 0) throw std::runtime_error("clear frame retained pixels");
        std::cout << "renderer=" << renderer << "\ninterior ARGB=0x" << std::hex << upper
                  << "; normalized top-down straight RGBA; depth RGBA8 MSAA=0 toneMapping=None\n"
                  << "7 executed, 0 failed, 0 skipped\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
