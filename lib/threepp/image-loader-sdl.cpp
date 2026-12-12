// FreeJ's playback-only implementation of threepp's image loader interface.
#include <threepp/loaders/ImageLoader.hpp>
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <cstring>
#include <memory>
#include <stdexcept>

std::optional<threepp::Image> threepp::ImageLoader::load(const std::filesystem::path&, int, bool) {
    throw std::runtime_error("Blender playback: external images are unsupported; embed PNG or JPEG in GLB");
}

std::optional<threepp::Image> threepp::ImageLoader::load(const std::vector<unsigned char>& data, int channels, bool flipY) {
    static constexpr unsigned char png[] = {137, 80, 78, 71, 13, 10, 26, 10};
    const bool is_png = data.size() >= sizeof(png) && std::memcmp(data.data(), png, sizeof(png)) == 0;
    const bool is_jpeg = data.size() >= 3 && data[0] == 255 && data[1] == 216 && data[2] == 255;
    if (channels != 4 || (!is_png && !is_jpeg)) {
        throw std::runtime_error("Blender playback: embedded image must be PNG or JPEG with RGBA output");
    }
    SDL_IOStream* stream = SDL_IOFromConstMem(data.data(), data.size());
    if (!stream) throw std::runtime_error(SDL_GetError());
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> decoded(IMG_Load_IO(stream, true), SDL_DestroySurface);
    if (!decoded) throw std::runtime_error(std::string("Blender playback: image decode failed: ") + SDL_GetError());
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> rgba(SDL_ConvertSurface(decoded.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!rgba) throw std::runtime_error(SDL_GetError());
    const auto stride = static_cast<size_t>(rgba->w) * 4;
    std::vector<unsigned char> pixels(stride * static_cast<size_t>(rgba->h));
    for (int y = 0; y < rgba->h; ++y) {
        const int row = flipY ? rgba->h - y - 1 : y;
        std::memcpy(pixels.data() + static_cast<size_t>(y) * stride,
                    static_cast<unsigned char*>(rgba->pixels) + static_cast<size_t>(row) * rgba->pitch, stride);
    }
    return Image(std::move(pixels), static_cast<unsigned>(rgba->w), static_cast<unsigned>(rgba->h));
}
