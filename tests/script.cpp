#include <context.h>
#include <jsparser.h>
#include <image_layer.h>
#include <soft_screen.h>
#ifdef WITH_TEXTLAYER
#include <text_layer.h>
#endif
#include "frame_step.h"
#include "frame_storage.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

namespace freej_engine {
struct WorkerAccess {
    static void drain(JSyncThread &worker) { worker.deferred_calls->do_jobs(); }
};
}

namespace {

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

// Keep each scenario in one registered FreeJ global, so later assertions inspect
// the objects created by the shipped script rather than a new console realm.
void evaluate(Context &context, const std::string &script, const char *name = "script contract") {
    JSContext *cx = context.js->global_context;
    JS_SetContextThread(cx);
    JS_BeginRequest(cx);
    jsval result = JSVAL_VOID;
    const bool success = JS_EvaluateScript(cx, context.js->global_object, script.data(),
                                           script.size(), name, 1, &result);
    JS_EndRequest(cx);
    JS_ClearContextThread(cx);
    require(success, name);
}

class FixtureDirectory {
public:
    FixtureDirectory() : original(std::filesystem::current_path()) {
        char name[] = "script-fixture.XXXXXX";
        require(mkdtemp(name) != nullptr, "create script fixture directory");
        path = original / name;
        std::filesystem::current_path(path);
    }
    ~FixtureDirectory() {
        std::filesystem::current_path(original);
        std::filesystem::remove_all(path);
    }
private:
    std::filesystem::path original, path;
};

ViewPort *attach_screen(Context &context) {
    Factory<ViewPort>::set_default_classtype("Screen", "soft");
    auto *screen = Factory<ViewPort>::get_instance("Screen");
    require(screen && screen->init(5, 4, 32), "initialize software screen");
    require(context.add_screen(screen), "register software screen");
    return screen; // Context owns the screen.
}

class ScriptGreenFilter : public Filter {
public:
    ScriptGreenFilter() { set_name("Script green"); }
    int type() override { return FREIOR; }
    const char *description() override { return "script fixture green inversion"; }
protected:
    void init_parameters(Linklist<Parameter> &) override {}
    void update(FilterInstance *, double, uint32_t *input, uint32_t *output) override {
        for (int i = 0; i < bytesize / 4; ++i) output[i] = input[i] ^ green_bitmask;
    }
};

uint32_t pixel(unsigned r, unsigned g, unsigned b) {
    return alpha_bitmask | (red_bitmask / 255) * r |
        (green_bitmask / 255) * g | (blue_bitmask / 255) * b;
}

void scene() {
    FixtureDirectory directory;
    // Two opaque pixels, top-left TGA origin, physical BGRA bytes.
    const unsigned char image[] = {0,0,2,0,0,0,0,0,0,0,0,0,2,0,1,0,32,0x28,
                                    0x10,0x20,0x30,0xff, 0x40,0x50,0x60,0xff};
    std::ofstream("scene.tga", std::ios::binary).write(
        reinterpret_cast<const char *>(image), sizeof image);
    Context context;
    require(context.js != nullptr, "initialize scene interpreter");
    auto *screen = attach_screen(context);
    auto *filter = new ScriptGreenFilter;
    context.filters.append(filter);
    evaluate(context, R"JS(
        function check(value, message) { if (!value) throw Error(message); }
        var image = new ImageLayer();
        image.open("scene.tga");
        check(image.w === 2 && image.h === 1, "decoded JS dimensions");
        image.set_position(1, 2);
        check(list_filters().indexOf("Script green") >= 0, "registered effect name");
        var effect = new Filter("Script green");
        check(effect.description === "script fixture green inversion", "effect identity");
        image.add_filter(effect);
        check(add_layer(image), "register JS image layer");
    )JS");
    auto *image_layer = dynamic_cast<ImageLayer *>(screen->layers.begin());
    require(image_layer && screen->layers.len() == 1, "one registered image layer");
    // Position changes use the same deferred queue normally drained by the worker.
    freej_engine::WorkerAccess::drain(*image_layer);
    evaluate(context, "check(image.x === 1 && image.y === 2, 'numeric JS position');");
    require(image_layer->filters.len() == 1 &&
            image_layer->filters.begin()->proto == filter, "JS attached the named effect");
    void *decoded = image_layer->feed();
    require(decoded != nullptr, "decode script fixture pixels");
    image_layer->buffer = image_layer->do_filters(decoded);
    require(image_layer->buffer != nullptr, "publish filtered script fixture");
    std::array<uint32_t, 20> expected{};
    expected[11] = pixel(0x30, 0xdf, 0x10);
    expected[12] = pixel(0x60, 0xaf, 0x40);
    int presentations = 0;
    freej_engine::step_frame(context, {{}, [&](ViewPort &view) {
        const auto *actual = static_cast<const uint32_t *>(view.get_surface());
        require(std::equal(expected.begin(), expected.end(), actual),
                "scripted image/effect frame pixels differ");
        ++presentations;
    }, [] { return timeval{1, 0}; }});
    require(presentations == 1, "exactly one scripted frame presentation");
    std::puts("PASS scene: dimensions=2x1 position=1,2 effect=Script green pixels=20 presentations=1");
}

#ifdef WITH_TEXTLAYER
void settle_text(ViewPort &screen) {
    for (Layer *layer = screen.layers.begin(); layer; layer = static_cast<Layer *>(layer->next)) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!freej_engine::FrameAccess::layer(*layer)) {
            require(std::chrono::steady_clock::now() < deadline, "text worker published no frame");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        layer->stop();
        freej_engine::WorkerAccess::drain(*layer);
    }
}

