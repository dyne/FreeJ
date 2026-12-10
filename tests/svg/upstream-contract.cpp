#include <lunasvg.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

using namespace lunasvg;

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

std::unique_ptr<Document> load(const std::filesystem::path& fixture)
{
    auto document = Document::loadFromFile(fixture.string());
    if (!document)
        throw std::runtime_error("Could not load SVG fixture " + fixture.string());
    return document;
}

std::uint32_t pixel(const Bitmap& bitmap, int x, int y)
{
    require(!bitmap.isNull() && x >= 0 && x < bitmap.width() && y >= 0 && y < bitmap.height(),
            "Pixel sample outside the rendered bitmap");
    std::uint32_t value = 0;
    std::memcpy(&value, bitmap.data() + y * bitmap.stride() + x * 4, sizeof(value));
    return value;
}

void requirePixel(const Bitmap& bitmap, int x, int y, std::uint32_t expected)
{
    const auto actual = pixel(bitmap, x, y);
    if (actual != expected) {
        std::cerr << "Pixel (" << x << ", " << y << ") expected 0x" << std::hex << expected
                  << ", got 0x" << actual << std::dec << '\n';
        throw std::runtime_error("Unexpected ARGB32 value");
    }
}

bool matches(const Box& box, float x, float y, float width, float height)
{
    return box.x == x && box.y == y && box.w == width && box.h == height;
}

void checkTree(Document& document)
{
    const auto root = document.documentElement();
    const auto rig = document.getElementById("rig");
    const auto bolt = document.getElementById("bolt");
    const auto washer = document.getElementById("washer");
    require(root && root.getAttribute("id") == "fixture" && !root.parentElement(), "Unexpected root");
    require(rig && rig.parentElement() == root && bolt && bolt.parentElement() == rig, "Unexpected bolt ancestors");
    const auto children = bolt.children();
    require(children.size() == 3 && children.front() == washer, "Compound washer must be one child");
    require(children[1].isElement() && children[2].isElement() && children[1] != children[2],
            "Anonymous sibling paths must be distinct handles");
    for (const auto& sibling : {children[1], children[2]}) {
        require(sibling.parentElement() == bolt && !sibling.toElement().hasAttribute("id"),
                "Unexpected anonymous path identity");
    }

    const auto selected = document.querySelectorAll("#solidWasher, #bolt > path, #washer");
    require(selected.size() == 4 && selected[0] == washer && selected[1] == children[1] &&
            selected[2] == children[2] && selected[3] == document.getElementById("solidWasher"),
            "CSS matches must be unique and in traversal order");
    require(!document.getElementById("Bolt") && document.querySelectorAll("#missing").empty(),
            "ID lookup is exact and selectors can return no match");
    require(!washer.hasAttribute("data-part") && washer.getAttribute("data-part").empty(),
            "Unknown source attribute became accessible through the renderer");
}

