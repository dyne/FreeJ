// WASI scene reactor. The host supplies source text, time, and pointer input.
#include "rgba_pixels.h"
#include "scene_svg.h"
#include "svg_pixels.h"
#include "vector_painter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <frei0r/bundle.h>
#include <jsapi.h>
#include <js/Array.h>
#include <js/CallArgs.h>
#include <js/CharacterEncoding.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/Conversions.h>
#include <js/Exception.h>
#include <js/GlobalObject.h>
#include <js/Initialization.h>
#include <js/Realm.h>
#include <js/SourceText.h>

namespace {

constexpr uint32_t max_nodes = 16;
constexpr uint32_t max_source_bytes = 2 * 1024 * 1024;
const JSClass global_class = {"FreeJScene", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps};

bool list(JSContext *cx, JS::HandleValue value, JS::MutableHandleObject object, uint32_t &size) {
  bool array;
  if (!value.isObject() || !JS::IsArrayObject(cx, value, &array) || !array) return false;
  object.set(&value.toObject());
  return JS::GetArrayLength(cx, object, &size);
}

std::string string(JSContext *cx, JS::HandleValue value) {
  if (!value.isString()) return {};
  JS::RootedString arg(cx, value.toString());
  auto utf8 = JS_EncodeStringToUTF8(cx, arg);
  return utf8 ? std::string(utf8.get()) : std::string{};
}

bool unit(JS::HandleValue value, double &out) {
  if (!value.isNumber()) return false;
  out = value.toNumber();
  return out >= 0 && out <= 1;
}

uint32_t swap_red_blue(uint32_t pixel) {
  return (pixel & 0xff00ff00) | ((pixel & 0xff0000) >> 16) | ((pixel & 0xff) << 16);
}

struct Effect {
  const f0r_plugin_descriptor_t *plugin = nullptr;
  f0r_instance_t instance = nullptr;
  void reset() {
    if (instance) plugin->destruct(instance);
    instance = nullptr;
    plugin = nullptr;
  }
};

struct Scene {
  const uint32_t width, height, size;
  JSContext *cx;
  JS::PersistentRootedObject global;
  freej::SceneSvgAssets svg;
  std::array<std::vector<uint32_t>, max_nodes> surfaces;
  std::array<std::vector<uint32_t>, 3> filter_inputs;
  std::array<Effect, max_nodes> instances;
  std::vector<const f0r_plugin_descriptor_t *> initialized;
  std::vector<uint8_t> rgba;
  std::string source, error;
  uint32_t nodes = 0, effects = 0;
  bool active = false, failed = false;
  double time = 0;

  Scene(JSContext *context, uint32_t w, uint32_t h)
      : width(w), height(h), size(w * h), cx(context), global(context),
        svg({int(w), int(h), freej::SvgDocument::Fit::Contain}), rgba(size * 4) {}

  ~Scene() {
    for (auto &effect : instances) effect.reset();
    for (const auto *plugin : initialized) plugin->deinit();
    global.reset();
    JS_DestroyContext(cx);
  }

  bool fail(const char *text) {
    failed = true;
    if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "%s", text);
    return false;
  }

  void read_error() {
    JS::RootedValue exception(cx);
    if (!JS_GetPendingException(cx, &exception)) return;
    JS_ClearPendingException(cx);
    JS::RootedString message(cx, JS::ToString(cx, exception));
    if (message) {
      auto utf8 = JS_EncodeStringToUTF8(cx, message);
      if (utf8) error = utf8.get();
    }
    JS_ClearPendingException(cx);
  }

  std::vector<uint32_t> *surface(JS::HandleValue handle) {
    if (!handle.isInt32()) return nullptr;
    auto id = handle.toInt32();
    return id > 0 && uint32_t(id) <= nodes ? &surfaces[id - 1] : nullptr;
  }

  std::vector<uint32_t> *output() {
    if (nodes == max_nodes) return nullptr;
    auto &pixels = surfaces[nodes++];
    pixels.resize(size);
    return &pixels;
  }

