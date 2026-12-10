#include "svg_document.h"

#include <lunasvg.h>
#include <plutovg.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <utility>

namespace freej {
namespace {

// Node's protected accessor exposes an opaque identity with document lifetime.
// Borrow it for the reverse index without depending on the pointee's layout.
struct NodeIdentity : private lunasvg::Node {
    static const lunasvg::SVGNode* of(const lunasvg::Node& handle)
    {
        return NodeIdentity(handle).node();
    }

private:
    explicit NodeIdentity(const lunasvg::Node& handle) : lunasvg::Node(handle) {}
};

constexpr std::string_view elementKinds[] = {
    "circle", "clipPath", "defs", "ellipse", "g", "image", "line",
    "linearGradient", "marker", "mask", "path", "pattern", "polygon",
    "polyline", "radialGradient", "rect", "stop", "style", "svg", "symbol",
    "text", "tspan", "use"
};

bool definesArtwork(std::string_view kind)
{
    return kind == "defs" || kind == "symbol" || kind == "clipPath" ||
           kind == "mask" || kind == "marker" || kind == "pattern" ||
           kind == "linearGradient" || kind == "radialGradient" || kind == "stop";
}

using Matrix = SvgDocument::Matrix;
using Target = SvgDocument::Target;
using Bounds = SvgDocument::Bounds;
using Frame = SvgDocument::Frame;

bool oneOf(std::string_view value, std::initializer_list<std::string_view> values)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}

bool finite(std::initializer_list<float> values)
{
    return std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); });
}

bool finite(Matrix m)
{
    return finite({m.a, m.b, m.c, m.d, m.e, m.f});
}

Matrix coefficients(lunasvg::Matrix m)
{
    return {m.a, m.b, m.c, m.d, m.e, m.f};
}

std::string_view trim(std::string_view value)
{
    constexpr std::string_view spaces = " \t\r\n\f";
    const auto start = value.find_first_not_of(spaces);
    if (start == std::string_view::npos)
        return {};
    return value.substr(start, value.find_last_not_of(spaces) - start + 1);
}

bool presentation(std::string_view name)
{
    return oneOf(name, {"fill", "stroke", "stroke-width", "opacity", "fill-opacity",
                        "stroke-opacity", "visibility", "display", "fill-rule"});
}

bool transformable(std::string_view kind, bool root)
{
    return !root && oneOf(kind, {"circle", "clipPath", "ellipse", "g", "image", "line",
                                 "path", "polygon", "polyline", "rect", "svg", "text", "use"});
}

bool supported(std::string_view kind, std::string_view name, bool root)
{
    if (name == "transform")
        return transformable(kind, root);
    if (presentation(name))
        return oneOf(kind, {"circle", "defs", "ellipse", "g", "image", "line", "marker",
                            "mask", "path", "pattern", "polygon", "polyline", "rect",
                            "svg", "symbol", "text", "tspan", "use"});
    if (kind == "path")
        return name == "d";
    if (kind == "rect")
        return oneOf(name, {"x", "y", "width", "height", "rx", "ry"});
    if (kind == "circle")
        return oneOf(name, {"cx", "cy", "r"});
    if (kind == "ellipse")
        return oneOf(name, {"cx", "cy", "rx", "ry"});
    if (kind == "line")
        return oneOf(name, {"x1", "x2", "y1", "y2"});
    if (kind == "svg")
        return oneOf(name, {"width", "height"}) || (!root && oneOf(name, {"x", "y"}));
    if (kind == "image")
        return oneOf(name, {"x", "y", "width", "height"});
    return oneOf(kind, {"use", "text", "tspan"}) && oneOf(name, {"x", "y"});
}

bool parseTransform(std::string_view text, Matrix& matrix)
{
    if (text.empty()) {
        matrix = {};
        return true;
    }
    plutovg_matrix_t value;
    const bool valid = plutovg_matrix_parse(&value, text.data(), static_cast<int>(text.size()));
    matrix = {value.a, value.b, value.c, value.d, value.e, value.f};
    return valid && finite(matrix);
}

