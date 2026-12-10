#include "lunasvg_layer_js.h"
#include "lunasvg_layer.h"

#include <callbacks_js.h>
#include <factory.h>
#include <jsparser.h>
#include <js/GCAPI.h>
#include <js/PropertyDescriptor.h>
#include <js/experimental/TypedData.h>
#include <jsfriendapi.h>
#include <lunasvg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>

namespace {

using Document = freej::SvgDocument;

enum LayerSlot { NativeLayer, NodeCache, CacheGenerationLow, CacheGenerationHigh, LayerSlots };
enum NodeSlot { Owner, PartIndex, NodeGenerationLow, NodeGenerationHigh, NodeSlots };

const JSClass svg_node_class = {"SVGNode", JSCLASS_HAS_RESERVED_SLOTS(NodeSlots)};

std::uint64_t get_generation(JSObject *object, unsigned low, unsigned high) {
    const auto lo = JS::GetReservedSlot(object, low);
    const auto hi = JS::GetReservedSlot(object, high);
    if (lo.isUndefined())
        return 0;
    return static_cast<std::uint32_t>(lo.toNumber()) |
           (std::uint64_t(static_cast<std::uint32_t>(hi.toNumber())) << 32);
}

void set_generation(JSObject *object, unsigned low, unsigned high, std::uint64_t generation) {
    JS::SetReservedSlot(object, low, JS::NumberValue(static_cast<std::uint32_t>(generation)));
    JS::SetReservedSlot(object, high, JS::NumberValue(static_cast<std::uint32_t>(generation >> 32)));
}

template<typename Operation>
bool report_allocation_failure(JSContext *cx, Operation operation) {
    try {
        return operation();
    } catch (const std::bad_alloc &) {
        JS_ReportOutOfMemory(cx);
        return false;
    }
}

template<BindingMethod method>
JS(svg_layer_method) {
    return report_allocation_failure(cx, [&] { return method(cx, obj, argc, argv, rval); });
}

struct SelectedPart {
    Document::Handle handle;
    bool text = false;
};

SelectedPart selected_part(const Document &document, Document::Handle handle) {
    return {handle, document.kind(handle) == "#text"};
}

bool wrap_part(JSContext *cx, JS::HandleObject layer, SelectedPart part, JS::MutableHandleValue value) {
    if (!part.handle) {
        value.setNull();
        return true;
    }
    // The XML byte limit also bounds the number of authored nodes. Each
    // generation gets a fresh cache, shared by every lookup on this wrapper.
    const auto index = static_cast<std::uint32_t>(part.handle.slot);
    JS::RootedObject cache(cx);
    if (get_generation(layer, CacheGenerationLow, CacheGenerationHigh) == part.handle.generation &&
        JS::GetReservedSlot(layer, NodeCache).isObject()) {
        cache = &JS::GetReservedSlot(layer, NodeCache).toObject();
    } else {
        cache = JS_NewObjectWithGivenProto(cx, nullptr, nullptr);
        if (!cache)
            return false;
        JS::SetReservedSlot(layer, NodeCache, JS::ObjectValue(*cache));
        set_generation(layer, CacheGenerationLow, CacheGenerationHigh, part.handle.generation);
    }
    if (!JS_GetElement(cx, cache, index, value))
        return false;
    if (value.isObject())
        return true;

    JS::RootedObject prototype(cx, js_execution(cx)->svg_node_prototype(part.text));
    JS::RootedObject node(cx, JS_NewObjectWithGivenProto(cx, &svg_node_class, prototype));
    if (!node)
        return false;
    // The traced layer reference and value-only handle are enough to borrow
    // a part. The realm owns and clears the native layer slot at teardown.
    JS::SetReservedSlot(node, Owner, JS::ObjectValue(*layer));
    JS::SetReservedSlot(node, PartIndex, JS::NumberValue(index));
    set_generation(node, NodeGenerationLow, NodeGenerationHigh, part.handle.generation);
    value.setObject(*node);
    return JS_DefineElement(cx, cache, index, value, JSPROP_ENUMERATE);
}

bool wrap_parts(JSContext *cx, JS::HandleObject layer, const std::vector<SelectedPart> &parts,
                JS::MutableHandleValue value) {
    JS::RootedObject array(cx, JS::NewArrayObject(cx, parts.size()));
    JS::RootedValue item(cx);
    if (!array)
        return false;
    for (std::uint32_t i = 0; i < parts.size(); ++i) {
        if (!wrap_part(cx, layer, parts[i], &item) ||
            !JS_DefineElement(cx, array, i, item, JSPROP_ENUMERATE))
            return false;
    }
    value.setObject(*array);
    return true;
}

template<typename Operation>
bool with_node(JSContext *cx, JS::HandleValue receiver, JS::MutableHandleObject owner, Operation operation) {
    if (!receiver.isObject() || JS::GetClass(&receiver.toObject()) != &svg_node_class)
        JS_ERROR("expected an SVG node");

    auto *node = &receiver.toObject();
    owner.set(&JS::GetReservedSlot(node, Owner).toObject());
    const auto handle = Document::Handle{get_generation(node, NodeGenerationLow, NodeGenerationHigh),
        static_cast<std::uint32_t>(JS::GetReservedSlot(node, PartIndex).toNumber())};
    auto *layer = static_cast<LunaSvgLayer *>(js_private(owner));
    bool valid = false;
    if (layer) {
        layer->with_svg_document([&](Document &document) {
            if (document.contains(handle)) {
                valid = true;
                operation(document, handle);
            }
        });
    }
    if (!valid)
        JS_ERROR("SVG node is stale");
    return true;
}

bool return_string(JSContext *cx, JS::MutableHandleValue value, std::string_view text) {
    auto *string = js_new_utf8_string(cx, text.data(), text.size());
    if (!string)
        return false;
    value.setString(string);
    return true;
}

bool read_float(JSContext *cx, JS::HandleValue value, float &result) {
    double number;
    if (!js_get_double(cx, value, number))
        return false;
    if (std::abs(number) > std::numeric_limits<float>::max())
        JS_ERROR("number exceeds the SVG coordinate range");
    result = static_cast<float>(number);
    return true;
}

bool read_dimension(JSContext *cx, JS::HandleValue value, int &result) {
    double number;
    if (!js_get_double(cx, value, number))
        return false;
    if (number <= 0 || number != std::floor(number) || number > std::numeric_limits<int>::max())
        JS_ERROR("SVG dimensions must be positive integers");
    result = static_cast<int>(number);
    return true;
}

using NumberProperty = std::pair<const char *, double>;

JSObject *number_object(JSContext *cx, std::initializer_list<NumberProperty> fields) {
    JS::RootedObject object(cx, JS_NewPlainObject(cx));
    if (!object)
        return nullptr;
    for (const auto &[name, value] : fields) {
        if (!JS_DefineProperty(cx, object, name, value, JSPROP_ENUMERATE))
            return nullptr;
    }
    return object;
}

bool return_object(JSObject *object, JS::MutableHandleValue result) {
    if (!object)
        return false;
    result.setObject(*object);
    return true;
}

template<typename Operation>
bool edit_node(JSContext *cx, const JS::CallArgs &args, Operation operation, const char *reason) {
    JS::RootedObject owner(cx);
    bool edited = false;
    if (!with_node(cx, args.thisv(), &owner, [&](Document &document, Document::Handle part) {
        edited = operation(document, part);
    }))
        return false;
    if (!edited)
        JS_ERROR(reason);
    args.rval().setBoolean(true);
    return true;
}

template<bool (*method)(JSContext *, const JS::CallArgs &)>
bool node_method(JSContext *cx, unsigned argc, JS::Value *frame) {
    return report_allocation_failure(cx, [&] { return method(cx, JS::CallArgsFromVp(argc, frame)); });
}

bool svg_attribute_value(JSContext *cx, JS::HandleValue value, std::string &text) {
    if (value.isNumber()) {
        double finite;
        if (!js_get_double(cx, value, finite))
            return false;
        JS::RootedString string(cx, JS::ToString(cx, value));
        if (!string)
            return false;
        return js_get_string(cx, JS::StringValue(string), text);
    }
    return js_get_string(cx, value, text);
}

enum class Attribute { Has, Get, Supports, Set };

template<Attribute operation>
bool node_attribute(JSContext *cx, const JS::CallArgs &args) {
    if (args.length() < (operation == Attribute::Set ? 2u : 1u))
        JS_ERROR("SVG attribute method requires a name and a value when setting");
    std::string name;
    if (!js_get_string(cx, args[0], name))
        return false;
    if constexpr (operation == Attribute::Set) {
        std::string value;
        if (!svg_attribute_value(cx, args[1], value))
            return false;
        return edit_node(cx, args, [&](Document &document, Document::Handle part) {
            return document.setAttribute(part, name, value);
        }, "unsupported SVG attribute or invalid value");
    } else {
        JS::RootedObject owner(cx);
        std::optional<std::string> value;
        bool matches = false;
        if (!with_node(cx, args.thisv(), &owner, [&](Document &document, Document::Handle part) {
            if constexpr (operation == Attribute::Supports)
                matches = document.supportsAttribute(part, name);
            else if constexpr (operation == Attribute::Has)
                matches = document.hasAttribute(part, name);
            else
                value = document.getAttribute(part, name);
        }))
            return false;
        if constexpr (operation == Attribute::Get) {
            if (value)
                return return_string(cx, args.rval(), *value);
            args.rval().setNull();
        } else {
            args.rval().setBoolean(matches);
        }
        return true;
    }
}

bool node_attributes(JSContext *cx, const JS::CallArgs &args) {
    if (!args.length() || !args[0].isObject() || !JS::IsPlainObject(&args[0].toObject()))
        JS_ERROR("expected a plain SVG attribute map");
    JS::RootedObject map(cx, &args[0].toObject());
    JS::RootedIdVector keys(cx);
    if (!js::GetPropertyKeys(cx, map, JSITER_OWNONLY | JSITER_SYMBOLS, &keys))
        return false;
    std::map<std::string, std::string> attributes;
    for (const auto key : keys) {
        JS::RootedId id(cx, key);
        JS::RootedValue name(cx), value(cx);
        JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> property(cx);
        if (!JS_IdToValue(cx, id, &name) || !JS_GetOwnPropertyDescriptorById(cx, map, id, &property))
            return false;
        if (!name.isString() || property.isNothing() || !property->isDataDescriptor())
            JS_ERROR("SVG attributes require string keys and data properties");
        value.set(property->value());
        std::string attribute, text;
        if (!js_get_string(cx, name, attribute) || !svg_attribute_value(cx, value, text))
            return false;
        attributes.emplace(std::move(attribute), std::move(text));
    }
    return edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return document.setAttributes(part, attributes);
    }, "unsupported SVG attribute or invalid value in attribute map");
}

