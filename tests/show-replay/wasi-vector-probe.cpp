// Exercise the shared FreeJ vector evaluator and real frei0r filters in WASI.
#include "vector_painter.h"
#include "liquid-emblem-source.h"

#include <algorithm>
#include <cstdio>
#include <string>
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

constexpr uint32_t width = 160, height = 120, pixel_count = width * height;
const JSClass global_class = {"VectorReplay", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps};

bool fail(JSContext *cx, const char *reason) {
  if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "%s", reason);
  return false;
}

bool array_length(JSContext *cx, JS::HandleValue value, uint32_t &length) {
  bool array = false;
  if (!value.isObject() || !JS::IsArrayObject(cx, value, &array) || !array) return false;
  JS::RootedObject object(cx, &value.toObject());
  return JS::GetArrayLength(cx, object, &length);
}

std::string value_string(JSContext *cx, JS::HandleValue value) {
  if (!value.isString()) return {};
  JS::RootedString string(cx, value.toString());
  auto utf8 = JS_EncodeStringToUTF8(cx, string);
  return utf8 ? std::string(utf8.get()) : std::string{};
}

bool paint(JSContext *cx, JS::HandleValue list, VectorPainter &painter) {
  uint32_t length;
  if (!array_length(cx, list, length) || length > 65536) return false;
  JS::RootedObject commands(cx, &list.toObject());
  for (uint32_t i = 0; i < length; ++i) {
    JS::RootedValue row(cx);
    uint32_t count;
    if (!JS_GetElement(cx, commands, i, &row) || !array_length(cx, row, count) ||
        count < 1 || count > 7)
      return false;
    JS::RootedObject array(cx, &row.toObject());
    JS::RootedValue value(cx);
    if (!JS_GetElement(cx, array, 0, &value)) return false;
    const auto name = value_string(cx, value);
    const auto ops = vector_ops();
    const auto spec = std::find_if(ops.begin(), ops.end(), [&](const auto &op) { return op.name == name; });
    if (spec == ops.end()) return false;
    VectorCommand command{spec->op};
    command.count = count - 1;
    for (uint32_t arg = 0; arg < command.count; ++arg) {
      if (!JS_GetElement(cx, array, arg + 1, &value)) return false;
      if (value.isNumber()) command.args[arg] = value.toNumber();
      else {
        const auto style = vector_style_value(spec->op, value_string(cx, value));
        if (!style) return false;
        command.args[arg] = *style;
      }
    }
    if (!painter.apply(command)) return false;
  }
  return painter.complete();
}

bool filter(JSContext *cx, JS::HandleValue list, uint32_t *pixels, double time) {
  uint32_t length;
  if (!array_length(cx, list, length) || length > 4) return false;
  JS::RootedObject filters(cx, &list.toObject());
  alignas(16) std::array<uint32_t, pixel_count> output{};
  for (uint32_t i = 0; i < length; ++i) {
    JS::RootedValue name(cx);
    if (!JS_GetElement(cx, filters, i, &name)) return false;
    const auto *effect = f0r_bundle_plugin_by_id(value_string(cx, name).c_str());
    if (!effect || !effect->update || !effect->init()) return false;
    auto instance = effect->construct(width, height);
    if (instance) {
      effect->update(instance, time, pixels, output.data());
      effect->destruct(instance);
      std::copy(output.begin(), output.end(), pixels);
    }
    effect->deinit();
    if (!instance) return false;
  }
  return true;
}

bool render(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (argc != 3 || !args[2].isNumber()) return fail(cx, "expected commands, filters and animation time");
  alignas(16) std::array<uint32_t, pixel_count> pixels{};
  std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface(
      cairo_image_surface_create_for_data(reinterpret_cast<unsigned char *>(pixels.data()),
                                         CAIRO_FORMAT_ARGB32, width, height, width * 4),
      cairo_surface_destroy);
  VectorPainter painter(surface.get());
  if (!paint(cx, args[0], painter)) return fail(cx, "invalid vector command stream");
  cairo_surface_flush(surface.get());
  vector_pixels_straight(pixels.data(), pixels.size());
  if (!filter(cx, args[1], pixels.data(), args[2].toNumber())) return fail(cx, "invalid raster filter");
  JS::RootedObject result(cx, JS::NewArrayObject(cx, pixels.size()));
  if (!result) return false;
  for (uint32_t i = 0; i < pixels.size(); ++i) {
    JS::RootedValue value(cx, JS::NumberValue(pixels[i]));
    if (!JS_SetElement(cx, result, i, value)) return false;
  }
  args.rval().setObject(*result);
  return true;
}

} // namespace

int main() {
  if (!JS_Init()) return 1;
  struct Shutdown { ~Shutdown() { JS_ShutDown(); } } shutdown;
  std::unique_ptr<JSContext, decltype(&JS_DestroyContext)> cx(
      JS_NewContext(32 * 1024 * 1024), JS_DestroyContext);
  if (!cx || !JS::InitSelfHostedCode(cx.get())) return 1;
  JS::RealmOptions options;
  JS::RootedObject global(cx.get(), JS_NewGlobalObject(cx.get(), &global_class, nullptr,
                                                       JS::FireOnNewGlobalHook, options));
  if (!global) return 1;
  JSAutoRealm realm(cx.get(), global);
  if (!JS::InitRealmStandardClasses(cx.get()) ||
      !JS_DefineFunction(cx.get(), global, "renderVector", render, 3, 0))
    return 1;
  JS::SourceText<mozilla::Utf8Unit> source;
  if (!source.init(cx.get(), emblem_source, sizeof(emblem_source) - 1, JS::SourceOwnership::Borrowed))
    return 1;
  JS::CompileOptions compile(cx.get());
  compile.setFileAndLine("liquid-emblem-live.js", 1);
  JS::RootedValue result(cx.get());
  if (!JS::Evaluate(cx.get(), compile, source, &result)) {
    JS::RootedValue exception(cx.get());
    if (JS_GetPendingException(cx.get(), &exception)) {
      JS_ClearPendingException(cx.get());
      JS::RootedString message(cx.get(), JS::ToString(cx.get(), exception));
      if (message) {
        auto utf8 = JS_EncodeStringToUTF8(cx.get(), message);
        if (utf8) std::fprintf(stderr, "%s\n", utf8.get());
      }
    }
    return 1;
  }
  std::puts("WASI liquid emblem: morph, loop and altering the filter chain passed");
}
