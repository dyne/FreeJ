#include "pdf_backend.h"

#include <poppler-document.h>
#include <poppler-image.h>
#include <poppler-page.h>
#include <poppler-page-renderer.h>
#include <poppler-version.h>

#include <array>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

using Color = std::array<unsigned char, 3>;

Color checkPage(poppler::document& document, poppler::page_renderer& renderer,
                int index, int width, int height, Color expected)
{
    std::unique_ptr<poppler::page> page(document.create_page(index));
    require(page != nullptr, "Could not select a valid PDF page");
    const auto image = renderer.render_page(page.get(), 144, 144);
    require(image.is_valid(), "Splash returned an invalid image");
    require(image.width() == width && image.height() == height,
            "Rendered dimensions do not match page points at 144 DPI");
    require(image.format() == poppler::image::format_rgb24, "Expected RGB24 pixels");
    const int stride = image.bytes_per_row();
    require(stride >= width * 3 && stride % 4 == 0, "Invalid RGB24 row stride");
    const auto* pixels = reinterpret_cast<const unsigned char*>(image.const_data());
    require(pixels != nullptr, "Image has no directly readable pixels");
    const auto offset = static_cast<std::size_t>(height / 2) * stride + (width / 2) * 3;
    const Color center{pixels[offset], pixels[offset + 1], pixels[offset + 2]};
    require(center == expected, "Selected page has the wrong central color");
    std::printf("page %d: %dx%d, stride %d, center RGB(%u,%u,%u)\n",
                index + 1, width, height, stride,
                static_cast<unsigned>(center[0]), static_cast<unsigned>(center[1]),
                static_cast<unsigned>(center[2]));
    return center;
}

}

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "Expected the two-page PDF fixture path");
        require(freej::pdfCanRender() && poppler::page_renderer::can_render(),
                "Poppler has no usable Splash raster backend");
        std::printf("Poppler runtime %s; headers %s\n",
                    poppler::version_string().c_str(), POPPLER_VERSION);

        std::unique_ptr<poppler::document> missing(
            poppler::document::load_from_file(std::string(argv[1]) + ".missing"));
        require(!missing, "A missing PDF unexpectedly opened");

        std::unique_ptr<poppler::document> document(poppler::document::load_from_file(argv[1]));
        require(document != nullptr, "Could not open the two-page PDF");
        require(!document->is_locked() && document->pages() == 2,
                "Expected an unlocked document containing two pages");
        std::unique_ptr<poppler::page> negative(document->create_page(-1));
        std::unique_ptr<poppler::page> excessive(document->create_page(document->pages()));
        require(!negative && !excessive, "An invalid page index unexpectedly selected a page");

        poppler::page_renderer renderer;
        renderer.set_paper_color(0xffffffff);
        renderer.set_image_format(poppler::image::format_rgb24);
        const auto first = checkPage(*document, renderer, 0, 202, 146, {255, 0, 0});
        const auto second = checkPage(*document, renderer, 1, 158, 226, {0, 0, 255});
        require(first != second, "Page selection reused the first page's pixels");
        std::puts("Public PDF rendering path: both pages and invalid inputs checked");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "PDF renderer link check failed: %s\n", error.what());
        return 1;
    }
}