void checkRendering(Document& document)
{
    const auto washer = document.getElementById("washer");
    require(document.width() == 240 && document.height() == 120, "Unexpected intrinsic viewport");
    require(matches(washer.getBoundingBox(), 0, 0, 12, 12), "Unexpected untransformed paint bounds");
    require(matches(washer.getLocalBoundingBox(), 1, 1, 12, 12), "Unexpected parent-space bounds");
    require(matches(washer.getGlobalBoundingBox(), 22, 16, 24, 24), "Unexpected viewport-space bounds");
    const auto local = washer.getLocalMatrix();
    const auto global = washer.getGlobalMatrix();
    require(local.a == 1 && local.d == 1 && local.b == 0 && local.c == 0 && local.e == 1 && local.f == 1,
            "Unexpected local matrix");
    require(global.a == 2 && global.d == 2 && global.b == 0 && global.c == 0 &&
            global.e == 22 && global.f == 16, "Unexpected ancestor and viewBox composition");
    const auto composed = Matrix::translated(3, 5) * Matrix::scaled(2, 4);
    require(matches(Box(1, 1, 1, 1).transformed(composed), 5, 9, 2, 4),
            "Matrix product must apply the right operand first");
    require(matches(Box(5, 9, 2, 4).transformed(composed.inverse()), 1, 1, 1, 1),
            "Invertible matrix must map the sample box back to its original coordinates");

    auto bitmap = document.renderToBitmap();
    require(bitmap.width() == 240 && bitmap.height() == 120, "Default render dimensions differ from viewport");
    requirePixel(bitmap, 24, 18, 0xff204060u);
    requirePixel(bitmap, 34, 28, 0);
    requirePixel(bitmap, 82, 28, 0xff204060u);
    require(document.elementFromPoint(34, 28) == washer, "Washer hole must still hit its paint bounds");
    require(!document.elementFromPoint(17, 14), "Hit coordinates must include viewBox scaling");
    require(document.elementFromPoint(124, 22) == document.getElementById("alphaTop"),
            "Overlap must hit the upper element");

    const auto overlap = pixel(bitmap, 124, 22);
    const auto red = (overlap >> 16) & 255u;
    const auto blue = overlap & 255u;
    require((overlap >> 24) >= 190 && (overlap >> 24) <= 193 &&
            red >= 62 && red <= 65 && blue >= 126 && blue <= 129 && ((overlap >> 8) & 255u) == 0,
            "Unexpected premultiplied composition of translucent paints");
    require((pixel(bitmap, 162, 20) >> 24) == 255 &&
            (pixel(bitmap, 176, 20) & 255u) > (pixel(bitmap, 162, 20) & 255u),
            "Clipped rectangle must retain its gradient");
    requirePixel(bitmap, 184, 20, 0);

    const auto elementBitmap = washer.renderToBitmap(24, 12);
    require(elementBitmap.width() == 24 && elementBitmap.height() == 12, "Element snapshot dimensions ignored");
    requirePixel(elementBitmap, 2, 1, 0xff204060u);
    requirePixel(elementBitmap, 12, 6, 0);
    const auto half = document.renderToBitmap(120, 60);
    requirePixel(half, 12, 9, 0xff204060u);
    requirePixel(half, 17, 14, 0);
    require(document.elementFromPoint(34, 28) == washer, "Bitmap dimensions changed the hit coordinate system");
}

void checkEdits(Document& document)
{
    auto washer = document.getElementById("washer");
    auto bolt = document.getElementById("bolt");
    washer.setAttribute("data-part", "changed");
    require(!washer.hasAttribute("data-part"), "Unknown attribute changed");
    washer.setAttribute("width", "20");
    require(washer.getAttribute("width") == "20" && matches(washer.getBoundingBox(), 0, 0, 12, 12),
            "Renderer must distinguish stored width from path geometry");
    washer.setAttribute("fill", "#0080ff");
    washer.setAttribute("d", "M0 0H10V10H0Z");
    require(matches(washer.getBoundingBox(), 0, 0, 10, 10), "Path edit did not invalidate layout");
    requirePixel(document.renderToBitmap(), 34, 28, 0xff0080ffu);
    bolt.setAttribute("transform", "matrix(1 0 0 1 4 13)");
    auto shifted = document.renderToBitmap();
    requirePixel(shifted, 24, 18, 0);
    requirePixel(shifted, 24, 38, 0xff0080ffu);
    requirePixel(shifted, 54, 38, 0xffe02020u);
    requirePixel(shifted, 66, 38, 0xff20e020u);

    auto palette = document.getElementById("palette");
    document.applyStyleSheet(".swatch { fill: #dddd00 }");
    requirePixel(document.renderToBitmap(), 106, 66, 0xff204060u);
    palette.setAttribute("fill", "#00aa55");
    requirePixel(document.renderToBitmap(), 106, 66, 0xff00aa55u);
    document.applyStyleSheet("#palette { fill: #3355dd }");
    require(palette.getAttribute("fill") == "#00aa55", "Ordinary ID selector overrode direct fill");
    requirePixel(document.renderToBitmap(), 106, 66, 0xff00aa55u);
    document.applyStyleSheet("#palette { fill: #3355dd !important }");
    require(palette.getAttribute("fill") == "#3355dd", "Later important declaration did not override direct fill");
    requirePixel(document.renderToBitmap(), 106, 66, 0xff3355ddu);
    palette.setAttribute("fill", "#bb3300");
    requirePixel(document.renderToBitmap(), 106, 66, 0xffbb3300u);
    requirePixel(document.renderToBitmap(), 122, 66, 0xffbb3300u);
    palette.setAttribute("width", "5");
    requirePixel(document.renderToBitmap(), 122, 66, 0);

    washer.setAttribute("id", "renamed");
    const auto renamed = document.querySelectorAll("#renamed");
    require(washer.getAttribute("id") == "renamed" && document.getElementById("washer") == washer &&
            !document.getElementById("renamed") && renamed.size() == 1 && renamed.front() == washer,
            "ID cache must be checked separately from live CSS matching");
}