  Effect *effect(const f0r_plugin_descriptor_t *plugin) {
    if (effects == instances.size()) return nullptr;
    auto &slot = instances[effects++];
    if (slot.plugin == plugin) return &slot;
    slot.reset();
    if (std::find(initialized.begin(), initialized.end(), plugin) == initialized.end()) {
      if (!plugin->init()) return nullptr;
      initialized.push_back(plugin);
    }
    slot.instance = plugin->construct(width, height);
    if (!slot.instance) return nullptr;
    slot.plugin = plugin;
    return &slot;
  }
};

std::unique_ptr<Scene> scene;
std::string startup_error;

bool svg_create(JSContext *cx, unsigned argc, JS::Value *vp) {
  return scene->svg.create(cx, argc, vp);
}

bool svg_access(JSContext *cx, unsigned argc, JS::Value *vp) {
  return scene->svg.access(cx, argc, vp);
}

bool svg_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 1) return scene->fail("SVG rendering needs a frame and an asset");
  auto *out = scene->output();
  if (!out) return scene->fail("too many layers and effects in a frame");
  const auto image = scene->svg.render(args[0]);
  if (!image) return scene->fail("could not render SVG asset");
  for (uint32_t y = 0; y < scene->height; ++y) {
    const auto *row = image->pixels.data() + y * image->stride;
    for (uint32_t x = 0; x < scene->width; ++x)
      (*out)[y * scene->width + x] = freej_pixels::unpack_rgba(row + x * 4);
  }
  args.rval().setInt32(scene->nodes);
  return true;
}

bool commands(JSContext *cx, JS::HandleValue input, VectorPainter &painter) {
  JS::RootedObject rows(cx);
  uint32_t length;
  if (!list(cx, input, &rows, length) || length > 65536) return false;
  JS::RootedValue row(cx), value(cx);
  JS::RootedObject array(cx);
  for (uint32_t i = 0; i < length; ++i) {
    uint32_t count;
    if (!JS_GetElement(cx, rows, i, &row) || !list(cx, row, &array, count) ||
        count < 1 || count > 7 || !JS_GetElement(cx, array, 0, &value))
      return false;
    const auto name = string(cx, value);
    const auto ops = vector_ops();
    const auto spec = std::find_if(ops.begin(), ops.end(), [&](const auto &op) { return op.name == name; });
    if (spec == ops.end()) return false;
    VectorCommand command{spec->op};
    command.count = count - 1;
    for (uint32_t arg = 0; arg < command.count; ++arg) {
      if (!JS_GetElement(cx, array, arg + 1, &value)) return false;
      if (value.isNumber()) {
        command.args[arg] = value.toNumber();
        if (!std::isfinite(command.args[arg])) return false;
      } else if (command.op == VectorOp::line_dash && arg == 0) {
        JS::RootedObject pattern(cx);
        uint32_t spans;
        if (!list(cx, value, &pattern, spans) || spans > 32) return false;
        for (uint32_t span = 0; span < spans; ++span) {
          if (!JS_GetElement(cx, pattern, span, &value) || !value.isNumber() ||
              !std::isfinite(value.toNumber()))
            return false;
          command.dashes.push_back(value.toNumber());
        }
      } else {
        const auto style = vector_style_value(spec->op, string(cx, value));
        if (!style) return false;
        command.args[arg] = *style;
      }
    }
    if (!painter.apply(command)) return false;
  }
  return painter.complete();
}

bool vector_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 1) return scene->fail("VectorLayer is only available while drawing a frame");
  auto *out = scene->output();
  if (!out) return scene->fail("too many layers and effects in a frame");
  std::fill(out->begin(), out->end(), 0);
  std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface(
      cairo_image_surface_create_for_data(reinterpret_cast<uint8_t *>(out->data()), CAIRO_FORMAT_ARGB32,
                                          scene->width, scene->height, scene->width * 4),
      cairo_surface_destroy);
  VectorPainter painter(surface.get());
  if (!commands(cx, args[0], painter)) return scene->fail("invalid VectorLayer drawing command");
  cairo_surface_flush(surface.get());
  vector_pixels_straight(out->data(), out->size());
  args.rval().setInt32(scene->nodes);
  return true;
}

