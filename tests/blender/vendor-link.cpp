#include <threepp/loaders/GLTFLoader.hpp>
#include <threepp/animation/AnimationMixer.hpp>
#include <threepp/canvas/EglContext.hpp>
#include <threepp/renderers/GLRenderer.hpp>
#include <threepp/renderers/RenderTarget.hpp>
#include <threepp/materials/MeshBasicMaterial.hpp>
#include <threepp/objects/Mesh.hpp>
#include <iostream>
#include <stdexcept>

// Referencing the renderer here makes a clean link exercise its entire closure.
// Runtime context/pixel acceptance is a separate backend-smoke test.
void link_renderer() {
    threepp::EglContext context;
    threepp::GLRenderer renderer(std::pair{64, 64});
    threepp::RenderTarget target(64, 64, {});
    renderer.setRenderTarget(&target);
}
int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("fixture directory required");
        const std::filesystem::path fixtures(argv[1]);
        threepp::GLTFLoader loader;
        int checks = 0;
        for (const char* name : {"triangle.glb", "png.glb", "jpeg.glb"}) {
            auto model = loader.load(fixtures / name);
            if (!model || !model->scene) throw std::runtime_error(std::string("could not load ") + name);
            auto* mesh = model->scene->getObjectByName<threepp::Mesh>("Triangle");
            if (!mesh) throw std::runtime_error("named triangle missing");
            auto* material = dynamic_cast<threepp::MeshBasicMaterial*>(mesh->material().get());
            if (!material || material->opacity != .5f) throw std::runtime_error("unlit alpha material missing");
            if (std::string(name) != "triangle.glb" && (!material->map || material->map->image().width() == 0))
                throw std::runtime_error("embedded texture was not decoded");
            threepp::AnimationMixer mixer(*model->scene);
            mixer.update(0);
            ++checks;
        }
        if (loader.load(fixtures / "meshopt.glb")) throw std::runtime_error("compressed geometry accepted");
        std::cout << checks + 1 << " executed, 0 failed, 0 skipped\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
