#include <config.h>
#include <context.h>
#include <audio_collector.h>
#include <audio_pipewire.h>
#include <image_layer.h>
#include <SDL3_image/SDL_image.h>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <typeinfo>

namespace {

#ifdef WITH_LUNASVG
bool publishes_frame(Layer &layer)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    do {
        {
            std::lock_guard<Layer> lock(layer);
            if (layer.buffer)
                return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}
#endif

bool check_svg_factory(const char *valid, const char *invalid)
{
    const auto *backend = Factory<Layer>::default_classtype("SVGLayer");
    std::unique_ptr<Layer> layer(Factory<Layer>::new_instance("SVGLayer"));
    std::unique_ptr<Layer> explicit_layer(Factory<Layer>::new_instance("SVGLayer", "lunasvg"));
#ifdef WITH_LUNASVG
    if (!backend || std::strcmp(backend, "lunasvg") != 0 ||
        !layer || !explicit_layer || typeid(*layer) != typeid(*explicit_layer))
        return false;
    if (valid && invalid) {
        const auto *separator = std::strrchr(valid, '/');
        const auto *filename = separator ? separator + 1 : valid;
        const auto directory = separator ? std::filesystem::path(valid).parent_path() : ".";
        if (!layer->init(80, 60, 32) || layer->opened || layer->open(invalid) ||
            layer->open(directory.c_str()) || layer->opened || !layer->open(valid) ||
            !layer->opened || layer->open(nullptr) || layer->open(invalid) ||
            layer->open(directory.c_str()) || !layer->opened ||
            std::strcmp(layer->get_filename(), filename) != 0 || layer->start() != 0 ||
            !publishes_frame(*layer) || !layer->open(valid))
            return false;
        layer->close();
        layer->close();
        if (layer->opened || layer->is_running() || !layer->open(valid))
            return false;
        // Destroy a reopened, actively producing layer.
        if (layer->start() != 0)
            return false;
    }
#else
    if (backend || layer || explicit_layer)
        return false;
#endif
    std::puts("SVG factory matched the configured renderer feature");
    return true;
}

bool check_legacy_svg(Context &context, Layer &image, const char *valid)
{
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> probe(IMG_Load(valid), SDL_DestroySurface);
    if (!probe) {
        std::puts("SDL_image could not decode the SVG fixture, skipping legacy SVG check");
        return true;
    }
    if (!image.init() || !image.open(valid) || !image.opened ||
        image.geo.w != probe->w || image.geo.h != probe->h)
        return false;
    // Generic still-image detection should also return an ImageLayer for the same file.
    std::string path(valid);
    std::unique_ptr<Layer> autodetected(context.open(path.data()));
    if (!dynamic_cast<ImageLayer *>(autodetected.get()) || !autodetected->opened ||
        autodetected->geo.w != probe->w || autodetected->geo.h != probe->h)
        return false;
    std::puts("SDL_image and Context kept SVG still-image behavior");
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    Context context;
    if (!context.init())
        return 1;

    std::unique_ptr<ViewPort> screen(Factory<ViewPort>::new_instance("Screen", "soft"));
    std::unique_ptr<Layer> image(Factory<Layer>::new_instance("ImageLayer", "sdl"));
    if (!screen || !image || !screen->init(80, 60, 32) || !screen->get_surface())
        return 2;

    std::puts("Installed factory created Screen/soft and ImageLayer/sdl");
    if (!check_svg_factory(argc == 3 ? argv[1] : nullptr, argc == 3 ? argv[2] : nullptr)) {
        std::fputs("SVG factory or layer lifecycle failed\n", stderr);
        return 5;
    }
    if (argc == 3 && !check_legacy_svg(context, *image, argv[1])) {
        std::fputs("SVG still-image compatibility failed\n", stderr);
        return 6;
    }
    if (argc == 2 && std::strcmp(argv[1], "--pipewire") == 0) {
        char source[] = "replay_pcm:pulse";
        AudioCollector audio(source, 2048, 48000);
        if (!audio.IsConnected())
            return 3;
        const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (std::chrono::steady_clock::now() < stop) {
            audio.GetFFT();
            AudioCapture::Position position;
            if (audio.CapturePosition(position) && position.rate == 48000 &&
                position.period == 2048 && audio.GetAudioBuffer()[0] == 0.5f) {
                std::puts("Installed PipeWire client captured at 48000 Hz / 2048 frames");
                return 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return 4;
    }
    return 0;
}
