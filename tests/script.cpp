#include <context.h>
#include <controller.h>
#include <jsparser.h>
#include <image_layer.h>
#include <osc_ctrl.h>
#include <jsparser_data.h>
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
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>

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

void ownership_order(bool create_a_first) {
    std::unique_ptr<Context> a, b;
    (create_a_first ? a : b) = std::make_unique<Context>();
    (create_a_first ? b : a) = std::make_unique<Context>();
    require(a->fps.fps == 25 && b->fps.fps == 25, "initial rates are independent");

    require(a->parse_js_cmd("if (set_fps(30) !== undefined) throw Error('set_fps return');"),
            "set rate through owner A console");
    require(a->fps.fps == 30 && b->fps.fps == 25, "owner A changed only its own rate");
    evaluate(*b, "set_fps(47.6);", "fractional rate through owner B global");
    require(a->fps.fps == 30 && b->fps.fps == 48, "owner B rounded only its own rate");

    evaluate(*a, R"JS(
        function rejects(fn) {
            try { fn(); } catch (e) { return; }
            throw Error("expected a native argument error");
        }
        rejects(function () { set_fps(); });
        rejects(function () { set_fps(undefined); });
        rejects(function () { set_fps("60"); });
        rejects(function () { set_fps(true); });
        rejects(function () { set_fps({}); });
        rejects(function () { set_fps(NaN); });
        rejects(function () { set_fps(Infinity); });
        rejects(function () { set_fps(2147483647.6); });
        rejects(function () { set_fps(-1); });
        rejects(function () { set_fps(0); });
    )JS", "owner A catches invalid rates");
    require(a->fps.fps == 30 && b->fps.fps == 48, "invalid rates changed neither owner");
    evaluate(*a, "set_fps(32.4);", "owner A retries in the same realm");
    require(a->fps.fps == 32 && b->fps.fps == 48, "valid retry changed only owner A");

    evaluate(*a, R"JS(
        rejects(function () { strstr(); });
        rejects(function () { strstr("valid", 1); });
        rejects(function () { strstr("\uD800", ""); });
        rejects(function () { include(false); });
        if (strstr("", "") !== 1 || strstr("", "a") !== 0 ||
            strstr("\u0141", "A") !== 0 ||
            strstr("prefix \u6771\uD83D\uDE80 suffix", "\u6771\uD83D\uDE80") !== 1)
            throw Error("UTF-8 substring or empty string contract");
        include("ownership-\u0141\u6771\uD83D\uDE80.js");
        if (owner_marker !== "loaded") throw Error("UTF-8 filename round trip");
    )JS", "owner A converts strings after errors");
    evaluate(*b, "if (typeof owner_marker !== 'undefined') throw Error('include leaked');",
             "included script stayed in owner A");

    a.reset();
    require(b->parse_js_cmd("set_fps(55); if (strstr('ok', '') !== 1) throw Error('string retry');"),
            "owner B console still works after owner A teardown");
    require(b->fps.fps == 55, "surviving owner changed its own rate");
}

void ownership() {
    FixtureDirectory directory;
    std::ofstream(u8"ownership-\u0141\u6771\U0001F680.js") << "var owner_marker = 'loaded';\n";
    ownership_order(true);
    ownership_order(false);
    std::puts("PASS ownership: two creation and teardown orders, rate isolation, argument recovery, UTF-8 round trip");
}

constexpr char ownership_scene[] = R"JS(
    function check(ok, message) { if (!ok) throw Error(message); }
    function rejects(fn) {
        try { fn(); } catch (e) { return; }
        throw Error("expected a native argument error");
    }
    rejects(function () { get_width(); });
    var screen = new Screen("sdl");
    screen.init(8, 6);
    check(add_screen(screen), "register owned screen");
    check(get_width() === 8 && get_height() === 6, "read only the owned screen");
    var layer = new GeometryLayer(8, 6);
    rejects(function () { add_layer(null); });
    rejects(function () { add_layer(screen); });
    rejects(function () { register_controller(screen); });
    rejects(function () { rem_controller(layer); });
    rejects(function () { layer.add_filter(screen); });
    rejects(function () { layer.name = 4; });
    rejects(function () { layer.rotate({}); });
    layer.name = ownerLabel + "\u0141";
    check(layer.name === ownerLabel + "\u0141", "round trip layer name");
    check(add_layer(layer), "register owned layer");
    check(list_filters().indexOf(ownFilter) >= 0 &&
          list_filters().indexOf(peerFilter) < 0, "enumerate only owned filters");
    layer.add_filter(new Filter(ownFilter));
    var trace = "";
    var first = new TriggerController();
    var second = new TriggerController();
    first.frame = function () {
        trace += "a";
        if (trace.length === 1 && failFirst)
            set_fps("wrong");
    };
    second.frame = function () {
        trace += "b";
        layer.name = ownerLabel + trace;
        set_fps(ownerRate);
    };
    check(register_controller(first), "register shared trigger for this engine");
)JS";

