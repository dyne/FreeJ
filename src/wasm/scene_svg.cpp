#include "scene_svg.h"

#include <jsapi.h>
#include <js/Array.h>
#include <js/CallArgs.h>
#include <js/CharacterEncoding.h>
#include <js/String.h>
#include <js/experimental/TypedData.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace freej {
namespace {

using Document = SvgDocument;
using Handle = Document::Handle;
using Number = std::pair<const char *, double>;
constexpr size_t maxAssets = 16;
constexpr size_t maxXmlBytes = 2 * 1024 * 1024;
constexpr int maxSize = 1024;

bool error(JSContext *cx, const char *message) {
    if (!JS_IsExceptionPending(cx))
        JS_ReportErrorASCII(cx, "%s", message);
    return false;
}

bool text(JSContext *cx, JS::HandleValue value, std::string &out, size_t limit = maxXmlBytes) {
    if (!value.isString()) return false;
    JS::RootedString string(cx, value.toString());
    if (JS_GetStringLength(string) > limit) return false;
    auto *linear = JS_EnsureLinearString(cx, string);
    if (!linear) return false;
    const auto length = JS::GetDeflatedUTF8StringLength(linear);
    if (length > limit) return false;
    out.resize(length);
    JS::DeflateStringToUTF8Buffer(linear, {out.data(), out.size()});
    return true;
}

bool xml_text(JSContext *cx, JS::HandleValue value, std::string &out, size_t limit) {
    if (value.isString()) return text(cx, value, out, limit);
    if (!value.isObject()) return false;
    size_t length;
    bool shared;
    uint8_t *bytes;
    if (!JS_GetObjectAsUint8Array(&value.toObject(), &length, &shared, &bytes) ||
        shared || !length || length > limit)
        return false;
    out.assign(reinterpret_cast<const char *>(bytes), length);
    return true;
}

bool number(JS::HandleValue value, float &out) {
    if (!value.isNumber()) return false;
    const double input = value.toNumber();
    if (!std::isfinite(input) || std::abs(input) > std::numeric_limits<float>::max()) return false;
    out = static_cast<float>(input);
    return true;
}

bool string_result(JSContext *cx, JS::MutableHandleValue result, std::string_view str) {
    auto *string = JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(str.data(), str.size()));
    if (!string) return false;
    result.setString(string);
    return true;
}

bool number_result(JSContext *cx, JS::MutableHandleValue result, std::initializer_list<Number> fields) {
    JS::RootedObject object(cx, JS_NewPlainObject(cx));
    if (!object) return false;
    for (const auto &[name, value] : fields) {
        if (!std::isfinite(value)) return error(cx, "SVG result exceeds the coordinate range");
        if (!JS_DefineProperty(cx, object, name, value, JSPROP_ENUMERATE)) return false;
    }
    result.setObject(*object);
    return true;
}

void handle_result(JS::MutableHandleValue result, Handle part) {
    if (part) result.setInt32(static_cast<int32_t>(part.slot));
    else result.setNull();
}

bool handles_result(JSContext *cx, JS::MutableHandleValue result, const std::vector<Handle> &parts) {
    JS::RootedObject array(cx, JS::NewArrayObject(cx, parts.size()));
    JS::RootedValue item(cx);
    if (!array) return false;
    for (uint32_t i = 0; i < parts.size(); ++i) {
        handle_result(&item, parts[i]);
        if (!JS_DefineElement(cx, array, i, item, JSPROP_ENUMERATE)) return false;
    }
    result.setObject(*array);
    return true;
}

bool asset_access(JSContext *cx, Document &document, Document::Target target, const JS::CallArgs &args,
                  std::string_view op) {
    auto result = args.rval();
    result.setNull();
    if (op == "root") {
        handle_result(result, document.root());
    } else if (op == "stats") {
        const auto stats = document.stats();
        return number_result(cx, result, {{"parses", stats.parses}, {"layouts", stats.layouts},
            {"frameRasters", stats.frameRasters}, {"elementRasters", stats.elementRasters}});
    } else if (op == "byId" || op == "query" || op == "queryAll" || op == "applyStyleSheet") {
        std::string key;
        if (args.length() != 4 || !text(cx, args[3], key))
            return error(cx, "expected SVG lookup or stylesheet text");
        if (op == "queryAll") return handles_result(cx, result, document.queryAll(key));
        if (op == "applyStyleSheet") {
            if (!document.applyStyleSheet(key)) return error(cx, "SVG stylesheet was rejected");
            result.setBoolean(true);
        } else {
            if (op == "byId") {
                const auto duplicates = document.duplicateIds();
                if (std::find(duplicates.begin(), duplicates.end(), key) != duplicates.end())
                    return error(cx, "ambiguous SVG id");
            }
            handle_result(result, op == "byId" ? document.byId(key) : document.query(key));
        }
    } else if (op == "viewportPoint" || op == "hitTest" || op == "hitTestPixels") {
        float x, y;
        if (args.length() != 5 || !number(args[3], x) || !number(args[4], y))
            return error(cx, "expected two finite SVG coordinates");
        if (op == "viewportPoint") {
            if (const auto point = document.viewportPoint(x, y, target))
                return number_result(cx, result, {{"x", point->x}, {"y", point->y}});
        } else {
            handle_result(result, op == "hitTest" ? document.hitTest(x, y) : document.hitTestPixels(x, y, target));
        }
    } else {
        return error(cx, "unknown SVG asset operation");
    }
    return true;
}