bool validScalar(std::string_view value, bool opacity, bool nonNegative)
{
    std::string_view unit;
    for (const std::string_view suffix : {"%", "px", "em", "ex", "in", "cm", "mm", "pt", "pc"}) {
        if (value.ends_with(suffix)) {
            unit = suffix;
            value.remove_suffix(suffix.size());
            break;
        }
    }
    std::istringstream input{std::string(value)};
    input.imbue(std::locale::classic());
    float number;
    if (!(input >> std::noskipws >> number) || !std::isfinite(number) ||
        input.peek() != std::char_traits<char>::eof() || (nonNegative && number < 0))
        return false;
    if (opacity)
        return (unit.empty() && number <= 1) || (unit == "%" && number <= 100);
    return true;
}

bool validPaint(std::string_view paint)
{
    if (oneOf(paint, {"none", "currentColor", "inherit"}))
        return true;
    if (paint.starts_with("url(#") && paint.ends_with(')')) {
        const auto id = paint.substr(5, paint.size() - 6);
        return !id.empty() && id.find_first_of(" \t\r\n\f()'\"") == std::string_view::npos;
    }
    plutovg_color_t color;
    return !paint.empty() &&
           plutovg_color_parse(&color, paint.data(), static_cast<int>(paint.size())) ==
               static_cast<int>(paint.size());
}

bool validAttribute(std::string_view name, std::string_view value)
{
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        value.find('\0') != std::string_view::npos)
        return false;
    if (name == "transform") {
        Matrix matrix;
        return parseTransform(value, matrix);
    }
    if (name == "d") {
        if (value.empty())
            return true;
        if (value.front() != 'M' && value.front() != 'm')
            return false;
        const std::unique_ptr<plutovg_path_t, decltype(&plutovg_path_destroy)>
            path(plutovg_path_create(), plutovg_path_destroy);
        return path && plutovg_path_parse(path.get(), value.data(), static_cast<int>(value.size()));
    }
    if (name == "fill" || name == "stroke")
        return validPaint(value);
    if (name == "display")
        return oneOf(value, {"inline", "none", "inherit"});
    if (name == "visibility")
        return oneOf(value, {"visible", "hidden", "collapse", "inherit"});
    if (name == "fill-rule")
        return oneOf(value, {"nonzero", "evenodd", "inherit"});
    const bool opacity = oneOf(name, {"opacity", "fill-opacity", "stroke-opacity"});
    if (presentation(name) && value == "inherit")
        return true;
    return validScalar(value, opacity, opacity || oneOf(name, {
        "width", "height", "r", "rx", "ry", "stroke-width"
    }));
}

// Stylesheets may apply the editable presentation properties. A limited
// selector grammar gives callers an error for unsupported rules before any
// upstream mutation. query/queryAll use LunaSVG's broader selector grammar.
bool validStyleSelector(std::string_view input)
{
    constexpr std::string_view nameStart =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-";
    constexpr std::string_view nameChars =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-0123456789";
    const auto readName = [&](std::string_view& text) {
        if (text.empty() || nameStart.find(text.front()) == std::string_view::npos)
            return std::string_view{};
        const auto name = text.substr(0, text.find_first_not_of(nameChars));
        text.remove_prefix(name.size());
        return name;
    };
    input = trim(input);
    while (!input.empty()) {
        if (input.front() == '*') {
            input.remove_prefix(1);
        } else if (input.front() != '.' && input.front() != '#') {
            const auto tag = readName(input);
            if (tag != "a" && std::find(std::begin(elementKinds), std::end(elementKinds), tag) ==
                              std::end(elementKinds))
                return false;
        }
        while (!input.empty() && (input.front() == '.' || input.front() == '#')) {
            input.remove_prefix(1);
            if (readName(input).empty())
                return false;
        }
        const auto beforeTrim = input.size();
        input = trim(input);
        if (input.empty())
            return true;
        if (oneOf(input.substr(0, 1), {">", "+", "~", ","})) {
            input = trim(input.substr(1));
        } else if (input.size() == beforeTrim) {
            return false;
        }
    }
    return false;
}

