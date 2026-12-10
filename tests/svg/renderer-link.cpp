#include <lunasvg.h>
#include <plutovg.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

int main()
{
    if (lunasvg_version() != LUNASVG_VERSION_ENCODE(3, 5, 0) ||
        plutovg_version() != PLUTOVG_VERSION_ENCODE(1, 3, 1)) {
        std::fprintf(stderr, "Unexpected renderer versions: LunaSVG %s, PlutoVG %s\n",
                     lunasvg_version_string(), plutovg_version_string());
        return 1;
    }

    auto document = lunasvg::Document::loadFromData(R"(
        <svg xmlns="http://www.w3.org/2000/svg" width="2" height="2">
            <rect width="2" height="2" fill="#123456"/>
        </svg>)");
    if (!document) {
        std::fputs("Could not load the SVG rectangle\n", stderr);
        return 1;
    }

    auto bitmap = document->renderToBitmap();
    if (bitmap.isNull() || bitmap.width() != 2 || bitmap.height() != 2) {
        std::fputs("Could not render a 2-by-2 bitmap\n", stderr);
        return 1;
    }

    std::uint32_t pixel = 0;
    std::memcpy(&pixel, bitmap.data(), sizeof(pixel));
    if (pixel != 0xff123456u) {
        std::fprintf(stderr, "Unexpected ARGB32 pixel 0x%08lx\n", static_cast<unsigned long>(pixel));
        return 1;
    }
}