template<auto method>
bool node_paint(JSContext *cx, const JS::CallArgs &args) {
    std::string paint;
    if (!args.length())
        JS_ERROR("expected an SVG paint value");
    if (!js_get_string(cx, args[0], paint))
        return false;
    return edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return (document.*method)(part, paint);
    }, "unsupported SVG paint or invalid value");
}

template<auto method>
bool node_scalar(JSContext *cx, const JS::CallArgs &args) {
    if (!args.length())
        JS_ERROR("expected an SVG presentation number");
    double value;
    if (!js_get_double(cx, args[0], value))
        return false;
    constexpr double maximum = method == &Document::setOpacity ? 1 : std::numeric_limits<float>::max();
    if (value < 0 || value > maximum)
        JS_ERROR("out-of-range SVG presentation value");
    return edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return (document.*method)(part, static_cast<float>(value));
    }, "unsupported SVG presentation attribute");
}

bool node_visibility(JSContext *cx, const JS::CallArgs &args) {
    if (!args.length() || !args[0].isBoolean())
        JS_ERROR("expected a boolean SVG visibility value");
    const bool visible = args[0].toBoolean();
    return edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return document.setVisible(part, visible);
    }, "unsupported SVG visibility attribute");
}

bool node_text_set(JSContext *cx, const JS::CallArgs &args) {
    std::string text;
    if (!args.length())
        JS_ERROR("expected SVG text data");
    if (!js_get_string(cx, args[0], text))
        return false;
    if (!edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return document.setTextData(part, text);
    }, "expected an SVG text node and valid text data"))
        return false;
    args.rval().setUndefined();
    return true;
}