void drain_positions(ViewPort &screen) {
    for (Layer *layer = screen.layers.begin(); layer; layer = static_cast<Layer *>(layer->next)) {
        require(!layer->is_running(), "position fixture requires stopped workers");
        freej_engine::WorkerAccess::drain(*layer);
    }
}
#endif

void entrypoints() {
    FixtureDirectory directory;
    Context context;
    require(context.js != nullptr, "initialize entrypoint interpreter");
    auto *screen = attach_screen(context);
    require(context.parse_js_cmd("0;") == 1 && context.parse_js_cmd("false;") == 1,
            "console returns evaluation success, not expression value");
    require(context.parse_js_cmd("var console_token = 17;") == 1, "console declaration");
    require(context.parse_js_cmd("if (typeof console_token !== 'undefined') throw Error('legacy console realms changed');") == 1,
            "characterize separate console globals");
    require(context.parse_js_cmd("var = ;") == 0, "console syntax error must fail");
    require(context.parse_js_cmd("throw Error('deliberate console failure');") == 0,
            "console thrown error must fail");
    require(context.parse_js_cmd("if (2 + 3 !== 5) throw Error('recovery failed');") == 1,
            "valid console operation after errors");
    std::ofstream("first.js") << "var show_token = 23;\n";
    std::ofstream("second.js") << "if (typeof show_token !== 'undefined') throw Error('show globals leaked');\n";
    require(context.js->open("first.js") == 1 && context.js->open("second.js") == 1,
            "separate file globals and success return values");
    require(context.js->open("missing-file.js") == 0, "missing native file must fail");
    require(context.parse_js_cmd("1 + 1;") == 1, "console recovery after missing file");
    require(context.parse_js_cmd(
        "var layer = new GeometryLayer(8,6); layer.set_position(2.9,-1.9);"
        "if (!add_layer(layer)) throw Error('coercion layer registration');") == 1,
        "numeric argument conversion");
    Layer *numeric = screen->layers.begin();
    freej_engine::WorkerAccess::drain(*numeric);
    require(numeric->geo.x == 3 && numeric->geo.y == -2, "legacy JSAPI rounds fractional positions");
    require(context.parse_js_cmd(
        "var layer = new GeometryLayer(8,6); layer.set_position('9',true);"
        "if (!add_layer(layer)) throw Error('legacy argument layer registration');") == 1,
        "characterize legacy unsupported argument handling");
    Layer *unsupported = screen->layers.begin();
    freej_engine::WorkerAccess::drain(*unsupported);
    require(unsupported->geo.x == 0 && unsupported->geo.y == 0,
            "legacy string and boolean positions report diagnostics and use zero");
    std::puts("PASS entrypoints: console_returns=success console_globals=separate file_globals=separate error_recovery=valid fractional=3,-2 unsupported=0,0");
}