void checkInstancesAndText(Document& document)
{
    auto tile = document.getElementById("tile");
    auto stamp = document.getElementById("stamp");
    const auto instanceChildren = stamp.children();
    require(instanceChildren.size() == 1, "Use element did not expose a generated child");
    auto clone = instanceChildren.front().toElement();
    const auto selected = document.querySelectorAll("#tile");
    require(clone && clone != tile && clone.parentElement() == stamp && clone.getAttribute("id") == "tile" &&
            selected.size() == 2 && selected.front() == tile && selected.back() == clone,
            "Use clone identity differs from authored IDs or query traversal");
    auto before = document.renderToBitmap();
    requirePixel(before, 2, 2, 0);
    requirePixel(before, 22, 66, 0xff800080u);
    tile.setAttribute("fill", "#008000");
    stamp.setAttribute("href", "#alternate-tile");
    require(stamp.getAttribute("href") == "#alternate-tile", "Use href edit did not update stored value");
    requirePixel(document.renderToBitmap(), 22, 66, 0xff800080u);
    clone.setAttribute("fill", "#ff8000");
    requirePixel(document.renderToBitmap(), 22, 66, 0xffff8000u);

    const auto label = document.getElementById("label");
    const auto labelChildren = label.children();
    require(labelChildren.size() == 1 && labelChildren.front().isTextNode() &&
            !labelChildren.front().toElement(), "Text child must be separate from its element");
    auto text = labelChildren.front().toTextNode();
    require(text.data() == "K" && text.parentElement() == label, "Unexpected text data or parent");
    const auto beforeText = label.getBoundingBox();
    text.setData("WWW");
    require(text.data() == "WWW" && beforeText.w > 0 && label.getBoundingBox().w > beforeText.w,
            "Text edit did not update retained paint bounds with the registered font");
}

void checkInvalidInputs(const std::filesystem::path& fixtures)
{
    auto duplicates = load(fixtures / "duplicate-ids.svg");
    const auto matches = duplicates->querySelectorAll("#duplicate");
    require(matches.size() == 2 && matches.front() != matches.back() &&
            duplicates->getElementById("duplicate") == matches.front(),
            "Duplicate IDs must preserve both nodes, with first parsed ID in the cache");
    require(duplicates->querySelectorAll("rect#duplicate") == ElementList{matches.front()} &&
            duplicates->querySelectorAll("circle#duplicate") == ElementList{matches.back()},
            "Tag selectors must distinguish elements with duplicate IDs");
    require(!Document::loadFromFile((fixtures / "malformed.svg").string()),
            "Malformed XML with an unterminated attribute was accepted");
}

} // namespace

int main(int argc, char** argv)
try {
    require(argc == 3, "Usage: svg-upstream-contract FIXTURE_DIR FONT_FILE");
    require(lunasvg_add_font_face_from_file("DejaVu Sans", false, false, argv[2]),
            "Could not register the repository's DejaVu Sans font");
    const std::filesystem::path fixtures = argv[1];
    auto document = load(fixtures / "renderer-contract.svg");
    checkTree(*document);
    checkRendering(*document);
    checkEdits(*document);
    checkInstancesAndText(*load(fixtures / "renderer-contract.svg"));
    checkInvalidInputs(fixtures);
    std::cout << "PASS LunaSVG tree, CSS, bounds, viewport hits, pixels, edits, instances, text and invalid inputs\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "LunaSVG upstream contract: " << error.what() << '\n';
    return 1;
}