constexpr std::array matrix_fields{
    std::pair{"a", &Document::Matrix::a}, std::pair{"b", &Document::Matrix::b},
    std::pair{"c", &Document::Matrix::c}, std::pair{"d", &Document::Matrix::d},
    std::pair{"e", &Document::Matrix::e}, std::pair{"f", &Document::Matrix::f}
};

bool return_matrix(JSContext *cx, JS::MutableHandleValue value, const Document::Matrix &matrix) {
    JS::RootedObject object(cx, JS_NewPlainObject(cx));
    if (!object)
        return false;
    for (const auto &[name, field] : matrix_fields) {
        const auto coefficient = matrix.*field;
        if (!std::isfinite(coefficient))
            JS_ERROR("SVG matrix result exceeds the coordinate range");
        if (!JS_DefineProperty(cx, object, name, static_cast<double>(coefficient), JSPROP_ENUMERATE))
            return false;
    }
    return return_object(object, value);
}

bool read_matrix(JSContext *cx, JS::HandleValue value, Document::Matrix &matrix) {
    if (!value.isObject() || !JS::IsPlainObject(&value.toObject()))
        JS_ERROR("expected an SVG matrix object");
    JS::RootedObject object(cx, &value.toObject());
    JS::RootedValue coefficient(cx);
    for (const auto &[name, field] : matrix_fields) {
        if (!JS_GetProperty(cx, object, name, &coefficient) || !read_float(cx, coefficient, matrix.*field))
            return false;
    }
    return true;
}