std::optional<std::string> validatedStyleSheet(std::string_view css)
{
    std::string clean;
    while (!css.empty()) {
        const auto start = css.find("/*");
        clean.append(css.substr(0, start));
        if (start == std::string_view::npos)
            break;
        const auto end = css.find("*/", start + 2);
        if (end == std::string_view::npos)
            return std::nullopt;
        css.remove_prefix(end + 2);
    }
    if (clean.find('\0') != std::string::npos)
        return std::nullopt;
    auto rules = trim(clean);
    while (!rules.empty()) {
        const auto open = rules.find('{');
        const auto close = rules.find('}');
        if (open == std::string_view::npos || close == std::string_view::npos || close < open ||
            !validStyleSelector(rules.substr(0, open)))
            return std::nullopt;
        auto declarations = trim(rules.substr(open + 1, close - open - 1));
        if (declarations.empty())
            return std::nullopt;
        while (!declarations.empty()) {
            const auto semi = declarations.find(';');
            const auto declaration = declarations.substr(0, semi);
            const auto colon = declaration.find(':');
            if (colon == std::string_view::npos)
                return std::nullopt;
            const auto name = trim(declaration.substr(0, colon));
            auto value = trim(declaration.substr(colon + 1));
            if (value.ends_with("!important"))
                value = trim(value.substr(0, value.size() - 10));
            if (!presentation(name) || !validAttribute(name, value))
                return std::nullopt;
            declarations = semi == std::string_view::npos ? std::string_view{} :
                           trim(declarations.substr(semi + 1));
        }
        rules = trim(rules.substr(close + 1));
    }
    return clean;
}

std::string matrixAttribute(Matrix m)
{
    std::ostringstream matrix;
    matrix.imbue(std::locale::classic());
    matrix << std::setprecision(std::numeric_limits<float>::max_digits10)
           << "matrix(" << m.a << ' ' << m.b << ' ' << m.c << ' ' << m.d << ' '
           << m.e << ' ' << m.f << ')';
    return matrix.str();
}

std::string scalarAttribute(float value)
{
    std::ostringstream scalar;
    scalar.imbue(std::locale::classic());
    scalar << std::setprecision(std::numeric_limits<float>::max_digits10) << value;
    return scalar.str();
}

bool validTarget(Target target)
{
    // PlutoVG allocates with int width * height * 4 and caps each axis.
    constexpr int maxAxis = 1 << 15;
    return target.width > 0 && target.width < maxAxis &&
           target.height > 0 && target.height < maxAxis &&
           target.height <= std::numeric_limits<int>::max() / (target.width * 4) &&
           (target.fit == SvgDocument::Fit::Contain || target.fit == SvgDocument::Fit::Stretch);
}

std::optional<lunasvg::Matrix> fit(Bounds source, Target target)
{
    if (!finite({source.x, source.y, source.width, source.height}) ||
        source.width <= 0 || source.height <= 0)
        return std::nullopt;
    float sx = target.width / source.width;
    float sy = target.height / source.height;
    if (target.fit == SvgDocument::Fit::Contain)
        sx = sy = std::min(sx, sy);
    const float x = (target.width - source.width * sx) / 2 - source.x * sx;
    const float y = (target.height - source.height * sy) / 2 - source.y * sy;
    if (!finite({sx, sy, x, y}) || sx <= 0 || sy <= 0)
        return std::nullopt;
    return lunasvg::Matrix(sx, 0, 0, sy, x, y);
}

std::shared_ptr<const Frame> snapshot(lunasvg::Bitmap& bitmap)
{
    bitmap.convertToRGBA();
    const auto stride = bitmap.width() * 4;
    auto frame = std::make_shared<Frame>(Frame{bitmap.width(), bitmap.height(), stride, {}});
    frame->pixels.resize(static_cast<std::size_t>(stride) * frame->height);
    for (int y = 0; y < frame->height; ++y)
        std::memcpy(frame->pixels.data() + y * stride, bitmap.data() + y * bitmap.stride(), stride);
    return frame;
}

