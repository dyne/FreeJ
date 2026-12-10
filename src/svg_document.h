#ifndef FREEJ_SVG_DOCUMENT_H
#define FREEJ_SVG_DOCUMENT_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace freej {

// Retained renderer state for one host. The owning host serializes access.
class SvgDocument {
public:
    static constexpr std::size_t maxXmlBytes = std::numeric_limits<int>::max();

    struct Handle {
        std::uint64_t generation = 0;
        std::size_t slot = 0;

        explicit operator bool() const { return generation != 0; }
        bool operator==(const Handle&) const = default;
    };

    struct Matrix {
        float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
        // A * B applies B first, then A.
        Matrix operator*(const Matrix& rhs) const;
        bool operator==(const Matrix&) const = default;
    };

    struct Bounds {
        float x, y, width, height;
    };

    struct Point {
        float x, y;
    };

    enum class Space { Element, Parent, Viewport };
    enum class Fit { Stretch, Contain };

    struct Target {
        int width, height;
        Fit fit;
        bool operator==(const Target&) const = default;
    };

    struct Frame {
        int width, height, stride;
        std::vector<std::uint8_t> pixels; // Straight-alpha RGBA, top row first.
    };

    struct Stats {
        std::uint64_t parses = 0; // Calls to LunaSVG's document parser, including failures.
        std::uint64_t layouts = 0;
        std::uint64_t frameRasters = 0;
        std::uint64_t elementRasters = 0;
        bool operator==(const Stats&) const = default;
    };

    SvgDocument();
    ~SvgDocument();

    // On success all prior handles become invalid. Failure preserves the current document.
    bool load(std::string_view xml);
    bool contains(Handle handle) const;
    Handle root() const;
    Handle byId(const std::string& id) const;
    Handle query(const std::string& selector) const;
    std::vector<Handle> queryAll(const std::string& selector) const;
    Handle parent(Handle handle) const;
    std::vector<Handle> children(Handle handle) const;

    // Element kinds use the renderer's SVG type names. It treats <a> as "g".
    // Text nodes report "#text" and invalid handles report an empty kind.
    std::string_view kind(Handle handle) const;
    std::string id(Handle handle) const;
    bool isDefinition(Handle handle) const;
    std::optional<std::string> getAttribute(Handle handle, const std::string& name) const;
    std::optional<std::string> textData(Handle handle) const;

    // One entry per ambiguous ID, in the order each first becomes ambiguous.
    std::vector<std::string> duplicateIds() const;

    bool hasAttribute(Handle handle, const std::string& name) const;
    bool supportsAttribute(Handle handle, std::string_view name) const;
    bool setAttribute(Handle handle, const std::string& name, const std::string& value);
    bool setAttributes(Handle handle, const std::map<std::string, std::string>& values);
    bool setFill(Handle handle, const std::string& paint);
    bool setStroke(Handle handle, const std::string& paint);
    bool setStrokeWidth(Handle handle, float width);
    bool setOpacity(Handle handle, float opacity);
    bool setVisible(Handle handle, bool visible);
    bool setTextData(Handle handle, const std::string& text);
    bool applyStyleSheet(std::string_view css);

    // The local/artwork matrix is the editable SVG transform attribute. For
    // nested SVG and use, parentMatrix also includes their intrinsic placement.
    std::optional<Matrix> localMatrix(Handle handle) const;
    std::optional<Matrix> authoredMatrix(Handle handle) const;
    std::optional<Matrix> parentMatrix(Handle handle) const;
    std::optional<Matrix> globalMatrix(Handle handle) const;
    bool setMatrix(Handle handle, Matrix matrix);
    bool resetToAuthoredTransform(Handle handle);
    // Relative operations post-multiply the current matrix in local SVG units.
    bool translate(Handle handle, float x, float y);
    bool rotate(Handle handle, float degrees, float cx = 0, float cy = 0);
    bool scale(Handle handle, float x, float y);
    bool shear(Handle handle, float x, float y);

    std::optional<Bounds> bounds(Handle handle, Space space) const;
    // Paint bounding boxes may hit transparent holes. The topmost element wins.
    Handle hitTest(float x, float y) const;
    std::optional<Point> viewportPoint(float x, float y, Target target) const;
    Handle hitTestPixels(float x, float y, Target target) const;
    std::shared_ptr<const Frame> render(Target target) const;
    std::shared_ptr<const Frame> renderElement(Handle handle, Target target) const;
    Stats stats() const { return stats_; }

private:
    bool compose(Handle handle, Matrix delta);
    struct State;
    std::unique_ptr<State> state_;
    mutable Stats stats_;
};

} // namespace freej

#endif