template<auto method>
bool node_matrix(JSContext *cx, const JS::CallArgs &args) {
    JS::RootedObject owner(cx);
    std::optional<Document::Matrix> matrix;
    if (!with_node(cx, args.thisv(), &owner, [&](Document &document, Document::Handle part) {
        matrix = (document.*method)(part);
    }))
        return false;
    if (!matrix) {
        args.rval().setNull();
        return true;
    }
    return return_matrix(cx, args.rval(), *matrix);
}

bool node_matrix_set(JSContext *cx, const JS::CallArgs &args) {
    if (args.length() != matrix_fields.size())
        JS_ERROR("setMatrix requires six SVG coefficients");
    Document::Matrix matrix;
    for (std::size_t i = 0; i < matrix_fields.size(); ++i) {
        if (!read_float(cx, args[i], matrix.*matrix_fields[i].second))
            return false;
    }
    return edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return document.setMatrix(part, matrix);
    }, "SVG transform is unsupported on this node or invalid");
}

bool read_rotation(JSContext *cx, const JS::CallArgs &args, float &degrees, float &x, float &y) {
    if (args.length() != 1 && args.length() != 3)
        JS_ERROR("SVG rotation requires degrees and an optional pair of pivot coordinates");
    return read_float(cx, args[0], degrees) &&
           (args.length() == 1 || (read_float(cx, args[1], x) && read_float(cx, args[2], y)));
}

bool node_rotate(JSContext *cx, const JS::CallArgs &args) {
    float degrees, x = 0, y = 0;
    if (!read_rotation(cx, args, degrees, x, y))
        return false;
    return edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return document.rotate(part, degrees, x, y);
    }, "SVG rotation is unsupported on this node or invalid");
}

template<auto method>
bool node_pair_transform(JSContext *cx, const JS::CallArgs &args) {
    if (args.length() != 2)
        JS_ERROR("SVG transform requires two numbers");
    float x, y;
    if (!read_float(cx, args[0], x) || !read_float(cx, args[1], y))
        return false;
    return edit_node(cx, args, [&](Document &document, Document::Handle part) {
        return (document.*method)(part, x, y);
    }, "SVG transform is unsupported on this node or invalid");
}

bool node_reset(JSContext *cx, const JS::CallArgs &args) {
    return edit_node(cx, args, [](Document &document, Document::Handle part) {
        return document.resetToAuthoredTransform(part);
    }, "SVG transform is unsupported on this node");
}

bool rotation_matrix(JSContext *cx, unsigned argc, JS::Value *frame) {
    const auto args = JS::CallArgsFromVp(argc, frame);
    float degrees, x = 0, y = 0;
    if (!read_rotation(cx, args, degrees, x, y))
        return false;
    const auto matrix = lunasvg::Matrix::rotated(degrees, x, y);
    return return_matrix(cx, args.rval(), {matrix.a, matrix.b, matrix.c, matrix.d, matrix.e, matrix.f});
}

