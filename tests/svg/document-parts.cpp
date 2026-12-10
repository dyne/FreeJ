#include "svg_document.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

using freej::SvgDocument;
using Handle = SvgDocument::Handle;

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

void checkAuthoredParts(const std::string& xml)
{
    SvgDocument document;
    require(!document.root() && !document.byId("fixture") && document.queryAll("*").empty(),
            "An empty document has no parts");
    require(document.load(xml), "Load the shared artwork fixture");
    const auto root = document.root();
    require(root && document.kind(root) == "svg" && document.id(root) == "fixture" &&
            root == document.byId("fixture") && root == document.query("svg") &&
            !document.parent(root), "The SVG root is a selectable authored element");

    const auto rig = document.byId("rig");
    const auto bolt = document.byId("bolt");
    const auto washer = document.byId("washer");
    const auto parts = document.children(bolt);
    require(rig && bolt && washer && document.kind(bolt) == "g" &&
            document.parent(rig) == root && document.children(rig) == std::vector<Handle>{bolt} &&
            document.parent(bolt) == rig && parts.size() == 3 && parts.front() == washer,
            "Nested artwork retains authored parentage and order");
    require(document.kind(washer) == "path" && document.children(washer).empty() &&
            document.getAttribute(washer, "d") == "M0 0H12V12H0Z M3 3H9V9H3Z",
            "Two contours remain one editable path");

    const auto left = parts[1];
    const auto right = parts[2];
    require(left != right && document.id(left).empty() && document.id(right).empty() &&
            document.kind(left) == "path" && document.kind(right) == "path" &&
            document.parent(left) == bolt && document.parent(right) == bolt,
            "Anonymous sibling paths retain separate identities");
    require(document.queryAll("#solidWasher, #bolt > path, #washer") ==
                std::vector<Handle>{washer, left, right, document.byId("solidWasher")},
            "Selector lists return distinct authored matches in tree order");
    require(document.query(".sibling") == left &&
            document.queryAll(".sibling") == std::vector<Handle>{left, right} &&
            document.queryAll(".sibling") == std::vector<Handle>{left, right},
            "Repeated queries map to the same canonical handles");
    require(!document.byId("") && !document.byId("BOLT") && !document.byId("absent") &&
            !document.query("#absent") && document.queryAll("#absent").empty(),
            "No match is deterministic and ID lookup is case sensitive");

    const auto definitions = document.byId("definitions");
    const auto tile = document.byId("tile");
    const auto stamp = document.byId("stamp");
    require(document.kind(definitions) == "defs" && document.parent(tile) == definitions &&
            document.isDefinition(definitions) && document.isDefinition(tile) &&
            !document.isDefinition(stamp) && !document.isDefinition(washer),
            "Definitions are distinguished from painted parts and instances");
    require(document.kind(stamp) == "use" && document.children(stamp).empty() &&
            document.query("use") == stamp && document.queryAll("#tile") == std::vector<Handle>{tile} &&
            document.queryAll("use *").empty() && document.duplicateIds().empty(),
            "Generated use descendants add neither selectable parts nor duplicate IDs");

    const auto label = document.byId("label");
    const auto text = document.children(label);
    require(document.kind(label) == "text" && text.size() == 1 &&
            document.kind(text.front()) == "#text" && document.parent(text.front()) == label &&
            document.textData(text.front()) == "K" && !document.textData(label) &&
            !document.getAttribute(text.front(), "id"),
            "Text content retains its own handle and parent");

    SvgDocument other;
    require(other.load(xml) && other.root() != root && !other.contains(root) &&
            other.kind(root).empty(), "Handles identify a specific document generation");
}

void checkDuplicateIds(const std::string& xml)
{
    SvgDocument document;
    require(document.load(xml), "Load the duplicate IDs fixture");
    const auto parts = document.children(document.root());
    require(parts.size() == 2 && parts[0] != parts[1] &&
            document.kind(parts[0]) == "rect" && document.kind(parts[1]) == "circle",
            "Distinct duplicate-ID elements remain addressable");
    require(!document.byId("duplicate") && document.id(parts[0]) == "duplicate" &&
            document.id(parts[1]) == "duplicate" &&
            document.duplicateIds() == std::vector<std::string>{"duplicate"},
            "Singular ID lookup reports the ambiguity");
    require(document.query("#duplicate") == parts.front() && document.queryAll("#duplicate") == parts,
            "Selectors still recover both ambiguous-ID parts in authored order");
}

} // namespace

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "Pass the SVG fixture directory");
        const std::filesystem::path fixtures(argv[1]);
        checkAuthoredParts(read(fixtures / "renderer-contract.svg"));
        checkDuplicateIds(read(fixtures / "duplicate-ids.svg"));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