bool parameters(JSContext *cx, Effect &effect, JS::HandleValue input, int parameter_count) {
  JS::RootedObject entries(cx);
  uint32_t count;
  if (!list(cx, input, &entries, count) || count > uint32_t(parameter_count)) return false;
  for (uint32_t i = 0; i < count; ++i) {
    JS::RootedValue row(cx), value(cx);
    JS::RootedObject pair(cx);
    uint32_t count;
    if (!JS_GetElement(cx, entries, i, &row) || !list(cx, row, &pair, count) || count != 2 ||
        !JS_GetElement(cx, pair, 0, &value))
      return false;
    const auto key = string(cx, value);
    if (key.size() < 2 || key.size() > 5 || key[0] != 'p' || key[1] == '0') return false;
    int index = 0;
    for (unsigned j = 1; j < key.size(); ++j) {
      if (key[j] < '0' || key[j] > '9') return false;
      index = index * 10 + (key[j] - '0');
    }
    if (index > parameter_count || !JS_GetElement(cx, pair, 1, &value)) return false;
    --index;
    f0r_param_info_t info{};
    effect.plugin->get_param_info(&info, index);
    switch (info.type) {
      case F0R_PARAM_BOOL:
      case F0R_PARAM_DOUBLE: {
        double value_number;
        if (info.type == F0R_PARAM_BOOL && value.isBoolean()) value_number = value.toBoolean();
        else if (!unit(value, value_number)) return false;
        effect.plugin->set_param_value(effect.instance, &value_number, index);
        break;
      }
      case F0R_PARAM_COLOR:
      case F0R_PARAM_POSITION: {
        JS::RootedObject parts(cx);
        uint32_t length;
        const bool color = info.type == F0R_PARAM_COLOR;
        if (!list(cx, value, &parts, length) || length != (color ? 3u : 2u)) return false;
        double components[3]{};
        for (unsigned j = 0; j < length; ++j)
          if (!JS_GetElement(cx, parts, j, &value) || !unit(value, components[j])) return false;
        if (color) {
          f0r_param_color_t col{float(components[0]), float(components[1]), float(components[2])};
          effect.plugin->set_param_value(effect.instance, &col, index);
        } else {
          f0r_param_position_t pos{components[0], components[1]};
          effect.plugin->set_param_value(effect.instance, &pos, index);
        }
        break;
      }
      case F0R_PARAM_STRING: {
        if (!value.isString()) return false;
        auto text = string(cx, value);
        if (text.size() > 4096) return false;
        f0r_param_string s = text.data();
        effect.plugin->set_param_value(effect.instance, &s, index);
        break;
      }
      default: return false;
    }
  }
  return true;
}