bool matrix_result(JSContext *cx, JS::MutableHandleValue result, const std::optional<Document::Matrix> &matrix) {
    if (!matrix) return true;
    const auto &[a, b, c, d, e, f] = *matrix;
    return number_result(cx, result, {{"a", a}, {"b", b}, {"c", c}, {"d", d}, {"e", e}, {"f", f}});
}

bool part_read(JSContext *cx, Document &document, Handle part, const JS::CallArgs &args, std::string_view op) {
    auto result = args.rval();
    result.setNull();
    if (op == "parent") handle_result(result, document.parent(part));
    else if (op == "children") return handles_result(cx, result, document.children(part));
    else if (op == "kind") return string_result(cx, result, document.kind(part));
    else if (op == "id") {
        const auto id = document.id(part);
        if (!id.empty()) return string_result(cx, result, id);
    } else if (op == "data") {
        const auto data = document.textData(part);
        if (!data) return error(cx, "expected an SVG text node");
        return string_result(cx, result, *data);
    } else if (op == "localMatrix") return matrix_result(cx, result, document.localMatrix(part));
    else if (op == "authoredMatrix") return matrix_result(cx, result, document.authoredMatrix(part));
    else if (op == "parentMatrix") return matrix_result(cx, result, document.parentMatrix(part));
    else if (op == "globalMatrix") return matrix_result(cx, result, document.globalMatrix(part));
    else if (op == "bounds") {
        std::string name;
        if (args.length() != 4 || !text(cx, args[3], name))
            return error(cx, "expected an SVG bounds space");
        auto space = Document::Space::Element;
        if (name == "parent") space = Document::Space::Parent;
        else if (name == "global") space = Document::Space::Viewport;
        else if (name != "element") return error(cx, "expected SVG bounds space 'element', 'parent' or 'global'");
        if (const auto box = document.bounds(part, space))
            return number_result(cx, result, {{"x", box->x}, {"y", box->y},
                {"width", box->width}, {"height", box->height}});
    } else if (op == "getAttribute" || op == "hasAttribute" || op == "supportsAttribute") {
        std::string name;
        if (args.length() != 4 || !text(cx, args[3], name))
            return error(cx, "expected an SVG attribute name");
        if (op == "getAttribute") {
            if (const auto value = document.getAttribute(part, name)) return string_result(cx, result, *value);
        } else {
            result.setBoolean(op == "hasAttribute" ? document.hasAttribute(part, name) :
                document.supportsAttribute(part, name));
        }
    } else {
        return error(cx, "unknown SVG part inspection");
    }
    return true;
}

bool attribute_map(JSContext *cx, JS::HandleValue input, std::map<std::string, std::string> &attributes) {
    bool array;
    if (!JS::IsArrayObject(cx, input, &array) || !array) return false;
    JS::RootedObject entries(cx, &input.toObject());
    JS::RootedObject pair(cx);
    JS::RootedValue value(cx);
    uint32_t count;
    if (!JS::GetArrayLength(cx, entries, &count)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!JS_GetElement(cx, entries, i, &value) || !JS::IsArrayObject(cx, value, &array) || !array)
            return false;
        pair = &value.toObject();
        std::string name, data;
        if (!JS_GetElement(cx, pair, 0, &value) || !text(cx, value, name) ||
            !JS_GetElement(cx, pair, 1, &value) || !text(cx, value, data))
            return false;
        attributes.emplace(std::move(name), std::move(data));
    }
    return true;
}

bool part_edit(JSContext *cx, Document &document, Handle part, const JS::CallArgs &args, std::string_view op) {
    bool edited = false;
    if (op == "setMatrix" && args.length() == 9) {
        Document::Matrix m;
        edited = number(args[3], m.a) && number(args[4], m.b) && number(args[5], m.c) &&
            number(args[6], m.d) && number(args[7], m.e) && number(args[8], m.f) && document.setMatrix(part, m);
    } else if (op == "rotate" && args.length() == 6) {
        float degrees, x, y;
        edited = number(args[3], degrees) && number(args[4], x) && number(args[5], y) &&
            document.rotate(part, degrees, x, y);
    } else if ((op == "translate" || op == "scale" || op == "shear") && args.length() == 5) {
        float x, y;
        if (number(args[3], x) && number(args[4], y))
            edited = op == "translate" ? document.translate(part, x, y) :
                op == "scale" ? document.scale(part, x, y) : document.shear(part, x, y);
    } else if (op == "resetToAuthoredTransform") {
        edited = document.resetToAuthoredTransform(part);
    } else if (op == "setAttribute" && args.length() == 5) {
        std::string name, value;
        edited = text(cx, args[3], name) && text(cx, args[4], value) && document.setAttribute(part, name, value);
    } else if (op == "setAttributes" && args.length() == 4) {
        std::map<std::string, std::string> attributes;
        edited = attribute_map(cx, args[3], attributes) && document.setAttributes(part, attributes);
    } else if ((op == "setFill" || op == "setStroke" || op == "setData") && args.length() == 4) {
        std::string value;
        if (text(cx, args[3], value))
            edited = op == "setFill" ? document.setFill(part, value) :
                op == "setStroke" ? document.setStroke(part, value) : document.setTextData(part, value);
    } else if ((op == "setStrokeWidth" || op == "setOpacity") && args.length() == 4) {
        float value;
        if (number(args[3], value))
            edited = op == "setStrokeWidth" ? document.setStrokeWidth(part, value) : document.setOpacity(part, value);
    } else if (op == "setVisible" && args.length() == 4) {
        edited = args[3].isBoolean() && document.setVisible(part, args[3].toBoolean());
    }
    if (!edited) return error(cx, "SVG edit was rejected");
    args.rval().setBoolean(true);
    return true;
}

