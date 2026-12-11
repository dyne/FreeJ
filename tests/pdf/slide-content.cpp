#include "pdf_document.h"
#include <poppler-document.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
int checks = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
void color(std::uint32_t actual, std::uint32_t expected, int tolerance, const char* message)
{
    bool matches = (actual >> 24) == 255;
    for (int shift : {0, 8, 16})
        matches = matches && std::abs(int((actual >> shift) & 255) - int((expected >> shift) & 255)) <= tolerance;
    if (!matches) std::cerr << message << ": actual=" << std::hex << actual << " expected=" << expected << std::dec << '\n';
    require(matches, message);
}
}

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "isolated content PDF required");
        // Verify the visible text's font program is embedded, with no system fallback.
        std::unique_ptr<poppler::document> probe(poppler::document::load_from_file(argv[1]));
        require(probe && probe->pages() == 3, "three content pages");
        const auto fonts = probe->fonts();
        require(fonts.size() == 1 && fonts[0].is_embedded(), "embedded font program");
        probe.reset();
        freej::PdfDocument document;
        freej::PdfDocument::Error error;
        require(document.open(argv[1], error), "content deck opens");
        for (int page = 1; page <= 3; ++page) {
            require(document.selectPage(page, error), "select content page");
            const auto info = document.pageInfo();
            require(page != 2 || info.cropHeight > info.cropWidth, "middle slide is portrait with embedded images");
            for (const auto& target : {std::pair{640, 360}, std::pair{360, 640}}) {
                const auto frame = document.render(target.first, target.second, error);
                require(frame && error == freej::PdfDocument::Error::None, "content render succeeds");
                const double scale = std::min(target.first / info.cropWidth, target.second / info.cropHeight);
                const int width = std::lround(info.cropWidth * scale), height = std::lround(info.cropHeight * scale);
                const int left = (target.first - width) / 2, top = (target.second - height) / 2;
                const auto sample = [&](double x, double y) {
                    return frame->pixels[std::size_t(top + int((1 - y) * height)) * target.first + left + int(x * width)];
                };
                color(sample(.15, .8), 0xfff01010, 8, "JPEG red quadrant");
                color(sample(.4, .8), 0xff10f010, 8, "JPEG green quadrant");
                color(sample(.15, .54), 0xff1010f0, 8, "JPEG blue quadrant");
                color(sample(.4, .54), 0xfff0f010, 8, "JPEG yellow quadrant");
                color(sample(.32, .63), 0xffff8000, 2, "vector overlay covers JPEG");
                color(sample(.59375, .7), 0xffffffff, 2, "zero soft mask reveals paper");
                color(sample(.68125, .7), 0xffbfdfff, 2, "quarter mask blends over white");
                color(sample(.76875, .7), 0xff7fbfff, 2, "half mask blends over white");
                color(sample(.85625, .7), 0xff0080ff, 2, "lossless opaque cyan");
                color(sample(31.5 / 320, 39.0 / 180), 0xff000000, 20, "embedded H left stem");
                color(sample(40.0 / 320, 39.0 / 180), 0xffffffff, 20, "embedded H interior counter");
                color(sample(58.0 / 320, 39.0 / 180), 0xff000000, 20, "embedded I stem");
                color(sample(.83, .2), page == 1 ? 0xffff0000 : page == 2 ? 0xff00ff00 : 0xff0000ff,
                    0, "distinct first/middle/last vector swatch");
                std::cout << "content page=" << page << " target=" << target.first << 'x' << target.second << " JPEG/mask/vector/embedded-text passed\n";
            }
        }
        std::cout << "pdf-slide-content: " << checks << " assertions passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "pdf-slide-content assertion " << checks << ": " << exception.what() << '\n';
        return 1;
    }
}
