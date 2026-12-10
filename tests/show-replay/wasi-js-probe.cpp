#include <cstdio>
#include <cstring>
#include <memory>
#include <frei0r/bundle.h>
#include <jsapi.h>
#include <js/CallArgs.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/GlobalObject.h>
#include <js/Initialization.h>
#include <js/Realm.h>
#include <js/SourceText.h>

namespace {
const JSClass global_class = {"FreeJProof", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps};

bool count(JSContext *, unsigned argc, JS::Value *vp) {
  JS::CallArgsFromVp(argc, vp).rval().setInt32(f0r_bundle_plugin_count());
  return true;
}

bool invert(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto *effect = f0r_bundle_plugin_by_id("invert0r");
  if (!effect || !effect->init()) {
    JS_ReportErrorASCII(cx, "could not initialize invert0r");
    return false;
  }
  const auto instance = effect->construct(8, 8);
  if (!instance) {
    effect->deinit();
    JS_ReportErrorASCII(cx, "could not construct invert0r");
    return false;
  }
  alignas(16) std::uint32_t input[64], output[64]{};
  for (auto &pixel : input) pixel = 0xff102040;
  effect->update(instance, 0, input, output);
  effect->destruct(instance);
  effect->deinit();
  JS::CallArgsFromVp(argc, vp).rval().setDouble(output[0]);
  return true;
}
}

int main() {
  for (const char *id : {"cairogradient", "colgate", "ndvi", "rgbparade", "scale0tilt", "vectorscope"}) {
    if (!f0r_bundle_plugin_by_id(id)) {
      std::fprintf(stderr, "missing CPU-only plugin %s\n", id);
      return 1;
    }
  }
  for (const char *id : {"facebl0r", "facedetect", "shadert0y"}) {
    if (f0r_bundle_plugin_by_id(id)) {
      std::fprintf(stderr, "unexpected OpenCV or GL plugin %s\n", id);
      return 1;
    }
  }
  if (!JS_Init()) return 1;
  struct Shutdown { ~Shutdown() { JS_ShutDown(); } } shutdown;
  std::unique_ptr<JSContext, decltype(&JS_DestroyContext)> cx(JS_NewContext(32 * 1024 * 1024), JS_DestroyContext);
  if (!cx || !JS::InitSelfHostedCode(cx.get())) return 1;
  JS::RealmOptions options;
  JS::RootedObject global(cx.get(), JS_NewGlobalObject(cx.get(), &global_class, nullptr, JS::FireOnNewGlobalHook, options));
  if (!global) return 1;
  JSAutoRealm realm(cx.get(), global);
  if (!JS::InitRealmStandardClasses(cx.get()) ||
      !JS_DefineFunction(cx.get(), global, "pluginCount", count, 0, 0) ||
      !JS_DefineFunction(cx.get(), global, "invert", invert, 0, 0)) return 1;
  static const char source[] = "pluginCount() === 172 && invert() === 0xffefdfbf";
  JS::SourceText<mozilla::Utf8Unit> script;
  if (!script.init(cx.get(), source, std::strlen(source), JS::SourceOwnership::Borrowed)) return 1;
  JS::CompileOptions compile(cx.get());
  compile.setFileAndLine("frei0r-proof.js", 1);
  JS::RootedValue result(cx.get());
  if (!JS::Evaluate(cx.get(), compile, script, &result) || !result.isBoolean() || !result.toBoolean()) {
    std::fputs("SpiderMonkey/frei0r script failed\n", stderr);
    return 1;
  }
  std::printf("SpiderMonkey evaluated invert0r with %zu linked frei0r descriptors\n", f0r_bundle_plugin_count());
}