void clearLetterbox(lunasvg::Bitmap& bitmap, const lunasvg::Matrix& mapping,
                    Bounds viewport, Target target)
{
    const auto pixelBoundary = [](float edge, int size) {
        return static_cast<int>(std::clamp(std::ceil(edge - 0.5f), 0.f, static_cast<float>(size)));
    };
    const int left = pixelBoundary(mapping.e, target.width);
    const int right = pixelBoundary(mapping.e + mapping.a * viewport.width, target.width);
    const int top = pixelBoundary(mapping.f, target.height);
    const int bottom = pixelBoundary(mapping.f + mapping.d * viewport.height, target.height);
    if (left == 0 && right == target.width && top == 0 && bottom == target.height)
        return;
    for (int y = 0; y < target.height; ++y) {
        auto* row = bitmap.data() + y * bitmap.stride();
        if (y < top || y >= bottom) {
            std::memset(row, 0, target.width * 4);
        } else {
            std::memset(row, 0, left * 4);
            std::memset(row + right * 4, 0, (target.width - right) * 4);
        }
    }
}

std::atomic<std::uint64_t> nextGeneration{1};

} // namespace

struct SvgDocument::State {
    struct Part {
        lunasvg::Node node;
        Handle parent;
        std::vector<Handle> children;
        std::string_view kind;
        std::string id;
        bool definition;
        Matrix authoredTransform;
    };

    std::unique_ptr<lunasvg::Document> document;
    std::uint64_t generation = nextGeneration.fetch_add(1, std::memory_order_relaxed);
    std::vector<Part> parts;
    std::unordered_map<const lunasvg::SVGNode*, Handle> handles;
    std::unordered_map<std::string, Handle> ids;
    std::vector<std::string> duplicates;
    bool layoutDirty = true;
    std::optional<Target> cachedTarget;
    std::shared_ptr<const Frame> cachedFrame;

    void changed()
    {
        layoutDirty = true;
        cachedFrame.reset();
    }

    void observeLayout(Stats& stats)
    {
        if (layoutDirty) {
            document->updateLayout();
            layoutDirty = false;
            ++stats.layouts;
        }
    }

    Bounds viewport() const
    {
        return {0, 0, document->width(), document->height()};
    }

    void index()
    {
        std::unordered_map<const lunasvg::SVGNode*, std::string_view> kinds;
        for (auto kind : elementKinds) {
            for (const auto& element : document->querySelectorAll(std::string(kind)))
                kinds.emplace(NodeIdentity::of(element), kind);
        }

        // A stack preserves source order without recursion in the host index.
        std::vector<std::pair<lunasvg::Node, Handle>> pending{{document->documentElement(), {}}};
        while (!pending.empty()) {
            const auto [node, parent] = pending.back();
            pending.pop_back();
            const auto identity = NodeIdentity::of(node);
            const auto type = kinds.find(identity);
            const auto kind = node.isTextNode() ? "#text" :
                              type == kinds.end() ? "element" : type->second;
            const auto element = node.toElement();
            const auto id = element ? element.getAttribute("id") : std::string{};
            const bool definition = definesArtwork(kind) || (parent && parts[parent.slot].definition);
            const Handle handle{generation, parts.size()};
            Matrix authoredTransform;
            if (element && transformable(kind, !parent))
                parseTransform(element.getAttribute("transform"), authoredTransform);
            parts.push_back({node, parent, {}, kind, id, definition, authoredTransform});
            handles.emplace(identity, handle);
            if (parent)
                parts[parent.slot].children.push_back(handle);

            if (!id.empty()) {
                auto [entry, inserted] = ids.emplace(id, handle);
                if (!inserted && entry->second) {
                    duplicates.push_back(id);
                    entry->second = {};
                }
            }

            // A supported <use> has no authored drawable children. LunaSVG
            // inserts the instance under it while building the parsed document.
            if (element && kind != "use") {
                const auto nodes = element.children();
                for (auto child = nodes.rbegin(); child != nodes.rend(); ++child)
                    pending.emplace_back(*child, handle);
            }
        }
    }