bool effect_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 3) return scene->fail("effect needs a plugin, input layers, and controls");
  const auto id = string(cx, args[0]);
  const auto *plugin = f0r_bundle_plugin_by_id(id.c_str());
  if (!plugin) return scene->fail("unknown frei0r effect");
  f0r_plugin_info_t info{};
  plugin->get_plugin_info(&info);
  const uint32_t arity = info.plugin_type == F0R_PLUGIN_TYPE_SOURCE ? 0 :
      info.plugin_type == F0R_PLUGIN_TYPE_FILTER ? 1 :
      info.plugin_type == F0R_PLUGIN_TYPE_MIXER2 ? 2 : 3;
  JS::RootedObject layer_ids(cx);
  uint32_t count;
  if (!list(cx, args[1], &layer_ids, count) || count != arity)
    return scene->fail("frei0r effect received the wrong number of input layers");
  const bool rgba = info.color_model == F0R_COLOR_MODEL_RGBA8888;
  const uint32_t *inputs[3]{};
  for (uint32_t i = 0; i < count; ++i) {
    JS::RootedValue handle(cx);
    if (!JS_GetElement(cx, layer_ids, i, &handle)) return false;
    const auto *input = scene->surface(handle);
    if (!input) return scene->fail("unknown input layer");
    if (rgba) {
      auto &temp = scene->filter_inputs[i];
      temp.resize(scene->size);
      std::transform(input->begin(), input->end(), temp.begin(), swap_red_blue);
      inputs[i] = temp.data();
    } else {
      inputs[i] = input->data();
    }
  }
  auto *effect = scene->effect(plugin);
  if (!effect || !parameters(cx, *effect, args[2], info.num_params))
    return scene->fail("frei0r effect could not start or rejected its controls");
  auto *out = scene->output();
  if (!out) return scene->fail("too many layers and effects in a frame");
  if (arity <= 1 && plugin->update)
    plugin->update(effect->instance, scene->time, inputs[0], out->data());
  else if (plugin->update2)
    plugin->update2(effect->instance, scene->time, inputs[0], inputs[1], inputs[2], out->data());
  else
    return scene->fail("frei0r effect has no render function");
  if (rgba) std::transform(out->begin(), out->end(), out->begin(), swap_red_blue);
  args.rval().setInt32(scene->nodes);
  return true;
}

bool over_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 3) return scene->fail("over needs two input layers and opacity");
  const auto *background = scene->surface(args[0]);
  const auto *foreground = scene->surface(args[1]);
  double opacity;
  if (!background || !foreground || !unit(args[2], opacity))
    return scene->fail("invalid layer or opacity");
  auto *out = scene->output();
  if (!out) return scene->fail("too many layers and effects in a frame");
  std::copy(background->begin(), background->end(), out->begin());
  for (uint32_t i = 0; i < scene->size; ++i) {
    const auto fg = (*foreground)[i];
    const uint32_t alpha = std::lround((fg >> 24) * opacity);
    freej_pixels::straight_over((*out)[i], (fg & 0xffffff) | (alpha << 24));
  }
  args.rval().setInt32(scene->nodes);
  return true;
}

void json_string(std::string &out, const char *text) {
  out += '"';
  for (const auto *p = reinterpret_cast<const unsigned char *>(text ? text : ""); *p; ++p) {
    if (*p == '"' || *p == '\\') out += '\\';
    if (*p < 32) {
      constexpr char hex[] = "0123456789abcdef";
      out += "\\u00";
      out += hex[*p >> 4];
      out += hex[*p & 15];
    } else {
      out += char(*p);
    }
  }
  out += '"';
}

} // namespace