void dispatch_ownership_order(bool destroy_first) {
    auto effect_a = std::make_unique<ScriptGreenFilter>();
    auto effect_b = std::make_unique<ScriptGreenFilter>();
    const auto destroy = [&](Context *engine) {
        for (auto *effect : {effect_a.get(), effect_b.get()})
            if (effect->list == &engine->filters)
                effect->rem();
        delete engine;
    };
    std::unique_ptr<Context, decltype(destroy)> a(new Context, destroy), b(new Context, destroy);
    a->poll_events = b->poll_events = true;
    auto *initial_a = a->script_screen("sdl");
    auto *initial_b = b->script_screen("sdl");
    require(initial_a && initial_b && initial_a != initial_b, "native screens belong to separate owners");
    effect_a->set_name("Effect in A");
    effect_b->set_name("Effect in B");
    a->filters.append(effect_a.get());
    b->filters.append(effect_b.get());

    // The failed console runtime registered a listener before evaluation failed.
    // It must be removed while its context is still valid.
    require(!a->parse_js_cmd(R"JS(
        var abandoned = new TriggerController();
        abandoned.frame = function () { quit(); };
        register_controller(abandoned);
        throw Error("discard this listener");
    )JS"), "failed console registration must fail");
    evaluate(*a, "var ownerLabel='A', ownFilter='Effect in A', peerFilter='Effect in B', "
             "ownerRate=72, failFirst=true;", "prepare owner A");
    evaluate(*b, "var ownerLabel='B', ownFilter='Effect in B', peerFilter='Effect in A', "
             "ownerRate=76, failFirst=false;", "prepare owner B");
    evaluate(*a, ownership_scene, "construct A screen, layer, filter and triggers");
    evaluate(*b, ownership_scene, "construct B screen, layer, filter and triggers");

    auto *screen_a = a->screens.begin();
    auto *screen_b = b->screens.begin();
    require(screen_a == initial_a && screen_b == initial_b, "explicit JS screen reuses its native viewport");
    auto *layer_a = screen_a->layers.begin();
    auto *layer_b = screen_b->layers.begin();
    require(layer_a && layer_b && layer_a != layer_b, "layers registered on their own screens");
    {
        JSContext *cx = a->js->global_context;
        JsRequestScope request(cx);
        jsval wrapper = JSVAL_VOID;
        require(request && JS_GetProperty(cx, a->js->global_object, "layer", &wrapper) &&
                !JSVAL_IS_PRIMITIVE(wrapper), "locate the registered GeometryLayer wrapper");
        JSObject *object = JSVAL_TO_OBJECT(wrapper);
        JSObject *prototype = JS_GetPrototype(cx, object);
        require(prototype && JS_SetPrototype(cx, object, nullptr), "detach wrapper prototype");
        const auto *native = js_get_native(cx, wrapper, &layer_class);
        require(JS_SetPrototype(cx, object, prototype), "restore wrapper prototype");
        require(native == layer_a, "GeometryLayer family is determined by its registered class");
    }
    require(layer_a->filters.begin()->proto == effect_a.get() && layer_b->filters.begin()->proto == effect_b.get(),
            "filter instances use their own engine registry");
    require(a->controllers.len() == 1 && b->controllers.len() == 1 &&
            a->controllers.begin() != b->controllers.begin() &&
            a->controllers.begin()->listeners.len() == 2 && b->controllers.begin()->listeners.len() == 2,
            "shared trigger has exactly two live listeners per engine");

    a->cafudda(0);
    require(!a->quit && a->fps.fps == 72 && b->fps.fps == 25 &&
            std::string(layer_a->name) == "Aab" && std::string(layer_b->name) == u8"B\u0141",
            "owner A dispatch recovers from native error without calling B or the retired listener");
    b->cafudda(0);
    require(b->fps.fps == 76 && std::string(layer_b->name) == "Bab", "owner B dispatches its own listeners");

    evaluate(*a, "srand(17); var firstRandom = rand();", "seed owner A");
    evaluate(*b, "srand(29); rand();", "seed owner B independently");
    evaluate(*a, "var secondRandom = rand(); srand(17); "
             "check(firstRandom === rand() && secondRandom === rand(), 'peer random seed');",
             "owner A keeps its own random sequence");

    a->js->stop();
    const char interrupted[] = "for (var i = 0; i < 1000; ++i) {} ;";
    require(b->parse_js_cmd(interrupted), "interruption did not reach peer parser");
    require(!a->parse_js_cmd(interrupted), "interruption reached the requested parser");
    require(a->parse_js_cmd(interrupted), "interrupted parser accepts later evaluation");

    const auto &survivor = destroy_first ? b : a;
    auto *surviving_layer = destroy_first ? layer_b : layer_a;
    (destroy_first ? a : b).reset();
    survivor->cafudda(0);
    require(std::string(surviving_layer->name) == (destroy_first ? "Babab" : "Aabab"),
            "registered callbacks still run after peer destruction");
}

void dispatch_ownership() {
    dispatch_ownership_order(true);
    dispatch_ownership_order(false);
    std::puts("PASS dispatch ownership: isolated screens, layers, filters, triggers, errors and interruption");
}

void osc_ownership() {
    auto a = std::make_unique<Context>();
    auto b = std::make_unique<Context>();
    const char *setup = R"JS(
        var screen = new Screen("sdl");
        screen.init(8, 6);
        if (!add_screen(screen)) throw Error("register loopback viewport");
        var osc = new OscController(port);
        var count = 0;
        osc["\u0141receive"] = function (message) {
            if (message !== "\u6771\uD83D\uDE80") throw Error("OSC UTF-8 payload");
            set_fps(base + ++count);
        };
        osc.add_method("/owner", "s", "\u0141receive");
        if (!register_controller(osc)) throw Error("bind OSC to the owner");
        osc.start();
    )JS";
    const auto start = [&](Context &engine, int base) {
        std::unique_ptr<std::remove_pointer_t<lo_server>, decltype(&lo_server_free)>
            available(lo_server_new(nullptr, nullptr), lo_server_free);
        require(available != nullptr, "select an available OSC loopback port");
        const int port = lo_server_get_port(available.get());
        require(port > 0, "OSC assigned an actual UDP port");
        available.reset();
        evaluate(engine, "var base = " + std::to_string(base) +
                 ", port = '" + std::to_string(port) + "';" + setup, "start owner OSC receiver");
    };
    start(*a, 54);
    start(*b, 64);
    const auto send = [](Context &engine) {
        auto *osc = dynamic_cast<OscController *>(engine.controllers.begin());
        require(osc && osc->env == &engine, "registered OSC receiver belongs to the engine");
        const auto port = std::to_string(lo_server_thread_get_port(osc->srv));
        std::unique_ptr<std::remove_pointer_t<lo_address>, decltype(&lo_address_free)>
            address(lo_address_new("127.0.0.1", port.c_str()), lo_address_free);
        require(address && lo_send(address.get(), "/owner", "s", u8"\u6771\U0001F680") > 0,
                "send UTF-8 OSC loopback payload");
    };
    const auto wait_for_rate = [](Context &engine, double rate) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (engine.fps.fps != rate && std::chrono::steady_clock::now() < deadline) {
            engine.cafudda(0);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        require(engine.fps.fps == rate, "OSC callback changed the receiving owner's rate");
    };
    send(*a);
    send(*b);
    wait_for_rate(*b, 65);
    require(a->fps.fps == 25, "polling B did not drain A's queued OSC delivery");
    wait_for_rate(*a, 55);
    a.reset();
    send(*b);
    wait_for_rate(*b, 66);
    b.reset();
    std::puts("PASS OSC ownership: UTF-8 loopback, per-owner polling and surviving receiver");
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
        if (argc == 2 && std::string(argv[1]) == "ownership") {
            ownership();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "dispatch-ownership") {
            dispatch_ownership();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "osc-ownership") {
            osc_ownership();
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