    Handle find(const lunasvg::Node& node) const
    {
        const auto match = handles.find(NodeIdentity::of(node));
        return match == handles.end() ? Handle{} : match->second;
    }
};

SvgDocument::SvgDocument() = default;
SvgDocument::~SvgDocument() = default;

bool SvgDocument::load(std::string_view xml)
{
    if (xml.empty() || xml.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return false;
    ++stats_.parses;
    auto document = lunasvg::Document::loadFromData(xml.data(), xml.size());
    if (!document)
        return false;
    auto candidate = std::make_unique<State>();
    candidate->document = std::move(document);
    candidate->index();
    state_ = std::move(candidate);
    return true;
}

bool SvgDocument::contains(Handle handle) const
{
    return state_ && handle.generation == state_->generation && handle.slot < state_->parts.size();
}

SvgDocument::Handle SvgDocument::root() const
{
    return state_ ? Handle{state_->generation, 0} : Handle{};
}

SvgDocument::Handle SvgDocument::byId(const std::string& id) const
{
    if (!state_)
        return {};
    const auto found = state_->ids.find(id);
    if (found == state_->ids.end() || !found->second)
        return {};
    const auto handle = state_->find(state_->document->getElementById(id));
    return handle == found->second ? handle : Handle{};
}

SvgDocument::Handle SvgDocument::query(const std::string& selector) const
{
    if (state_) {
        for (const auto& element : state_->document->querySelectorAll(selector)) {
            if (const auto match = state_->find(element))
                return match;
        }
    }
    return {};
}

std::vector<SvgDocument::Handle> SvgDocument::queryAll(const std::string& selector) const
{
    std::vector<Handle> matches;
    if (state_) {
        for (const auto& element : state_->document->querySelectorAll(selector)) {
            if (const auto match = state_->find(element))
                matches.push_back(match);
        }
    }
    return matches;
}

SvgDocument::Handle SvgDocument::parent(Handle handle) const
{
    return contains(handle) ? state_->parts[handle.slot].parent : Handle{};
}

std::vector<SvgDocument::Handle> SvgDocument::children(Handle handle) const
{
    return contains(handle) ? state_->parts[handle.slot].children : std::vector<Handle>{};
}

std::string_view SvgDocument::kind(Handle handle) const
{
    return contains(handle) ? state_->parts[handle.slot].kind : std::string_view{};
}

std::string SvgDocument::id(Handle handle) const
{
    return contains(handle) ? state_->parts[handle.slot].id : std::string{};
}

bool SvgDocument::isDefinition(Handle handle) const
{
    return contains(handle) && state_->parts[handle.slot].definition;
}

std::optional<std::string> SvgDocument::getAttribute(Handle handle, const std::string& name) const
{
    if (contains(handle)) {
        const auto element = state_->parts[handle.slot].node.toElement();
        if (element && element.hasAttribute(name))
            return element.getAttribute(name);
    }
    return std::nullopt;
}

std::optional<std::string> SvgDocument::textData(Handle handle) const
{
    if (contains(handle)) {
        if (const auto text = state_->parts[handle.slot].node.toTextNode())
            return text.data();
    }
    return std::nullopt;
}

std::vector<std::string> SvgDocument::duplicateIds() const
{
    return state_ ? state_->duplicates : std::vector<std::string>{};
}

SvgDocument::Matrix SvgDocument::Matrix::operator*(const Matrix& rhs) const
{
    return {
        a * rhs.a + c * rhs.b, b * rhs.a + d * rhs.b,
        a * rhs.c + c * rhs.d, b * rhs.c + d * rhs.d,
        a * rhs.e + c * rhs.f + e, b * rhs.e + d * rhs.f + f
    };
}

bool SvgDocument::hasAttribute(Handle handle, const std::string& name) const
{
    return getAttribute(handle, name).has_value();
}

bool SvgDocument::supportsAttribute(Handle handle, std::string_view name) const
{
    return contains(handle) && supported(kind(handle), name, handle == root());
}

bool SvgDocument::setAttribute(Handle handle, const std::string& name, const std::string& value)
{
    const auto cleaned = trim(value);
    if (!supportsAttribute(handle, name) || !validAttribute(name, cleaned))
        return false;
    state_->parts[handle.slot].node.toElement().setAttribute(name, std::string(cleaned));
    state_->changed();
    return true;
}

bool SvgDocument::setAttributes(Handle handle, const std::map<std::string, std::string>& values)
{
    if (!contains(handle))
        return false;
    auto element = state_->parts[handle.slot].node.toElement();
    if (!element)
        return false;
    for (const auto& [name, value] : values) {
        if (!supportsAttribute(handle, name) || !validAttribute(name, trim(value)))
            return false;
    }
    for (const auto& [name, value] : values)
        element.setAttribute(name, std::string(trim(value)));
    if (!values.empty())
        state_->changed();
    return true;
}

bool SvgDocument::setFill(Handle handle, const std::string& paint)
{
    return setAttribute(handle, "fill", paint);
}

bool SvgDocument::setStroke(Handle handle, const std::string& paint)
{
    return setAttribute(handle, "stroke", paint);
}

bool SvgDocument::setStrokeWidth(Handle handle, float width)
{
    return finite({width}) && setAttribute(handle, "stroke-width", scalarAttribute(width));
}

bool SvgDocument::setOpacity(Handle handle, float opacity)
{
    return finite({opacity}) && setAttribute(handle, "opacity", scalarAttribute(opacity));
}

bool SvgDocument::setVisible(Handle handle, bool visible)
{
    return setAttribute(handle, "visibility", visible ? "visible" : "hidden");
}

bool SvgDocument::setTextData(Handle handle, const std::string& data)
{
    if (!contains(handle) || data.find('\0') != std::string::npos)
        return false;
    auto text = state_->parts[handle.slot].node.toTextNode();
    if (!text)
        return false;
    if (text.data() != data) {
        text.setData(data);
        state_->changed();
    }
    return true;
}

bool SvgDocument::applyStyleSheet(std::string_view css)
{
    if (!state_)
        return false;
    const auto clean = validatedStyleSheet(css);
    if (!clean)
        return false;
    if (!trim(*clean).empty()) {
        state_->document->applyStyleSheet(*clean);
        state_->changed();
    }
    return true;
}

std::optional<Matrix> SvgDocument::localMatrix(Handle handle) const
{
    if (!supportsAttribute(handle, "transform"))
        return std::nullopt;
    Matrix matrix;
    const auto element = state_->parts[handle.slot].node.toElement();
    parseTransform(element.getAttribute("transform"), matrix);
    return matrix;
}

std::optional<Matrix> SvgDocument::authoredMatrix(Handle handle) const
{
    if (!supportsAttribute(handle, "transform"))
        return std::nullopt;
    return state_->parts[handle.slot].authoredTransform;
}

std::optional<Matrix> SvgDocument::parentMatrix(Handle handle) const
{
    if (contains(handle)) {
        if (const auto element = state_->parts[handle.slot].node.toElement()) {
            state_->observeLayout(stats_);
            return coefficients(element.getLocalMatrix());
        }
    }
    return std::nullopt;
}

std::optional<Matrix> SvgDocument::globalMatrix(Handle handle) const
{
    if (contains(handle)) {
        if (const auto element = state_->parts[handle.slot].node.toElement()) {
            state_->observeLayout(stats_);
            return coefficients(element.getGlobalMatrix());
        }
    }
    return std::nullopt;
}

bool SvgDocument::setMatrix(Handle handle, Matrix matrix)
{
    return finite(matrix) && setAttribute(handle, "transform", matrixAttribute(matrix));
}

bool SvgDocument::resetToAuthoredTransform(Handle handle)
{
    const auto authored = authoredMatrix(handle);
    return authored && setMatrix(handle, *authored);
}

bool SvgDocument::compose(Handle handle, Matrix delta)
{
    const auto current = localMatrix(handle);
    return current && setMatrix(handle, *current * delta);
}

bool SvgDocument::translate(Handle handle, float x, float y)
{
    return compose(handle, {1, 0, 0, 1, x, y});
}

bool SvgDocument::rotate(Handle handle, float degrees, float cx, float cy)
{
    return finite({degrees, cx, cy}) &&
           compose(handle, coefficients(lunasvg::Matrix::rotated(degrees, cx, cy)));
}

bool SvgDocument::scale(Handle handle, float x, float y)
{
    return compose(handle, {x, 0, 0, y, 0, 0});
}

bool SvgDocument::shear(Handle handle, float x, float y)
{
    return compose(handle, {1, y, x, 1, 0, 0});
}

std::optional<Bounds> SvgDocument::bounds(Handle handle, Space space) const
{
    if (!contains(handle))
        return std::nullopt;
    const auto element = state_->parts[handle.slot].node.toElement();
    if (!element)
        return std::nullopt;
    state_->observeLayout(stats_);
    lunasvg::Box box;
    switch (space) {
    case Space::Element: box = element.getBoundingBox(); break;
    case Space::Parent: box = element.getLocalBoundingBox(); break;
    case Space::Viewport: box = element.getGlobalBoundingBox(); break;
    default: return std::nullopt;
    }
    return Bounds{box.x, box.y, box.w, box.h};
}

SvgDocument::Handle SvgDocument::hitTest(float x, float y) const
{
    if (!state_ || !finite({x, y}) || x < 0 || y < 0)
        return {};
    state_->observeLayout(stats_);
    const auto viewport = state_->viewport();
    if (x >= viewport.width || y >= viewport.height)
        return {};
    for (auto element = state_->document->elementFromPoint(x, y); element; element = element.parentElement()) {
        if (const auto handle = state_->find(element))
            return handle;
    }
    return {};
}

std::optional<SvgDocument::Point> SvgDocument::viewportPoint(float x, float y, Target target) const
{
    if (!state_ || !validTarget(target) || !finite({x, y}) ||
        x < 0 || y < 0 || x >= target.width || y >= target.height)
        return std::nullopt;
    state_->observeLayout(stats_);
    const auto viewport = state_->viewport();
    const auto mapping = fit(viewport, target);
    if (!mapping)
        return std::nullopt;
    const Point point{(x - mapping->e) / mapping->a, (y - mapping->f) / mapping->d};
    if (point.x < 0 || point.y < 0 || point.x >= viewport.width || point.y >= viewport.height)
        return std::nullopt;
    return point;
}

SvgDocument::Handle SvgDocument::hitTestPixels(float x, float y, Target target) const
{
    const auto point = viewportPoint(x, y, target);
    return point ? hitTest(point->x, point->y) : Handle{};
}

std::shared_ptr<const Frame> SvgDocument::render(Target target) const
{
    if (!state_ || !validTarget(target))
        return {};
    if (state_->cachedFrame && state_->cachedTarget == target)
        return state_->cachedFrame;
    state_->observeLayout(stats_);
    const auto viewport = state_->viewport();
    auto bitmap = lunasvg::Bitmap(target.width, target.height);
    if (bitmap.isNull())
        return {};
    if (const auto mapping = fit(viewport, target)) {
        state_->document->render(bitmap, *mapping);
        if (target.fit == Fit::Contain)
            clearLetterbox(bitmap, *mapping, viewport, target);
    }
    state_->cachedFrame = snapshot(bitmap);
    state_->cachedTarget = target;
    ++stats_.frameRasters;
    return state_->cachedFrame;
}

std::shared_ptr<const Frame> SvgDocument::renderElement(Handle handle, Target target) const
{
    if (!validTarget(target))
        return {};
    const auto elementBounds = bounds(handle, Space::Parent);
    if (!elementBounds)
        return {};
    auto bitmap = lunasvg::Bitmap(target.width, target.height);
    if (bitmap.isNull())
        return {};
    if (const auto mapping = fit(*elementBounds, target))
        state_->parts[handle.slot].node.toElement().render(bitmap, *mapping);
    auto frame = snapshot(bitmap);
    ++stats_.elementRasters;
    return frame;
}

} // namespace freej