extern "C" int freej_init(uint32_t width, uint32_t height) {
  if (scene || width < 8 || height < 8 || width > 1024 || height > 1024 ||
      width % 8 || height % 8) {
    startup_error = "canvas dimensions must be multiples of 8 between 8 and 1024";
    return 0;
  }
  startup_error = "could not initialize SpiderMonkey";
  static const bool js_initialized = JS_Init();
  if (!js_initialized) return 0;
  auto *cx = JS_NewContext(32 * 1024 * 1024);
  if (!cx) return 0;
  scene = std::make_unique<Scene>(cx, width, height);
  scene->error = startup_error;
  JS::RealmOptions options;
  if (!JS::InitSelfHostedCode(cx)) return 0;
  scene->global = JS_NewGlobalObject(cx, &global_class, nullptr, JS::FireOnNewGlobalHook, options);
  if (!scene->global) return 0;
  JSAutoRealm realm(cx, scene->global);
  return JS::InitRealmStandardClasses(cx) &&
         JS_DefineFunction(cx, scene->global, "__freejVector", vector_node, 1, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejEffect", effect_node, 3, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejOver", over_node, 3, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejSvgCreate", svg_create, 1, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejSvgAccess", svg_access, 3, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejSvgNode", svg_node, 1, 0);
}

extern "C" void freej_close() {
  scene.reset();
}

extern "C" char *freej_source(uint32_t size) {
  if (!scene || !size || size > max_source_bytes) return nullptr;
  scene->source.resize(size);
  return scene->source.data();
}

extern "C" int freej_load() {
  if (!scene || !scene->global) return 0;
  auto *cx = scene->cx;
  JSAutoRealm realm(cx, scene->global);
  JS::CompileOptions options(cx);
  options.setFileAndLine("freej-scene.js", 1);
  JS::SourceText<mozilla::Utf8Unit> source;
  JS::RootedValue result(cx);
  scene->error = "could not load scene";
  if (!source.init(cx, scene->source.data(), scene->source.size(), JS::SourceOwnership::Borrowed) ||
      !JS::Evaluate(cx, options, source, &result)) {
    scene->read_error();
    return 0;
  }
  scene->source.clear();
  return 1;
}

static const uint8_t *render_frame(double time, bool with_input) {
  if (!scene || !scene->global) return nullptr;
  auto *cx = scene->cx;
  JSAutoRealm realm(cx, scene->global);
  JS::RootedValue render(cx), result(cx);
  JS::RootedValueArray<4> args(cx);
  args[0].setDouble(time);
  args[1].setInt32(scene->width);
  args[2].setInt32(scene->height);
  args[3].setUndefined();
  if (with_input) {
    auto *input = JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(scene->source.data(), scene->source.size()));
    scene->source.clear();
    if (!input) {
      scene->error = "could not read frame input";
      scene->read_error();
      return nullptr;
    }
    args[3].setString(input);
  }
  scene->error = "scene must return a layer";
  scene->nodes = scene->effects = 0;
  scene->time = time;
  scene->active = true;
  scene->failed = false;
  const bool ok = JS_GetProperty(cx, scene->global, "__freejRender", &render) &&
                  JS::Call(cx, JS::UndefinedHandleValue, render, args, &result);
  scene->active = false;
  for (uint32_t i = scene->effects; i < scene->instances.size(); ++i)
    scene->instances[i].reset();
  if (!ok || scene->failed) {
    scene->read_error();
    return nullptr;
  }
  const auto *rendered = scene->surface(result);
  if (!rendered) return nullptr;
  for (uint32_t i = 0; i < scene->size; ++i)
    freej_pixels::pack_rgba(scene->rgba.data() + i * 4, (*rendered)[i]);
  return scene->rgba.data();
}

extern "C" const uint8_t *freej_frame(double time) {
  return render_frame(time, false);
}

// The host writes UTF-8 input to the freej_source buffer before drawing.
extern "C" const uint8_t *freej_frame_input(double time) {
  return render_frame(time, true);
}

extern "C" const char *freej_error() {
  return scene ? scene->error.c_str() : startup_error.c_str();
}

extern "C" const char *freej_inventory() {
  static const std::string result = [] {
    constexpr const char *types[] = {"filter", "generator", "mixer2", "mixer3"};
    constexpr const char *parameters[] = {"boolean", "number", "color", "position", "string"};
    std::string out = "[";
    for (size_t i = 0; i < f0r_bundle_plugin_count(); ++i) {
      if (i) out += ',';
      const auto *plugin = f0r_bundle_plugin_by_index(i);
      f0r_plugin_info_t info{};
      plugin->get_plugin_info(&info);
      out += "{\"id\":";
      json_string(out, plugin->id);
      out += ",\"name\":";
      json_string(out, info.name);
      out += ",\"kind\":";
      json_string(out, types[info.plugin_type]);
      out += ",\"description\":";
      json_string(out, info.explanation);
      out += ",\"parameters\":[";
      for (int j = 0; j < info.num_params; ++j) {
        if (j) out += ',';
        f0r_param_info_t parameter{};
        plugin->get_param_info(&parameter, j);
        out += "{\"id\":\"p" + std::to_string(j + 1) + "\",\"name\":";
        json_string(out, parameter.name);
        out += ",\"type\":";
        json_string(out, parameters[parameter.type]);
        out += ",\"description\":";
        json_string(out, parameter.explanation);
        out += '}';
      }
      out += "]}";
    }
    out += ']';
    return out;
  }();
  return result.c_str();
}
