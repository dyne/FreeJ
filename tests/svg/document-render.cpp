#include "svg_document.h"

#include <lunasvg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {

using freej::SvgDocument;
using Frame = std::shared_ptr<const SvgDocument::Frame>;
using Rgba = std::array<std::uint8_t, 4>;
using Matrix = SvgDocument::Matrix;
using Fit = SvgDocument::Fit;
using Space = SvgDocument::Space;
constexpr SvgDocument::Target viewport{240, 120, Fit::Stretch};
constexpr Rgba clear{0, 0, 0, 0};
constexpr Rgba washerPaint{32, 64, 96, 255};
constexpr Rgba leftPaint{224, 32, 32, 255};
constexpr Rgba rightPaint{32, 224, 32, 255};

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

std::string read(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("Could not read " + path.string());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void requireFrame(const Frame& frame, int width, int height)
{
    require(frame && frame->width == width && frame->height == height &&
            frame->stride == width * 4 &&
            frame->pixels.size() == static_cast<std::size_t>(width) * height * 4,
            "Snapshot is not packed target-sized RGBA");
}

Rgba pixel(const Frame& frame, int x, int y)
{
    require(frame && x >= 0 && x < frame->width && y >= 0 && y < frame->height,
            "Snapshot sample out of range");
    Rgba result;
    std::copy_n(frame->pixels.data() + y * frame->stride + x * 4, 4, result.begin());
    return result;
}

void expectPixel(const Frame& frame, int x, int y, Rgba expected)
{
    const auto actual = pixel(frame, x, y);
    if (actual != expected) {
        std::cerr << "Pixel at (" << x << ',' << y << ") expected";
        for (auto component : expected)
            std::cerr << ' ' << static_cast<int>(component);
        std::cerr << ", got";
        for (auto component : actual)
            std::cerr << ' ' << static_cast<int>(component);
        std::cerr << '\n';
        throw std::runtime_error("Unexpected straight RGBA pixel");
    }
}

bool matches(const std::optional<SvgDocument::Bounds>& bounds, float x, float y, float w, float h)
{
    return bounds && bounds->x == x && bounds->y == y && bounds->width == w && bounds->height == h;
}

void checkInspection(const std::string& xml)
{
    SvgDocument document;
    require(document.load(xml) && document.stats().parses == 1, "Fixture must parse once");
    const auto washer = document.byId("washer");
    require(document.authoredMatrix(washer) == Matrix{1, 0, 0, 1, 1, 1} &&
            document.localMatrix(washer) == document.authoredMatrix(washer) &&
            document.stats().layouts == 0, "Rest pose does not force layout");
    require(matches(document.bounds(washer, Space::Element), 0, 0, 12, 12) &&
            matches(document.bounds(washer, Space::Parent), 1, 1, 12, 12) &&
            matches(document.bounds(washer, Space::Viewport), 22, 16, 24, 24) &&
            document.globalMatrix(washer) == Matrix{2, 0, 0, 2, 22, 16} &&
            document.parentMatrix(washer) == document.localMatrix(washer),
            "Bounds and matrix spaces must include the right transforms");
    require(document.stats().layouts == 1 && document.stats().frameRasters == 0,
            "Repeated inspection consumes layout once without rasterizing");
    require(document.hitTest(34, 28) == washer && !document.hitTest(17, 14) &&
            document.hitTest(124, 22) == document.byId("alphaTop") &&
            document.hitTest(22, 66) == document.byId("stamp"),
            "Viewport hit returns the topmost part, including a hole and an authored instance");

    const auto frame = document.render(viewport);
    requireFrame(frame, 240, 120);
    expectPixel(frame, 24, 18, washerPaint);
    expectPixel(frame, 34, 28, clear);
    expectPixel(frame, 82, 28, washerPaint);
    const auto red = pixel(frame, 110, 22);
    const auto blue = pixel(frame, 140, 22);
    require(red[0] == 255 && red[1] == 0 && red[2] == 0 && red[3] >= 127 && red[3] <= 128 &&
            blue[0] == 0 && blue[1] == 0 && blue[2] == 255 && blue[3] >= 127 && blue[3] <= 128,
            "Translucent primaries must be straight RGBA");
    const auto overlap = pixel(frame, 124, 22);
    require(overlap[0] >= 83 && overlap[0] <= 88 && overlap[1] == 0 &&
            overlap[2] >= 167 && overlap[2] <= 173 && overlap[3] >= 190 && overlap[3] <= 193,
            "Overlap must unpremultiply the composited alpha");
    expectPixel(frame, 22, 66, {128, 0, 128, 255});
    expectPixel(frame, 184, 20, clear);
    const auto beforeSnapshot = document.stats();
    const auto isolated = document.renderElement(washer, {24, 12, Fit::Stretch});
    requireFrame(isolated, 24, 12);
    expectPixel(isolated, 2, 1, washerPaint);
    expectPixel(isolated, 12, 6, clear);
    require(document.stats().elementRasters == beforeSnapshot.elementRasters + 1 &&
            document.render(viewport) == frame &&
            document.stats().frameRasters == beforeSnapshot.frameRasters,
            "Element snapshots exclude siblings and leave the whole frame cached");

    constexpr SvgDocument::Target contained{120, 120, Fit::Contain};
    const auto letterbox = document.render(contained);
    requireFrame(letterbox, 120, 120);
    expectPixel(letterbox, 12, 9, clear);
    expectPixel(letterbox, 12, 39, washerPaint);
    expectPixel(letterbox, 17, 44, clear);
    require(document.hitTestPixels(17, 44, contained) == washer &&
            !document.viewportPoint(17, 29, contained) &&
            !document.hitTestPixels(-1, 44, contained) &&
            document.hitTestPixels(17, 14, {120, 60, Fit::Stretch}) == washer,
            "Rendered placement and inverse hit mapping agree");
    require(!document.render({32768, 32768, Fit::Stretch}) &&
            !document.renderElement(washer, {0, 12, Fit::Stretch}), "Invalid target dimensions");
}

void checkEdits(const std::string& xml)
{
    SvgDocument document;
    require(document.load(xml), "Load artwork for edits");
    const auto washer = document.byId("washer");
    const auto palette = document.byId("palette");
    const auto label = document.byId("label");
    const auto text = document.children(label).front();
    const auto original = document.render(viewport);
    const auto originalStats = document.stats();
    require(document.hasAttribute(washer, "d") && !document.hasAttribute(text, "d") &&
            document.supportsAttribute(washer, "d") && !document.supportsAttribute(washer, "width") &&
            !document.supportsAttribute(document.root(), "transform"),
            "Edit support distinguishes elements and known attributes");
    require(!document.setAttributes(palette, {{"fill", "lime"}, {"width", "-1"}}) &&
            !document.setAttribute(washer, "d", "M1 1Q") &&
            !document.setAttribute(washer, "transform", "translate()") &&
            !document.setOpacity(washer, 1.1f) &&
            !document.setStrokeWidth(washer, -1) && !document.setFill(washer, "unknown") &&
            !document.setAttribute(washer, "id", "renamed") &&
            !document.setAttribute(document.byId("stamp"), "href", "#alternate-tile") &&
            !document.setTextData(label, "WWW") && !document.setTextData(text, std::string("K\0K", 3)) &&
            !document.applyStyleSheet(".swatch { fill: lime } #washer { id: renamed }") &&
            !document.applyStyleSheet("rect*circle { fill: lime }") &&
            !document.applyStyleSheet("#washer {}") &&
            document.getAttribute(palette, "fill") == "#204060" &&
            document.byId("washer") == washer && document.render(viewport) == original &&
            document.stats() == originalStats, "Rejected edits leave attributes, identity and cache intact");

    require(document.applyStyleSheet("/* comment */ .swatch { fill: red }"),
            "Accept ordinary stylesheet declarations");
    expectPixel(document.render(viewport), 106, 66, washerPaint);
    require(document.applyStyleSheet("#palette { fill: #3355dd !important }"),
            "Accept an important declaration");
    expectPixel(document.render(viewport), 106, 66, {51, 85, 221, 255});

    const auto beforeText = document.bounds(label, Space::Element);
    const auto beforeEdits = document.stats();
    require(document.setAttributes(palette, {{"fill", "#bb3300"}, {"width", "5px"}}) &&
            document.setAttribute(washer, "d", "M0 0H10V10H0Z M2 2H8V8H2Z") &&
            document.setTextData(text, "WWW") &&
            document.setStroke(washer, "#204060") &&
            document.setAttribute(washer, "stroke-width", "0.5em") &&
            document.setStrokeWidth(washer, 0.5f) &&
            document.setOpacity(palette, 0.5f) &&
            document.stats() == beforeEdits && document.textData(text) == "WWW",
            "Accepted edits defer layout and raster and retain text handles");
    const auto afterText = document.bounds(label, Space::Element);
    require(beforeText && afterText && beforeText->width > 0 &&
            afterText->width > beforeText->width &&
            document.stats().layouts == beforeEdits.layouts + 1,
            "Explicit font allows retained text edit to change paint bounds");
    require(document.getAttribute(washer, "fill-rule") == "evenodd", "Path edit must preserve fill rule");
    const auto changed = document.render(viewport);
    const auto color = pixel(changed, 106, 66);
    require(color[0] >= 185 && color[0] <= 189 && color[1] >= 48 && color[1] <= 53 &&
            color[2] == 0 && color[3] >= 127 && color[3] <= 128,
            "Direct fill after an important rule plus opacity must paint");
    expectPixel(changed, 122, 66, clear);
    expectPixel(changed, 34, 28, clear);
    expectPixel(changed, 45, 28, clear);
    expectPixel(changed, 54, 18, leftPaint);
    expectPixel(changed, 66, 18, rightPaint);
    require(document.setVisible(palette, false), "Hide element");
    expectPixel(document.render(viewport), 106, 66, clear);
    require(document.setVisible(palette, true), "Restore element visibility");
    expectPixel(document.render(viewport), 106, 66, color);
}

void checkAnimation(const std::string& xml, const std::string& malformed)
{
    SvgDocument document;
    require(document.load(xml), "Load artwork for animation");
    const auto bolt = document.byId("bolt");
    const auto washer = document.byId("washer");
    const auto rest = document.authoredMatrix(bolt);
    require(rest && document.localMatrix(bolt) == rest, "Capture the authored local pose");
    require(document.rotate(bolt, 90, 2, 3) && document.scale(bolt, 2, 3) &&
            document.shear(bolt, 0.5f, 0.25f) && document.translate(bolt, 1, 2),
            "Apply relative transforms in local units");
    const auto relative = document.localMatrix(bolt);
    const auto expected = *rest * Matrix{0, 1, -1, 0, 5, 1} * Matrix{2, 0, 0, 3, 0, 0} *
                          Matrix{1, 0.25f, 0.5f, 1, 0, 0} * Matrix{1, 0, 0, 1, 1, 2};
    require(relative && std::abs(relative->e - expected.e) < 1e-5f &&
            std::abs(relative->f - expected.f) < 1e-5f &&
            std::abs(relative->b - expected.b) < 1e-5f &&
            document.resetToAuthoredTransform(bolt) && document.localMatrix(bolt) == rest &&
            !document.setMatrix(bolt, {1, 0, 0, 1, std::numeric_limits<float>::infinity(), 0}),
            "Composition and pivot order differ from the documented operation");
    const auto use = document.byId("stamp");
    require(document.localMatrix(use) == Matrix{} &&
            document.parentMatrix(use) == Matrix{1, 0, 0, 1, 10, 32} &&
            document.setMatrix(use, {1, 0, 0, 1, 2, 3}) &&
            document.parentMatrix(use) == Matrix{1, 0, 0, 1, 12, 35} &&
            document.resetToAuthoredTransform(use), "Use placement is independent of its transform");

    const auto original = document.render(viewport);
    const auto before = document.stats();
    for (int i = 0; i < 120; ++i) {
        const float y = i % 2 == 0 ? 10.f : 0.f;
        require(document.setMatrix(bolt, *rest * Matrix{1, 0, 0, 1, 0, y}),
                "Set an absolute transform independent of animation history");
        const auto frame = document.render(viewport);
        expectPixel(frame, 24, 18 + static_cast<int>(2 * y), washerPaint);
        expectPixel(frame, 34, 28 + static_cast<int>(2 * y), clear);
        expectPixel(frame, 54, 18 + static_cast<int>(2 * y), leftPaint);
        expectPixel(frame, 66, 18 + static_cast<int>(2 * y), rightPaint);
        expectPixel(frame, 82, 28, washerPaint);
        expectPixel(frame, 24, y == 0 ? 42 : 18, clear);
        require(document.render(viewport) == frame, "Unchanged read must return cached snapshot");
    }
    const auto after = document.stats();
    require(after.parses == 1 && after.frameRasters == before.frameRasters + 120 &&
            after.layouts == before.layouts + 120 && after.elementRasters == 0 &&
            document.authoredMatrix(bolt) == rest,
            "Animation must rasterize each changed frame without parsing");
    const auto last = document.render(viewport);
    require(!document.load(malformed) && document.byId("washer") == washer &&
            document.render(viewport) == last && document.stats().frameRasters == after.frameRasters &&
            document.stats().parses == 2, "Failed replacement preserves parts and cached frame");
    require(document.load(xml) && document.stats().parses == 3 &&
            !document.contains(washer) && document.byId("washer") != washer &&
            !document.setFill(washer, "red") && !document.renderElement(washer, viewport),
            "Successful replacement invalidates handles and parses exactly once");
    expectPixel(original, 24, 18, washerPaint);
    expectPixel(document.render(viewport), 24, 18, washerPaint);
}

} // namespace

int main(int argc, char** argv)
{
    try {
        require(argc == 3, "Pass the SVG fixture directory and DejaVu Sans font");
        require(lunasvg_add_font_face_from_file("DejaVu Sans", false, false, argv[2]),
                "Register the fixture font explicitly");
        const std::filesystem::path fixtures(argv[1]);
        const auto artwork = read(fixtures / "renderer-contract.svg");
        checkInspection(artwork);
        checkEdits(artwork);
        checkAnimation(artwork, read(fixtures / "malformed.svg"));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