void callbacks() {
    Context context;
    require(context.js != nullptr, "initialize callback interpreter");
    auto *screen = Factory<ViewPort>::new_instance("Screen", "sdl");
    require(screen && screen->init(5, 4, 32) && context.add_screen(screen),
            "register dummy SDL callback screen");
    context.poll_events = true;
    require(context.parse_js_cmd(R"JS(
        var layer = new GeometryLayer(8,6);
        if (!add_layer(layer)) throw Error("callback layer registration");
        var trace = [];
        var first = new TriggerController();
        var second = new TriggerController();
        first.frame = function() { trace.push("first"); return true; };
        second.frame = function() { trace.push("second"); layer.name = trace.join(","); return true; };
        if (!register_controller(first)) throw Error("trigger registration");
    )JS") == 1, "load callback fixture through console entry point");
    Layer *layer = screen->layers.begin();
    require(layer != nullptr, "native callback target exists");
    context.cafudda(0);
    require(std::string(layer->name) == "first,second", "first native dispatch order and effect");
    context.cafudda(0);
    require(std::string(layer->name) == "first,second,first,second",
            "second native dispatch order and effect");
    std::puts("PASS callbacks: native_polls=2 order=first,second,first,second native_layer_effect=observed");
}

int scroller(const char *filename) {
#ifndef WITH_TEXTLAYER
    std::puts("SKIP scroller: TextLayer is not compiled");
    return 77;
#else
    std::ifstream input(filename);
    require(bool(input), "open shipped scroller");
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    FixtureDirectory directory;
    Context context;
    require(context.js != nullptr, "initialize scroller interpreter");
    auto *screen = attach_screen(context);
    TextLayer font_probe;
    if (!font_probe.init(1, 1, 32) || !font_probe.set_font("sans")) {
        std::puts("SKIP scroller: no usable sans font");
        return 77;
    }
    std::ofstream("test.txt") << "alpha beta";
    evaluate(context, source, filename);
    settle_text(*screen);
    evaluate(context, R"JS(
        function check(value, message) { if (!value) throw Error(message); }
        check(words.length === 2 && idx === 1 && scroll.length === 1, "finite words loaded");
        check(scroll[0].w > 0 && scroll[0].h > 0, "text dimensions");
        check(scroll[0].x === W && scroll[0].y === 400, "initial text position");
        trigger.frame.call(trigger);
    )JS", "scroller first movement");
    drain_positions(*screen);
    evaluate(context, R"JS(
        check(scroll[0].x === W - 2 && scroll[0].y === 400, "scroller moved numeric position");
        scroll[0].set_position(-scroll[0].w - 1, 400);
    )JS", "scroller first word position");
    drain_positions(*screen);
    evaluate(context, R"JS(
        trigger.frame.call(trigger);
        check(idx === 2 && scroll.length === 1, "removed first word and admitted final word");
    )JS", "scroller first word");
    settle_text(*screen);
    evaluate(context, R"JS(
        check(scroll[0].w > 0 && scroll[0].h > 0, "final word rendered");
        scroll[0].set_position(-scroll[0].w - 1, 400);
    )JS", "scroller final word position");
    drain_positions(*screen);
    evaluate(context, R"JS(
        trigger.frame.call(trigger);
        check(idx === words.length && scroll.length === 0, "finite scroller drained");
        trigger.frame.call(trigger);
        check(scroll.length === 0, "completed scroller stays idle");
    )JS", "scroller final word");
    require(screen->layers.len() == 0, "scroller removed native text layers");
    std::ofstream("test.txt", std::ios::trunc);
    evaluate(context, source, filename);
    evaluate(context, "check(words.length === 0 && idx === 0 && scroll.length === 0, 'empty input'); trigger.frame.call(trigger);",
             "scroller empty input");
    require(screen->layers.len() == 0, "empty input creates no text layers");
    std::puts("PASS scroller: words=2 movement=2 removal=2 final_queue=0 empty_input=idle");
    return EXIT_SUCCESS;
#endif
}

}

int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "entrypoints") {
            entrypoints();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "callbacks") {
            callbacks();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "scene") {
            scene();
            return EXIT_SUCCESS;
        }
        if (argc == 3 && std::string(argv[1]) == "scroller")
            return scroller(argv[2]);
        require(argc == 1, "unknown script test arguments");
        Context context;
        require(context.js != nullptr, "initialize JavaScript interpreter");
        const char script[] = "if ([1, 2, 3].join('-') !== '1-2-3') throw Error('join failed');";
        return context.js->parse(script) ? EXIT_SUCCESS : EXIT_FAILURE;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL script contract: %s\n", error.what());
        return EXIT_FAILURE;
    }
}