bool multiply_matrices(JSContext *cx, unsigned argc, JS::Value *frame) {
    const auto args = JS::CallArgsFromVp(argc, frame);
    if (argc != 2)
        JS_ERROR("multiplyMatrices requires two SVG matrices");
    Document::Matrix left, right;
    if (!read_matrix(cx, args[0], left) || !read_matrix(cx, args[1], right))
        return false;
    return return_matrix(cx, args.rval(), left * right);
}

bool invert_matrix(JSContext *cx, unsigned argc, JS::Value *frame) {
    const auto args = JS::CallArgsFromVp(argc, frame);
    if (argc != 1)
        JS_ERROR("invertMatrix requires one SVG matrix");
    Document::Matrix matrix;
    if (!read_matrix(cx, args[0], matrix))
        return false;
    const double a = matrix.a, b = matrix.b, c = matrix.c, d = matrix.d, e = matrix.e, f = matrix.f;
    const double determinant = a * d - b * c;
    if (determinant == 0) {
        args.rval().setNull();
        return true;
    }
    return return_object(number_object(cx, {{"a", d / determinant}, {"b", -b / determinant},
        {"c", -c / determinant}, {"d", a / determinant}, {"e", (c * f - d * e) / determinant},
        {"f", (b * e - a * f) / determinant}}), args.rval());
}

bool node_bounds(JSContext *cx, const JS::CallArgs &args) {
    Document::Space space = Document::Space::Element;
    if (args.length() && !args[0].isUndefined()) {
        std::string name;
        if (!js_get_string(cx, args[0], name))
            return false;
        if (name == "parent")
            space = Document::Space::Parent;
        else if (name == "global")
            space = Document::Space::Viewport;
        else if (name != "element")
            JS_ERROR("expected SVG bounds space 'element', 'parent' or 'global'");
    }
    JS::RootedObject owner(cx);
    std::optional<Document::Bounds> bounds;
    if (!with_node(cx, args.thisv(), &owner, [&](Document &document, Document::Handle part) {
        bounds = document.bounds(part, space);
    }))
        return false;
    if (!bounds) {
        args.rval().setNull();
        return true;
    }
    return return_object(number_object(cx, {{"x", bounds->x}, {"y", bounds->y},
        {"width", bounds->width}, {"height", bounds->height}}), args.rval());
}

bool node_render(JSContext *cx, const JS::CallArgs &args) {
    if (args.length() < 2)
        JS_ERROR("renderElement requires width and height");
    Document::Target target{0, 0, Document::Fit::Contain};
    if (!read_dimension(cx, args[0], target.width) || !read_dimension(cx, args[1], target.height))
        return false;
    if (args.length() > 2 && !args[2].isUndefined()) {
        std::string fit;
        if (!js_get_string(cx, args[2], fit))
            return false;
        if (fit == "stretch")
            target.fit = Document::Fit::Stretch;
        else if (fit != "contain")
            JS_ERROR("expected SVG snapshot fit 'contain' or 'stretch'");
    }
    JS::RootedObject owner(cx);
    std::shared_ptr<const Document::Frame> snapshot;
    if (!with_node(cx, args.thisv(), &owner, [&](Document &document, Document::Handle part) {
        snapshot = document.renderElement(part, target);
    }))
        return false;
    if (!snapshot)
        JS_ERROR("could not render SVG element with the given dimensions");
    JS::RootedObject pixels(cx, JS_NewUint8Array(cx, snapshot->pixels.size()));
    JS::RootedObject result(cx, number_object(cx, {{"width", snapshot->width}, {"height", snapshot->height},
                                                  {"stride", snapshot->stride}}));
    JS::RootedString alpha(cx, JS_NewStringCopyZ(cx, "straight"));
    if (!pixels || !result || !alpha)
        return false;
    {
        JS::AutoCheckCannotGC no_gc;
        bool shared;
        std::memcpy(JS_GetUint8ArrayData(pixels, &shared, no_gc), snapshot->pixels.data(), snapshot->pixels.size());
    }
    return JS_DefineProperty(cx, result, "pixels", pixels, JSPROP_ENUMERATE) &&
           JS_DefineProperty(cx, result, "alpha", alpha, JSPROP_ENUMERATE) &&
           return_object(result, args.rval());
}

