#include "media/blender_backend.hpp"

#include <threepp/cameras/OrthographicCamera.hpp>
#include <threepp/cameras/PerspectiveCamera.hpp>
#include <threepp/loaders/GLTFLoader.hpp>
#include <threepp/scenes/Scene.hpp>

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void verify(const std::vector<std::uint32_t>& image, int width, int height) {
    require(image.size() == std::size_t(width) * height, "wrong target size");
    require(image[(height * 3 / 4) * width + width / 2] == 0, "lower background is not clear");
    unsigned coverage = 0, partial = 0;
    for (int y = height / 5; y < height * 2 / 5; ++y) {
        for (int x = width * 2 / 5; x < width * 3 / 5; ++x) {
            const auto argb = image[y * width + x];
            const unsigned alpha = argb >> 24;
            if (alpha) require((argb & 0x00ffffff) == 0x00ff0000, "red emissive color or straight alpha was lost");
            coverage += alpha > 0;
            partial += alpha > 0 && alpha < 255;
        }
    }
    require(coverage > 40 && partial > 30, "expected an upper, translucent triangle");
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "expected fixture path");
        auto model = threepp::GLTFLoader().load(argv[1]);
        require(model && model->scene, "triangle GLB failed to load");
        auto scene = threepp::Scene::create();
        scene->add(model->scene);
        freej::blender::OffscreenRenderer renderer(64, 64);
        require(renderer.renderer_name().starts_with("Ray "), "expected a Ray CPU implementation");

        auto ortho = threepp::OrthographicCamera::create(-1, 1, 1, -1, .1f, 10);
        ortho->position.z = 3;
        const auto first = renderer.render(*scene, *ortho);
        verify(first, 64, 64);
        require(first == renderer.render(*scene, *ortho), "repeat render was not deterministic");

        renderer.resize(96, 64);
        auto perspective = threepp::PerspectiveCamera::create(36.869898f, 1.f, .1f, 10.f);
        perspective->position.z = 3;
        verify(renderer.render(*scene, *perspective), 96, 64);

        scene->remove(*model->scene);
        const auto empty = renderer.render(*scene, *ortho);
        require(std::ranges::all_of(empty, [](auto pixel) { return pixel == 0; }), "retired geometry left pixels in the frame");
        std::cout << renderer.renderer_name() << " rendered perspective and orthographic frames with transparent background\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