bool element_snapshot(JSContext *cx, Document &document, Handle part, const JS::CallArgs &args) {
    if (args.length() != 6 || !args[3].isInt32() || !args[4].isInt32())
        return error(cx, "expected SVG snapshot dimensions");
    const auto width = args[3].toInt32(), height = args[4].toInt32();
    if (width < 1 || height < 1 || width > maxSize || height > maxSize)
        return error(cx, "SVG snapshot dimensions must be between 1 and 1024");
    std::string fit;
    if (!text(cx, args[5], fit) || (fit != "contain" && fit != "stretch"))
        return error(cx, "expected SVG fit 'contain' or 'stretch'");
    const auto frame = document.renderElement(part, {width, height,
        fit == "contain" ? Document::Fit::Contain : Document::Fit::Stretch});
    if (!frame) return error(cx, "could not render SVG element");
    JS::RootedObject pixels(cx, JS_NewUint8Array(cx, frame->pixels.size()));
    if (!pixels) return false;
    {
        size_t length;
        bool shared;
        uint8_t *bytes;
        JS_GetObjectAsUint8Array(pixels, &length, &shared, &bytes);
        std::memcpy(bytes, frame->pixels.data(), length);
    }
    const auto result = args.rval();
    JS::RootedValue alpha(cx);
    if (!string_result(cx, &alpha, "straight") ||
        !number_result(cx, result, {{"width", width}, {"height", height}, {"stride", frame->stride}})) return false;
    JS::RootedObject object(cx, &result.toObject());
    return JS_DefineProperty(cx, object, "pixels", pixels, JSPROP_ENUMERATE) &&
        JS_DefineProperty(cx, object, "alpha", alpha, JSPROP_ENUMERATE);
}

} // namespace

SvgDocument *SceneSvgAssets::document(JS::HandleValue asset) {
    if (!asset.isInt32()) return nullptr;
    const auto index = static_cast<size_t>(asset.toInt32());
    return index < assets_.size() ? assets_[index].get() : nullptr;
}

bool SceneSvgAssets::create(JSContext *cx, unsigned argc, JS::Value *vp) {
    const auto args = JS::CallArgsFromVp(argc, vp);
    if (assets_.size() >= maxAssets) return error(cx, "too many SVG assets in a scene");
    std::string xml;
    if (argc != 1 || !xml_text(cx, args[0], xml, maxXmlBytes - xmlBytes_) ||
        xml.empty() || xml.find('\0') != std::string::npos)
        return error(cx, "expected SVG XML text or Uint8Array within the scene's 2 MiB SVG limit");
    auto asset = std::make_unique<Document>();
    if (!asset->load(xml)) return error(cx, "could not parse SVG asset");
    xmlBytes_ += xml.size();
    args.rval().setInt32(static_cast<int32_t>(assets_.size()));
    assets_.push_back(std::move(asset));
    return true;
}

bool SceneSvgAssets::access(JSContext *cx, unsigned argc, JS::Value *vp) {
    const auto args = JS::CallArgsFromVp(argc, vp);
    if (argc < 3) return error(cx, "invalid SVG operation");
    auto *asset = document(args[0]);
    std::string op;
    if (!asset || !text(cx, args[2], op, 40)) return error(cx, "invalid scene SVG asset");
    if (args[1].isNull()) return asset_access(cx, *asset, target_, args, op);
    if (!args[1].isInt32()) return error(cx, "invalid SVG part");
    const auto part = Handle{asset->root().generation, static_cast<size_t>(args[1].toInt32())};
    if (!asset->contains(part)) return error(cx, "invalid SVG part");
    if (op == "renderElement") return element_snapshot(cx, *asset, part, args);
    if (op.starts_with("set") || op == "resetToAuthoredTransform" || op == "rotate" ||
        op == "scale" || op == "shear" || op == "translate")
        return part_edit(cx, *asset, part, args, op);
    return part_read(cx, *asset, part, args, op);
}

std::shared_ptr<const SvgDocument::Frame> SceneSvgAssets::render(JS::HandleValue asset) {
    const auto *selected = document(asset);
    return selected ? selected->render(target_) : nullptr;
}

} // namespace freej