enum class NodeField { Parent, Children, Kind, Id, Data };

template<NodeField field>
bool node_property(JSContext *cx, unsigned argc, JS::Value *frame) {
    auto args = JS::CallArgsFromVp(argc, frame);
    return report_allocation_failure(cx, [&] {
        JS::RootedObject owner(cx);
        SelectedPart parent;
        std::vector<SelectedPart> children;
        std::optional<std::string> text;
        if (!with_node(cx, args.thisv(), &owner, [&](Document &document, Document::Handle handle) {
            if constexpr (field == NodeField::Parent) {
                parent = selected_part(document, document.parent(handle));
            } else if constexpr (field == NodeField::Children) {
                for (auto child : document.children(handle))
                    children.push_back(selected_part(document, child));
            } else if constexpr (field == NodeField::Kind) {
                text = document.kind(handle);
            } else if constexpr (field == NodeField::Id) {
                auto id = document.id(handle);
                if (!id.empty())
                    text = std::move(id);
            } else {
                text = document.textData(handle);
            }
        }))
            return false;
        if constexpr (field == NodeField::Parent)
            return wrap_part(cx, owner, parent, args.rval());
        if constexpr (field == NodeField::Children)
            return wrap_parts(cx, owner, children, args.rval());
        if (text)
            return return_string(cx, args.rval(), *text);
        if constexpr (field == NodeField::Data)
            JS_ERROR("expected an SVG text node");
        args.rval().setNull();
        return true;
    });
}

JSP(svg_root) {
    GET_LAYER(LunaSvgLayer);
    SelectedPart root;
    lay->with_svg_document([&](Document &document) { root = selected_part(document, document.root()); });
    return wrap_part(cx, obj, root, vp);
}

enum class Lookup { Id, First, All };

template<Lookup lookup>
JS(svg_lookup) {
    GET_LAYER(LunaSvgLayer);
    JS_CHECK_ARGC(1);
    std::string key;
    if (!js_get_string(cx, argv[0], key))
        return false;
    SelectedPart result;
    std::vector<SelectedPart> matches;
    bool ambiguous = false;
    lay->with_svg_document([&](Document &document) {
        if constexpr (lookup == Lookup::All) {
            for (auto match : document.queryAll(key))
                matches.push_back(selected_part(document, match));
        } else if constexpr (lookup == Lookup::First) {
            result = selected_part(document, document.query(key));
        } else {
            result = selected_part(document, document.byId(key));
            if (!result.handle) {
                const auto duplicates = document.duplicateIds();
                ambiguous = std::find(duplicates.begin(), duplicates.end(), key) != duplicates.end();
            }
        }
    });
    if (ambiguous) {
        JS_ReportErrorUTF8(cx, "ambiguous SVG id '%s'", key.c_str());
        return false;
    }
    if constexpr (lookup == Lookup::All)
        return wrap_parts(cx, obj, matches, rval);
    return wrap_part(cx, obj, result, rval);
}

template<bool file>
JS(svg_load) {
    GET_LAYER(LunaSvgLayer);
    JS_CHECK_ARGC(1);
    std::string source;
    if (!js_get_string(cx, argv[0], source))
        return false;
    if constexpr (file) {
        if (source.find('\0') != std::string::npos)
            JS_ERROR("SVG file path contains a null character");
    }
    const bool loaded = file ? lay->open(source.c_str()) : lay->load_svg(source);
    if (loaded)
        JS::SetReservedSlot(obj, NodeCache, JS::UndefinedValue());
    rval.setBoolean(loaded);
    return true;
}

JS(svg_close) {
    GET_LAYER(LunaSvgLayer);
    lay->close();
    JS::SetReservedSlot(obj, NodeCache, JS::UndefinedValue());
    return true;
}

JS(svg_stylesheet) {
    GET_LAYER(LunaSvgLayer);
    JS_CHECK_ARGC(1);
    std::string css;
    if (!js_get_string(cx, argv[0], css))
        return false;
    bool applied = false;
    lay->with_svg_document([&](Document &document) { applied = document.applyStyleSheet(css); });
    if (!applied)
        JS_ERROR("could not apply SVG stylesheet: load artwork and use supported CSS");
    rval.setBoolean(true);
    return true;
}

