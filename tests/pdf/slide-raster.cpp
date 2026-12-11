#include "pdf_document.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
int checks = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
using Document = freej::PdfDocument;
using Error = Document::Error;
struct Box { int left, top, width, height; };

Box verifyFit(const Document::Frame& frame, double pw, double ph)
{
    require(frame.stride == frame.width * 4, "native word pitch");
    require(frame.pixels.size() == std::size_t(frame.width) * frame.height, "owned complete target");
    int left = frame.width, right = -1, top = frame.height, bottom = -1;
    for (int y = 0; y < frame.height; ++y) {
        for (int x = 0; x < frame.width; ++x) {
            const auto pixel = frame.pixels[std::size_t(y) * frame.width + x];
            require((pixel >> 24) == 0 || (pixel >> 24) == 255, "opaque paper or transparent padding");
            require(pixel != 0xffff00ff, "outside CropBox sentinel excluded");
            if (pixel >> 24) {
                left = std::min(left, x); right = std::max(right, x);
                top = std::min(top, y); bottom = std::max(bottom, y);
            } else require(pixel == 0, "transparent padding native zero");
        }
    }
    const double scale = std::min(frame.width / pw, frame.height / ph);
    const int width = right - left + 1, height = bottom - top + 1;
    require(std::abs(width - pw * scale) <= 1 && std::abs(height - ph * scale) <= 1, "contain edges within one pixel");
    require(std::abs(left - (frame.width - 1 - right)) <= 1 &&
            std::abs(top - (frame.height - 1 - bottom)) <= 1, "centered letterboxing");
    for (int y = 0; y < frame.height; ++y)
        for (int x = 0; x < frame.width; ++x)
            require(bool(frame.pixels[std::size_t(y) * frame.width + x] >> 24) ==
                (x >= left && x <= right && y >= top && y <= bottom), "paper is complete rectangle");
    return {left, top, width, height};
}

std::uint32_t sample(const Document::Frame& frame, const Box& box, double x, double y)
{
    return frame.pixels[std::size_t(box.top + int(y * box.height)) * frame.width + box.left + int(x * box.width)];
}
}

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "fixture directory required");
        const std::string dir = std::string(argv[1]) + "/";
        Document document;
        Error error = Error::None;
        require(!document.render(10, 10, error) && error == Error::NotOpen, "closed render error");
        require(document.open(dir + "mixed-slides.pdf", error), "mixed deck opens");
        const int targets[][2] = {{640, 360}, {181, 321}, {319, 181}};
        const std::uint32_t corners[][4] = {
            {0xff0000ff, 0xffffff00, 0xffff0000, 0xff00ff00}, // 0: TL TR BL BR
            {0xffff0000, 0xff0000ff, 0xff00ff00, 0xffffff00}, // 90 clockwise
            {0xff00ff00, 0xffff0000, 0xffffff00, 0xff0000ff}, // 180
            {0xffffff00, 0xff00ff00, 0xff0000ff, 0xffff0000}}; // 270
        std::shared_ptr<const Document::Frame> retained;
        for (int page = 1; page <= 6; ++page) {
            require(document.selectPage(page, error), "select mixed page");
            const auto info = document.pageInfo();
            for (const auto& target : targets) {
                const auto frame = document.render(target[0], target[1], error);
                require(frame && error == Error::None, "render succeeds");
                require(frame->width == target[0] && frame->height == target[1], "requested dimensions");
                const bool sideways = info.rotation == 90 || info.rotation == 270;
                const auto box = verifyFit(*frame, sideways ? info.cropHeight : info.cropWidth,
                    sideways ? info.cropWidth : info.cropHeight);
                const auto* expected = corners[info.rotation / 90];
                require(sample(*frame, box, .15, .15) == expected[0], "oriented top left color");
                require(sample(*frame, box, .85, .15) == expected[1], "oriented top right color");
                require(sample(*frame, box, .15, .85) == expected[2], "oriented bottom left color");
                require(sample(*frame, box, .85, .85) == expected[3], "oriented bottom right color");
                require(sample(*frame, box, .5, .5) == 0xffffffff, "opaque white page paper");
                if (!retained) retained = frame;
                std::cout << "page=" << page << " rotation=" << info.rotation << " target="
                    << frame->width << 'x' << frame->height << " fit=" << box.width << 'x'
                    << box.height << " offset=" << box.left << ',' << box.top << '\n';
            }
        }
        const auto retainedPixels = retained->pixels;
        require(document.selectPage(1, error), "select original page");
        const auto repeated = document.render(640, 360, error);
        require(repeated && repeated->pixels == retainedPixels, "deterministic render");
        for (const auto& target : {std::pair{0, 1}, {-1, 200}, {200, 0}, {200, -1},
                                  {INT_MAX, INT_MAX}, {16384, 1}, {1, 16384}, {10000, 10000}}) {
            require(!document.render(target.first, target.second, error) && error == Error::InvalidTarget,
                "impossible or over-budget target rejected");
        }
        require(document.render(1, 1, error) && error == Error::None, "one pixel target");
        require(document.open(dir + "two-pages.pdf", error), "second differently sized deck");
        for (int page = 1; page <= 2; ++page) {
            require(document.selectPage(page, error), "select color page");
            const auto frame = document.render(313, 199, error);
            require(bool(frame), "render color page odd-width target");
            const auto info = document.pageInfo();
            const auto box = verifyFit(*frame, info.cropWidth, info.cropHeight);
            require(sample(*frame, box, .5, .5) == (page == 1 ? 0xffff0000 : 0xff0000ff), "native red/blue channels and alpha");
        }
        document.close();
        require(retained->pixels == retainedPixels, "owned frame survives document close and replacement");
        std::cout << "pdf-slide-raster: " << checks << " assertions passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "pdf-slide-raster assertion " << checks << ": " << exception.what() << '\n';
        return 1;
    }
}