enum class Pick { Viewport, Pixels, Convert };

template<Pick operation>
JS(svg_pick) {
    GET_LAYER(LunaSvgLayer);
    JS_CHECK_ARGC(2);
    float x, y;
    if (!read_float(cx, argv[0], x) || !read_float(cx, argv[1], y))
        return false;
    SelectedPart hit;
    std::optional<Document::Point> point;
    lay->with_svg_document([&](Document &document) {
        if constexpr (operation == Pick::Viewport) {
            hit = selected_part(document, document.hitTest(x, y));
        } else {
            const Document::Target target{lay->geo.w, lay->geo.h, Document::Fit::Contain};
            if constexpr (operation == Pick::Pixels)
                hit = selected_part(document, document.hitTestPixels(x, y, target));
            else
                point = document.viewportPoint(x, y, target);
        }
    });
    if constexpr (operation != Pick::Convert)
        return wrap_part(cx, obj, hit, rval);
    if (point)
        return return_object(number_object(cx, {{"x", point->x}, {"y", point->y}}), rval);
    rval.setNull();
    return true;
}

template<bool explicit_backend>
JS(svg_construct) {
    return report_allocation_failure(cx, [&] {
        if (!js_get_owner(cx))
            return false;
        JS_CHECK_ARGC(2);
        int width, height;
        if (!read_dimension(cx, argv[0], width) || !read_dimension(cx, argv[1], height))
            return false;
        std::unique_ptr<Layer> layer(explicit_backend ? Factory<Layer>::new_instance("SVGLayer", "lunasvg")
                                                    : Factory<Layer>::new_instance("SVGLayer"));
        auto *svg = dynamic_cast<LunaSvgLayer *>(layer.get());
        if (!svg || !svg->init(width, height))
            JS_ERROR("cannot create a retained SVG layer with the given dimensions");
        svg->jsclass = &svg_layer_class;
        js_set_private(obj, svg);
        return js_own_layer(cx, obj, layer.release());
    });
}

JSPropertySpec node_properties[] = {
    JS_PSG("parent", node_property<NodeField::Parent>, JSPROP_ENUMERATE),
    JS_PSG("children", node_property<NodeField::Children>, JSPROP_ENUMERATE),
    JS_PSG("kind", node_property<NodeField::Kind>, JSPROP_ENUMERATE),
    JS_PSG("id", node_property<NodeField::Id>, JSPROP_ENUMERATE),
    JS_PS_END
};

JSPropertySpec text_properties[] = {
    JS_PSGS("data", node_property<NodeField::Data>, node_method<node_text_set>, JSPROP_ENUMERATE),
    JS_PS_END
};

JSFunctionSpec node_methods[] = {
    JS_FN("hasAttribute", node_method<node_attribute<Attribute::Has>>, 1, 0),
    JS_FN("getAttribute", node_method<node_attribute<Attribute::Get>>, 1, 0),
    JS_FN("supportsAttribute", node_method<node_attribute<Attribute::Supports>>, 1, 0),
    JS_FN("setAttribute", node_method<node_attribute<Attribute::Set>>, 2, 0),
    JS_FN("setAttributes", node_method<node_attributes>, 1, 0),
    JS_FN("setFill", node_method<node_paint<&Document::setFill>>, 1, 0),
    JS_FN("setStroke", node_method<node_paint<&Document::setStroke>>, 1, 0),
    JS_FN("setStrokeWidth", node_method<node_scalar<&Document::setStrokeWidth>>, 1, 0),
    JS_FN("setOpacity", node_method<node_scalar<&Document::setOpacity>>, 1, 0),
    JS_FN("setVisible", node_method<node_visibility>, 1, 0),
    JS_FN("localMatrix", node_method<node_matrix<&Document::localMatrix>>, 0, 0),
    JS_FN("authoredMatrix", node_method<node_matrix<&Document::authoredMatrix>>, 0, 0),
    JS_FN("parentMatrix", node_method<node_matrix<&Document::parentMatrix>>, 0, 0),
    JS_FN("globalMatrix", node_method<node_matrix<&Document::globalMatrix>>, 0, 0),
    JS_FN("setMatrix", node_method<node_matrix_set>, 6, 0),
    JS_FN("translate", node_method<node_pair_transform<&Document::translate>>, 2, 0),
    JS_FN("rotate", node_method<node_rotate>, 1, 0),
    JS_FN("scale", node_method<node_pair_transform<&Document::scale>>, 2, 0),
    JS_FN("shear", node_method<node_pair_transform<&Document::shear>>, 2, 0),
    JS_FN("resetToAuthoredTransform", node_method<node_reset>, 0, 0),
    JS_FN("bounds", node_method<node_bounds>, 0, 0),
    JS_FN("renderElement", node_method<node_render>, 2, 0),
    JS_FS_END
};

JSPropertySpec layer_properties[] = {
    JS_PSG("root", (js_property<&svg_layer_class, svg_root>), JSPROP_ENUMERATE),
    JS_PS_END
};

JSFunctionSpec layer_methods[] = {
    JS_FN("open", (js_method<svg_layer_method<svg_load<true>>, &svg_layer_class>), 1, 0),
    JS_FN("loadSVG", (js_method<svg_layer_method<svg_load<false>>, &svg_layer_class>), 1, 0),
    JS_FN("close", (js_method<svg_close, &svg_layer_class>), 0, 0),
    JS_FN("byId", (js_method<svg_layer_method<svg_lookup<Lookup::Id>>, &svg_layer_class>), 1, 0),
    JS_FN("query", (js_method<svg_layer_method<svg_lookup<Lookup::First>>, &svg_layer_class>), 1, 0),
    JS_FN("queryAll", (js_method<svg_layer_method<svg_lookup<Lookup::All>>, &svg_layer_class>), 1, 0),
    JS_FN("applyStyleSheet", (js_method<svg_layer_method<svg_stylesheet>, &svg_layer_class>), 1, 0),
    JS_FN("hitTest", (js_method<svg_layer_method<svg_pick<Pick::Viewport>>, &svg_layer_class>), 2, 0),
    JS_FN("hitTestPixels", (js_method<svg_layer_method<svg_pick<Pick::Pixels>>, &svg_layer_class>), 2, 0),
    JS_FN("viewportPoint", (js_method<svg_layer_method<svg_pick<Pick::Convert>>, &svg_layer_class>), 2, 0),
    JS_FS_END
};

JSFunctionSpec matrix_helpers[] = {
    JS_FN("rotationMatrix", rotation_matrix, 1, 0),
    JS_FN("multiplyMatrices", multiply_matrices, 2, 0),
    JS_FN("invertMatrix", invert_matrix, 1, 0),
    JS_FS_END
};

} // namespace

JSClass svg_layer_class = {"SVGLayer", JSCLASS_HAS_RESERVED_SLOTS(LayerSlots), &freej_wrapper_ops};

bool register_svg_layer(JSContext *cx, JS::HandleObject global, JS::HandleObject layer_prototype,
                        JS::MutableHandleObject node_prototype, JS::MutableHandleObject text_prototype) {
    node_prototype.set(JS_NewPlainObject(cx));
    if (!node_prototype || !JS_DefineProperties(cx, node_prototype, node_properties) ||
        !JS_DefineFunctions(cx, node_prototype, node_methods))
        return false;
    text_prototype.set(JS_NewObjectWithGivenProto(cx, nullptr, node_prototype));
    if (!text_prototype || !JS_DefineProperties(cx, text_prototype, text_properties))
        return false;

    JS::RootedObject prototype(cx, JS_InitClass(cx, global, &svg_layer_class, layer_prototype,
        "SVGLayer", js_construct<&svg_layer_class, svg_construct<false>>, 2,
        layer_properties, layer_methods, nullptr, matrix_helpers));
    if (!prototype)
        return false;
    JSFunction *explicit_constructor = JS_NewFunction(
        cx, js_construct<&svg_layer_class, svg_construct<true>>, 2, JSFUN_CONSTRUCTOR, "LunaSvgLayer");
    if (!explicit_constructor)
        return false;
    JS::RootedObject constructor(cx, JS_GetFunctionObject(explicit_constructor));
    return JS_DefineFunctions(cx, constructor, matrix_helpers) &&
           JS_DefineProperty(cx, constructor, "prototype", prototype, JSPROP_PERMANENT | JSPROP_READONLY) &&
           JS_DefineProperty(cx, global, "LunaSvgLayer", constructor, 0);
}
