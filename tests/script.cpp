#include <context.h>
#ifdef WITH_AUDIO
#include <audio_collector.h>
#endif
#ifdef WITH_CAIRO
#include <cairo_layer.h>
#endif
#include <controller.h>
#include <generator_layer.h>
#include <geo_layer.h>
#include <jsparser.h>
#include <image_layer.h>
#include <osc_ctrl.h>
#include <jsparser_data.h>
#include <soft_screen.h>
#include <video_encoder.h>
#include <video_layer.h>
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
#include <future>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/GCAPI.h>
#include <js/SourceText.h>
#include <js/Realm.h>
#include <mozilla/ScopeExit.h>
#include <type_traits>

int osc_command_handler(const char *, const char *, lo_arg **, int, lo_message, void *);
void pdf_js_show();
void blender_js_show(const char*,const char*);

namespace freej_engine {
struct WorkerAccess {
    static void drain(JSyncThread &worker) { worker.deferred_calls->do_jobs(); }
};
}

namespace {

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

// Exercise the stable global that native consumers can access directly.
void evaluate(Context &context, const std::string &script, const char *name = "script contract") {
    context.js->with_owner([&] {
        JSContext *cx = context.js->global_context;
        JsRealmScope realm(*context.js->global_runtime);
        JS::CompileOptions options(cx);
        options.setFileAndLine(name, 1);
        JS::SourceText<mozilla::Utf8Unit> text;
        JS::RootedValue result(cx);
        bool ok = text.init(cx, script.data(), script.size(), JS::SourceOwnership::Borrowed) &&
                  JS::Evaluate(cx, options, text, &result);
        if (!ok) js_report_exception(cx);
        require(ok, name);
    });
}

void check_detached_layer_prototype(Context &context, Layer *layer) {
    context.js->with_owner([&] {
        JSContext *cx = context.js->global_context;
        JsRealmScope realm(*context.js->global_runtime);
        JS::RootedValue wrapper(cx);
        require(JS_GetProperty(cx, context.js->global_object, "layer", &wrapper) &&
                wrapper.isObject(), "locate the registered GeometryLayer wrapper");
        JS::RootedObject object(cx, &wrapper.toObject()), prototype(cx);
        require(JS_GetPrototype(cx, object, &prototype) && prototype && JS_SetPrototype(cx, object, nullptr), "detach wrapper prototype");
        JS::PrepareForFullGC(cx);
        JS::NonIncrementalGC(cx, JS::GCOptions::Shrink, JS::GCReason::API);
        const auto *native = js_get_native(cx, wrapper, &layer_class);
        require(JS_SetPrototype(cx, object, prototype), "restore wrapper prototype");
        require(native == layer, "GeometryLayer family is determined by its registered class");
    });
}

#ifdef WITH_AUDIO
void beat_events(const char *movie) {
    Context context;
    evaluate(context,R"JS(
      function check(ok,why) { if (!ok) throw Error(why); }
      function rejects(fn) { try { fn(); } catch (_) { return true; } return false; }
      var jack = new AudioJack("absent", 512, 44100), source = new BeatSource(jack);
      var initial = source.getBeatState(), log = [], consistent = true;
      check(initial.bpm === null && initial.phase === null && initial.score === null &&
            initial.onsetStrength === null && initial.eventCount === 0, "initial availability");
      for (let fn of [() => source.onBeat(9), () => source.onTempoChange(null),
                      () => source.setTempo(0), () => source.fixTempo(Infinity),
                      () => source.setTempo(NaN), () => source.setTempo(-2),
                      () => source.fixTempo("120"), () => source.releaseTempo(1),
                      () => new BeatSource({}), () => new BeatSource("abc", -1)])
          check(rejects(fn), "bad argument accepted");
      function save(s) {
        consistent = consistent && Object.isFrozen(s) && source.getBeatState() === s;
        log.push(s);
      }
      source.onOnset(save); source.onBeat(save); source.onTempoChange(save);
      var removed = source.onBeat(() => { consistent = false; });
      check(source.unsubscribe(removed) && !source.unsubscribe(removed), "unsubscribe");
      source.fixTempo(240);
    )JS");
    std::shared_ptr<AudioCollector> audio;
    context.js->with_owner([&] {
        auto *cx = context.js->global_context;
        JsRealmScope realm(*context.js->global_runtime);
        JS::RootedValue wrapper(cx);
        require(JS_GetProperty(cx,context.js->global_object,"jack",&wrapper), "locate AudioJack");
        auto *raw=static_cast<AudioCollector *>(js_get_native(cx,wrapper,&js_audio_jack_class));
        audio=context.js->audio_collector(cx,raw);
    });
    require(bool(audio),"parser owns AudioJack");
    constexpr unsigned rate=44100;
    std::vector<float> pcm(16*rate+rate/4);
    const float click[]={1.f,-0.75f,0.5f,-0.25f};
    for (unsigned first=137; first+4<pcm.size(); first+=rate/2)
        std::copy_n(click,4,pcm.begin()+first);
    audio->SubmitSamples(pcm.data(),pcm.size());
    evaluate(context,R"JS(
      check(log.length === 0, "analysis invoked JS");
      var at = source.getBeatState();
      check(at.clock === "capture" && at.status === "tracking" && at.time === 16.25 &&
            at.sampleRate === 44100 && at.frame === 44100*16.25, "input sample cursor " + JSON.stringify(at));
      check(at.phase > 0.35 && at.phase < 0.66 &&
            Math.abs(at.phase-(at.time-at.lastBeat)/at.interval) < 1e-12,
            "phase at a known quarter-second offset");
      source.dispatch();
      check(consistent && log.length === at.eventCount && log.length > 40, "all events dispatched");
      var attacks = log.filter(x=>x.type === "onset"), beats = log.filter(x=>x.type === "beat");
      var tempos = log.filter(x=>x.type === "tempo");
      check(attacks.length >= 30 && attacks[0].bpm === null && attacks[0].onsetStrength > 1e-5,
            "independent attacks before acquisition");
      check(beats.length > 20 && tempos.length >= 1 && tempos.length < beats.length / 2,
            "tempo tolerance and beat callbacks");
      for (let i=0;i<log.length;i++) {
        let s=log[i];
        check(s.eventCount === i+1 && s.generation === at.generation && s.droppedEvents === 0 &&
              s.droppedInputFrames === 0 && s.time === s.frame/44100 &&
              (!i || s.frame >= log[i-1].frame), "per-event sequence, time and loss");
      }
      for (let i=0;i<beats.length;i++) {
        let b=beats[i];
        check(b.beatCount === i+1 && b.phase === 0 && b.lastBeat === b.time &&
              b.bpm > 114 && b.bpm < 126 && b.nextBeat === b.lastBeat+b.interval &&
              Number.isFinite(b.score), "event-local beat state");
      }
      var count = log.length;
      source.getBeatState(); source.dispatch(); source.dispatch();
      check(log.length === count, "duplicate delivery");
      source.setTempo(60); source.releaseTempo();
    )JS");
    std::vector<float> quiet(4*rate);
    audio->SubmitSamples(quiet.data(),quiet.size());
    evaluate(context,R"JS(
      source.dispatch();
      var silence = source.getBeatState();
      check(silence.phase === null && silence.bpm === null && silence.nextBeat === null &&
            silence.status === "warming" && silence.onsetStrength === 0 &&
            log.length === count, "silence and released tempo");
    )JS");
    // Leave the owner idle beyond its 128 event-hop history. The cursor
    // accounts for every missing notification exactly once on the next drain.
    for (unsigned i=0;i<8;++i) audio->SubmitSamples(pcm.data(),pcm.size());
    evaluate(context,R"JS(
      var firstMissing = source.getBeatState().eventCount-count;
      source.dispatch();
      var afterLoss = source.getBeatState();
      check(afterLoss.droppedEvents > 0 && afterLoss.droppedInputFrames === 0 &&
            log.length-count+afterLoss.droppedEvents === firstMissing, "bounded event loss");
      source.dispatch();
      check(afterLoss.droppedEvents === source.getBeatState().droppedEvents, "loss counted twice");
    )JS");
    context.js->with_owner([&] {
        auto *cx=context.js->global_context;
        JsRealmScope realm(*context.js->global_runtime);
        JS::RootedString path(cx,JS_NewStringCopyZ(cx,movie));
        require(path && JS_DefineProperty(cx,context.js->global_object,"movie",path,0),"file fixture");
    });
    evaluate(context,R"JS(
      var file = new BeatSource(movie,1), hint = new BeatSource(movie,1,120),
          lock = new BeatSource(movie,1,240,true), same = new BeatSource(movie,1,120,true);
      var fs=file.getBeatState();
      check(fs.clock === "file" && fs.frame === 0 && fs.phase === null && fs.time === 0 &&
            fs.indexKey.length === 64 && Number.isFinite(fs.mediaOrigin), "prepared file");
      check(new Set([fs.indexKey,hint.getBeatState().indexKey,lock.getBeatState().indexKey]).size === 3 &&
            same.getBeatState().indexKey === lock.getBeatState().indexKey, "tempo-qualified index identity");
      check(rejects(()=>file.setTempo(120)) && rejects(()=>new BeatSource(movie,0)) &&
            rejects(()=>new BeatSource(movie,1,Infinity)), "file selection and constraints");
    )JS");
}
#endif

void collect_script_objects(ControllerListener &listener) {
    JSContext *cx = listener.context();
    JSAutoRealm realm(cx, listener.object());
    const auto before = JS_GetGCParameter(cx, JSGC_NUMBER);
    JS::PrepareForFullGC(cx);
    JS::NonIncrementalGC(cx, JS::GCOptions::Shrink, JS::GCReason::API);
    require(JS_GetGCParameter(cx, JSGC_NUMBER) > before,
            "forced collection ran in the owning show");
}

struct ScriptStopGate {
    std::promise<void> entered;
    std::promise<void> release;
    std::future<void> released = release.get_future();
    Context *peer = nullptr;
    bool resumed = false;
    bool nested_peer_ran = false;
};

std::atomic<ScriptStopGate *> script_stop_gate{nullptr};

JS(wait_for_native_stop) {
    auto *gate = script_stop_gate.load();
    if (!gate) return false;
    gate->entered.set_value();
    gate->resumed =
        gate->released.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
    if (gate->resumed) {
        gate->nested_peer_ran = gate->peer->parse_js_cmd(
            "for (var turn = 0; turn < 1000; ++turn) {} set_fps(++token);") == 1;
    }
    rval.setUndefined();
    return gate->resumed && gate->nested_peer_ran;
}

void define_stop_gate(ControllerListener &listener) {
    JSContext *cx = listener.context();
    JSAutoRealm realm(cx, listener.object());
    JS::RootedObject global(cx, JS::CurrentGlobalOrNull(cx));
    require(JS_DefineFunction(cx, global, "waitForNativeStop",
                                         js_method<wait_for_native_stop>, 0, 0), "install console entry gate");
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

#ifdef WITH_AUDIO
struct BeatLifecycle {
    std::thread::id owner;
    std::map<ShowId,std::vector<int>> calls;
    std::weak_ptr<AudioCollector> interrupted;
};
thread_local BeatLifecycle *beat_lifecycle = nullptr;

JS(observe_beat_lifetime) {
    if (!beat_lifecycle || beat_lifecycle->owner != std::this_thread::get_id() ||
        argc != 1 || !argv[0].isInt32()) JS_ERROR("unexpected callback thread or argument");
    const int marker = argv[0].toInt32();
    beat_lifecycle->calls[js_get_parser(cx)->show_id(cx)].push_back(marker);
    if (marker == 3) {
        auto audio = beat_lifecycle->interrupted.lock();
        if (!audio || !audio->SetBeatTracking(false)) JS_ERROR("cannot invalidate capture");
    }
    return true;
}

void check_beat_lifecycle() {
    FixtureDirectory directory;
    Context context;
    BeatLifecycle test;
    context.js->with_owner([&] {
        test.owner = std::this_thread::get_id();
        beat_lifecycle = &test;
    });
    const auto release = mozilla::MakeScopeExit([&] {
        context.js->with_owner([] { beat_lifecycle = nullptr; });
    });
    const char *setup = R"JS(
        var jack = new AudioJack("absent", 512, 44100);
        var source = new BeatSource(jack);
    )JS";
    auto load = [&](const char *name, const char *body) {
        std::ofstream(name) << setup << body;
        const auto id = context.js->open_show(name);
        require(id != 0, "load independent beat realm");
        std::shared_ptr<AudioCollector> audio;
        context.js->with_owner([&] {
            auto *cx = context.js->global_context;
            for (auto *show = context.js->runtimes.begin(); show;
                 show = static_cast<JsExecutionContext *>(show->next)) {
                JsRealmScope realm(*show);
                if (context.js->show_id(cx) != id) continue;
                JS::RootedObject global(cx, show->global());
                require(JS_DefineFunction(cx, global, "mark", js_method<observe_beat_lifetime>, 1, 0),
                        "install realm observation");
                JS::RootedValue wrapper(cx);
                require(JS_GetProperty(cx,global,"jack",&wrapper), "locate show collector");
                auto *raw = static_cast<AudioCollector *>(js_get_native(cx,wrapper,&js_audio_jack_class));
                audio = context.js->audio_collector(cx,raw);
            }
        });
        require(bool(audio), "show owns live collector");
        return std::pair(id,audio);
    };
    auto [first, retiring] = load("retire.js", R"JS(
        source.onBeat(() => { mark(1); unload_show(show_id()); run(0); source.dispatch(); });
        source.onBeat(() => mark(99));
    )JS");
    auto [second, survivor] = load("survive.js", "source.onBeat(() => { mark(2); source.dispatch(); });");
    auto [third, device] = load("disconnect.js", R"JS(
        let once = source.onBeat(() => { source.unsubscribe(once); mark(3); });
        source.onBeat(() => mark(4));
    )JS");
    test.interrupted = device;
    require(context.parse_js_cmd("var c = new BeatSource(new AudioJack('absent',512,44100));"
                                 "var kept = c.onBeat(() => {});") == 1, "register console beat listener");
    require(context.parse_js_cmd("var bad = c.onBeat(() => {}); throw Error('beat rollback');") == 0,
            "exercise failed console registration");
    require(context.parse_js_cmd("if (c.unsubscribe(bad) || !c.unsubscribe(kept)) throw Error('rollback');") == 1,
            "failed console command rolls back only its new callback");
    constexpr unsigned rate = 44100;
    std::vector<float> pcm(8*rate);
    for (std::size_t i = 137; i < pcm.size(); i += rate/2) pcm[i] = 1.f;
    for (auto audio : {retiring,survivor,device}) audio->SubmitSamples(pcm.data(),pcm.size());
    const auto count = survivor->ReadBeatObservations().beatCount;
    require(count >= 8, "queue multiple retained beats per realm");
    const auto oldGeneration = device->GetBeatState().generation;
    std::weak_ptr<AudioCollector> retired = retiring;
    retiring.reset();
    context.js->with_owner([&] {
        auto *cx = context.js->global_context;
        JS::PrepareForFullGC(cx);
        JS::NonIncrementalGC(cx, JS::GCOptions::Shrink, JS::GCReason::API);
    });
    context.cafudda(0);
    context.cafudda(0);
    require(test.calls[first] == std::vector<int>{1} && retired.expired(),
            "self-unload cancels later listener and releases collector");
    require(test.calls[second] == std::vector<int>(count,2), "peer survives GC and nested run once per beat");
    require(test.calls[third] == std::vector<int>{3} && device->GetBeatState().generation > oldGeneration,
            "capture invalidation fences active fanout and queued events");
    require(device->SetBeatTracking(true), "reconnect");
    device->SubmitSamples(pcm.data(),pcm.size());
    context.cafudda(0);
    require(test.calls[third].size() == 1+count &&
            std::count(test.calls[third].begin(), test.calls[third].end(), 4) == int(count),
            "new generation reaches remaining listener");
    auto [fourth, replacement] = load("retire.js", "source.onBeat(() => mark(5));");
    replacement->SubmitSamples(pcm.data(),pcm.size());
    context.cafudda(0);
    require(first != fourth && test.calls[fourth] == std::vector<int>(count,5) && test.calls[first].size() == 1,
            "reload uses a fresh realm, cursor and callbacks");
    auto weak = std::weak_ptr(replacement);
    replacement.reset();
    context.js->with_owner([&] {
        auto *cx = context.js->global_context;
        JS::RootedValue wrapper(cx);
        for (auto *show = context.js->runtimes.begin(); show;
             show = static_cast<JsExecutionContext *>(show->next)) {
            JsRealmScope realm(*show);
            if (context.js->show_id(cx) == fourth) {
                JS::RootedObject global(cx, show->global());
                require(JS_GetProperty(cx,global,"source",&wrapper) && wrapper.isObject(),
                        "retain replacement wrapper across reset");
            }
        }
        context.reset();
        require(wrapper.isObject() && !js_private(&wrapper.toObject()), "retired native pointer cleared");
    });
    require(weak.expired(), "reset releases replacement collector");
    context.cafudda(0);
    std::printf("PASS beat lifetime: %llu retained beats, 4 realms, forced GC, self-unload, "
                "nested run, device generation fence, reload and reset\n", (unsigned long long)count);
}
#endif

ViewPort *attach_screen(Context &context) {
    // Reset deletes registered viewports. Each fixture needs a fresh screen.
    std::unique_ptr<ViewPort> screen(Factory<ViewPort>::new_instance("Screen", "soft"));
    require(screen && screen->init(5, 4, 32), "initialize software screen");
    require(context.add_screen(screen.get()), "register software screen");
    return screen.release(); // Context owns the screen.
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

void sample_script_frame(char *script, const char *path) {
    constexpr int width = 320, height = 180;
    Context context;
    auto *screen = context.script_screen("sdl");
    require(screen && screen->init(width, height, 32) && context.add_screen(screen),
            "open script sampling viewport");
    require(context.open_script(script) == 1 && context.quit, "run startup script to quit");

    // Let each worker finish any feed already in progress, then publish the
    // final authored pixels. Sample the settled state at the requested frame.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (Layer *layer = screen->layers.begin(); layer; layer = static_cast<Layer *>(layer->next)) {
        auto frame = freej_engine::FrameAccess::layer(*layer);
        const auto generation = (frame ? frame->generation : 0) + 2;
        while (!frame || frame->generation < generation) {
            require(std::chrono::steady_clock::now() < deadline, "script layer did not publish its frame");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            frame = freej_engine::FrameAccess::layer(*layer);
        }
    }
    context.cafudda(0);

    std::ofstream output(path, std::ios::binary);
    for (int y = 0; y < height; ++y) {
        const auto *row = static_cast<const char *>(screen->coords(0, y));
        require(row, "read the rendered viewport row");
        output.write(row, width * sizeof(uint32_t));
    }
    output.close();
    require(bool(output), "write the rendered script frame");
}

void layer_formats(const char *movie_path) {
    const auto movie = std::filesystem::absolute(movie_path);
    FixtureDirectory directory;
    std::ofstream("shape.SvG") << R"(<svg xmlns="http://www.w3.org/2000/svg" width="4" height="3">
<rect width="4" height="3" fill="red"/></svg>)";
    std::filesystem::copy_file("shape.SvG", "i");
    std::ofstream("pixel.ppm", std::ios::binary) << "P6\n1 1\n255\n" << "rgb";
    const unsigned char tga[] = {0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,0x28,
                                 0x10,0x20,0x30,0xff};
    std::ofstream("pixel.TGA", std::ios::binary).write(
        reinterpret_cast<const char *>(tga), sizeof tga);
    const unsigned char gif[] = {'G','I','F','8','9','a',1,0,1,0,0x80,0,0,
                                 0,0,0,255,255,255,0x2c,0,0,0,0,1,0,1,0,0,
                                 2,2,0x44,1,0,0x3b};
    std::ofstream("pixel.GIF", std::ios::binary).write(
        reinterpret_cast<const char *>(gif), sizeof gif);
    std::filesystem::copy_file(movie, "clip.MKV");
    std::filesystem::copy_file(movie, "v");
    std::ofstream("n") << "ordinary text without a layer type";
#ifdef WITH_TEXTLAYER
    std::ofstream("words.TXT") << "hello";
#endif

    Context context;
    attach_screen(context);
    const auto open = [&](std::string name) {
        return std::unique_ptr<Layer>(context.open(name.data()));
    };
    for (const char *name : {"shape.SvG", "i", "pixel.ppm", "pixel.TGA"}) {
        const auto layer = open(name);
        require(dynamic_cast<ImageLayer *>(layer.get()), name);
        const bool svg = std::string_view(name) == "shape.SvG" || std::string_view(name) == "i";
        require(layer->geo.w == (svg ? 4 : 1) && layer->geo.h == (svg ? 3 : 1),
                "image loader reports decoded dimensions");
    }
    for (const char *name : {"clip.MKV", "v"}) {
        const auto video = open(name);
        require(dynamic_cast<VideoLayer *>(video.get()), name);
        require(video->geo.w == 8 && video->geo.h == 8, "FFmpeg decodes the Matroska raster");
    }
    const auto animation = open("pixel.GIF");
    require(dynamic_cast<VideoLayer *>(animation.get()), "GIF retains movie playback");
    require(!open("n"), "unsupported short filename is rejected");
#ifdef WITH_TEXTLAYER
    require(dynamic_cast<TextLayer *>(open("words.TXT").get()), "text retains its explicit route");
#endif
}

#ifdef WITH_LUNASVG
void svg_js_lifetime() {
    Context context;
    require(context.js != nullptr, "initialize SVG script interpreter");
    auto *screen = attach_screen(context);
    auto collect = [&] {
        context.js->with_owner([&] {
            JSContext *cx = context.js->global_context;
            JsRealmScope realm(*context.js->global_runtime);
            JS::PrepareForFullGC(cx);
            JS::NonIncrementalGC(cx, JS::GCOptions::Shrink, JS::GCReason::API);
        });
    };
    evaluate(context, R"JS(
        function check(value, message) { if (!value) throw Error(message); }
        function throws(callback, pattern) {
            try { callback(); } catch (error) {
                check(pattern.test(String(error)), String(error));
                return;
            }
            throw Error("expected exception matching " + pattern);
        }
        var svg = new SVGLayer(80, 40);
        var explicit = new LunaSvgLayer(80, 40);
        check(SVGLayer.prototype === LunaSvgLayer.prototype, "constructors share a prototype");
        check(svg instanceof Layer && explicit instanceof SVGLayer && svg instanceof LunaSvgLayer,
              "both constructors share Layer inheritance");
        throws(() => new SVGLayer(0, 40), /dimensions/);
        throws(() => new LunaSvgLayer(80, 4.5), /dimensions/);
        throws(() => new SVGLayer(65536, 40), /dimensions/);
        check(svg.w === 80 && svg.h === 40, "native dimensions");
        svg.name = "artwork";
        svg.activate();
        check(svg.name === "artwork", "existing Layer name property");
        check(svg.root === null && svg.byId("missing") === null && svg.query("rect") === null,
              "no document yields no match");
        check(svg.queryAll("rect").length === 0, "no document yields an empty array");
        check(svg.open("renderer-contract.svg") && explicit.open("renderer-contract.svg"),
              "load through both constructors");
        check(add_layer(svg), "register the loaded artwork as a Layer");
        check(svg.filename === "renderer-contract.svg", "existing filename property");
        var root = svg.root;
        var bolt = svg.byId("bolt");
        var label = svg.byId("label").children[0];
        var sibling = svg.query(".sibling");
        var [first, second] = svg.queryAll(".sibling");
        check(root.kind === "svg" && root.id === "fixture" && root.parent === null, "root and ID");
        check(bolt === svg.query("#bolt") && bolt.parent === svg.byId("rig"), "canonical hierarchy");
        check(bolt.children.length === 3 && bolt.children[0] === svg.byId("washer") &&
              bolt.children[1] === first && bolt.children[2] === second && sibling === first,
              "authored match and child order");
        check(first !== second && first.id === null && second.id === null &&
              first.kind === "path" && second.kind === "path", "distinct anonymous paths");
        check(label.kind === "#text" && label.id === null && label.data === "K" &&
              label.parent.id === "label" && label.children.length === 0 && !("data" in bolt),
              "narrow text access");
        check(svg.byId("Bolt") === null && svg.query(".absent") === null &&
              svg.queryAll(".absent").length === 0, "exact ID and missing matches");
        check(svg.byId("stamp").children.length === 0, "use descendants are not authored parts");
        check(explicit.byId("bolt") !== bolt && explicit.root !== root, "layer-local wrappers");
        throws(() => explicit.byId(bolt), /string/);
        throws(() => svg.query.call({}, "path"), /SVGLayer/);
        throws(() => svg.loadSVG.call(new GeometryLayer(8, 8), "<svg/>"), /SVGLayer/);
        throws(() => Object.getOwnPropertyDescriptor(SVGLayer.prototype, "root").get.call({}),
               /SVGLayer/);
        var nodeParent = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(bolt), "parent").get;
        var textData = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(label), "data").get;
        throws(() => nodeParent.call(svg), /SVG node/);
        throws(() => textData.call(bolt), /text node/);
    )JS", "SVG wrapper selection and inheritance");
    require(screen->layers.len() == 1, "register native SVG layer on the existing screen");
    collect();
    evaluate(context, R"JS(
        check(svg.root === root && svg.byId("bolt") === bolt && label.data === "K",
              "stable wrapper identity and text after GC");
        check(!svg.open("malformed.svg"), "file with an unterminated attribute is rejected");
        check(!svg.open("missing.svg"), "missing file is rejected");
        check(!svg.loadSVG("<svg><rect width='7"), "XML with an unterminated attribute is rejected");
        check(svg.root === root && bolt.kind === "g" && label.data === "K",
              "failed reload preserves the generation");
        check(svg.open("duplicate-ids.svg"), "duplicate fixture loads");
        throws(() => svg.byId("duplicate"), /ambiguous SVG id/);
        check(svg.queryAll("#duplicate").length === 2, "CSS still matches both authored IDs");
        throws(() => bolt.kind, /stale/);
        throws(() => label.data, /stale/);
        check(explicit.byId("bolt").kind === "g", "replacement is isolated to its own layer");
        var duplicateRoot = svg.root;
        check(svg.loadSVG('<svg width="20" height="10"><g id="bolt"/></svg>'),
              "load replacement XML bytes");
        check(svg.byId("bolt") !== bolt && svg.byId("bolt").parent === svg.root &&
              svg.root !== duplicateRoot, "new generation creates distinct wrappers");
        throws(() => duplicateRoot.children, /stale/);
        var last = svg.byId("bolt");
        svg.close();
        check(svg.root === null && svg.queryAll("*").length === 0, "close retires the document");
        throws(() => last.parent, /stale/);
        check(svg.open("renderer-contract.svg") && svg.byId("bolt") !== last, "reopen after close");
        var survivor = (() => {
            const temporary = new LunaSvgLayer(20, 10);
            check(temporary.loadSVG('<svg width="20" height="10"><g id="retained"/></svg>'),
                  "load a temporary owner");
            return temporary.byId("retained");
        })();
    )JS", "SVG generation replacement and close");
    collect();
    evaluate(context, "check(survivor.id === 'retained' && survivor.parent.kind === 'svg',"
                      " 'node keeps its layer owner across GC');",
             "SVG borrowed owner survives GC");
    std::puts("PASS svg-js-lifetime: constructor, selection, GC, replacement, close and receiver contracts");
}

void svg_js_animation() {
    Context context;
    require(context.js != nullptr, "initialize SVG replay interpreter");
    attach_screen(context);
    context.poll_events = true;
    std::ifstream input("js-animation.js");
    require(static_cast<bool>(input), "open SVG script replay fixture");
    const std::string source(std::istreambuf_iterator<char>{input}, {});
    evaluate(context, source, "SVG animation fixture");
    for (int time : {0, 1, 2, 2, 1, 0}) {
        evaluate(context, "elapsedSeconds = " + std::to_string(time), "set replay elapsed time");
        context.cafudda(0);
    }
    evaluate(context, "verifyReplay()", "compare fixed-time SVG script replay");
    std::puts("PASS svg-js-animation: frames=6 clock=0,1,2,2,1,0 edits, picking, matrices and pixels verified");
}
#endif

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

void contour_scene() {
    Context context;
    auto *screen = attach_screen(context);
    evaluate(context, R"JS(
        var contour = new GeometryLayer(8, 8);
        if (!add_layer(contour)) throw Error("register contour canvas");
        function resetContour() {
            contour.color(0, 0, 0, 0);
            contour.clear();
            contour.color(18, 52, 86);
        }
        resetContour();
        contour.polyline([[-3, 1], [6, 1], [6, 6]]);
    )JS");
    auto *layer = dynamic_cast<GeoLayer *>(screen->layers.begin());
    require(layer && screen->layers.len() == 1, "find the JS contour canvas");
    auto at = [](const void *canvas, int x, int y) {
        return static_cast<const uint32_t *>(canvas)[8 * y + x];
    };
    const void *canvas = layer->feed();
    const auto default_color = pixel(18, 52, 86);
    require(at(canvas, 0, 1) == default_color && at(canvas, 6, 6) == default_color &&
            at(canvas, 3, 3) == 0 && at(canvas, 0, 0) == 0,
            "open stroke clips the first segment and has no closing diagonal");

    evaluate(context, R"JS(
        resetContour();
        contour.polyline([[-32768, -32768], [32767, 32767]]);
    )JS");
    canvas = layer->feed();
    require(at(canvas, 0, 0) == default_color && at(canvas, 7, 7) == default_color &&
            at(canvas, 0, 1) == 0, "open diagonal clips over the full signed coordinate range");

    evaluate(context, R"JS(
        resetContour();
        contour.polygon([[1, 1], [6, 1], [6, 6]], 0xe23344ff);
    )JS");
    canvas = layer->feed();
    require(at(canvas, 3, 3) == pixel(0xe2, 0x33, 0x44) && at(canvas, 4, 2) == 0,
            "closed outline draws its closing diagonal and leaves the interior empty");

    evaluate(context, R"JS(
        resetContour();
        contour.polygon_fill([[1, 1], [6, 1], [6, 6]]);
    )JS");
    canvas = layer->feed();
    require(at(canvas, 4, 2) == default_color && at(canvas, 2, 4) == 0,
            "filled polygon covers only the interior and its boundary");

    evaluate(context, R"JS(
        resetContour();
        contour.polygon_fill([[-32768, -32768], [32767, 32767], [32767, -32768]]);
    )JS");
    canvas = layer->feed();
    require(at(canvas, 0, 0) == default_color && at(canvas, 1, 1) == default_color &&
            at(canvas, 0, 1) == 0, "filled diagonal clips over the full signed coordinate range");

    evaluate(context, R"JS(
        resetContour();
        contour.polygon_fill([[-32768, 0], [32767, 0], [32767, 2], [1, 2],
                              [1, 1], [-1, 1], [-1, 2], [-32768, 2]]);
    )JS");
    canvas = layer->feed();
    require(at(canvas, 0, 0) == default_color && at(canvas, 0, 2) == 0 &&
            at(canvas, 1, 2) == default_color && at(canvas, 7, 2) == default_color,
            "filled scanlines sort intersections across the full signed coordinate range");

    evaluate(context, R"JS(
        resetContour();
        contour.bezier([[1, 6], [4, 0], [7, 6]], 2, 0x398af1ff);
    )JS");
    canvas = layer->feed();
    const auto curve_color = pixel(0x39, 0x8a, 0xf1);
    require(at(canvas, 1, 6) == curve_color && at(canvas, 4, 3) == curve_color &&
            at(canvas, 7, 6) == curve_color && at(canvas, 4, 6) == 0,
            "the sampled Bézier reaches its endpoints and curves away from the chord");
    std::puts("PASS contour scene: exact clipped, closed, filled and curved pixels");

    struct ErrorCase {
        const char *name;
        const char *call;
        const char *recovery;
    };
    const char *stroke = "contour.polyline([[1, 1], [6, 1]])";
    const char *outline = "contour.polygon([[1, 1], [6, 1], [6, 6]])";
    const char *fill = "contour.polygon_fill([[1, 1], [6, 1], [6, 6]])";
    const char *curve = "contour.bezier([[1, 1], [4, 6], [6, 1]], 2)";
    const ErrorCase cases[] = {
        {"sparse point list", "contour.polyline([[1,1], , [6,1]])", stroke},
        {"sparse point pair", "contour.polygon([[1,1], [6,1], [6, ,]])", outline},
        {"malformed final pair", "contour.polygon_fill([[1,1], [6,1], [6,6,6]])", fill},
        {"non-array point list", "contour.polyline({0:[1,1], 1:[6,1], length:2})", stroke},
        {"accessor coordinate", "contour.polyline([[1,1], "
                                "Object.defineProperty([6,1], 1, {get: () => 1})])", stroke},
        {"infinite coordinate", "contour.bezier([[1,1], [4,6], [6,Infinity]], 2)", curve},
        {"NaN coordinate", "contour.polyline([[1,1], [NaN,1]])", stroke},
        {"fractional coordinate", "contour.polyline([[1,1], [6.5,1]])", stroke},
        {"high coordinate", "contour.polygon([[1,1], [6,1], [32768,6]])", outline},
        {"low coordinate", "contour.polygon_fill([[1,1], [6,1], [-32769,6]])", fill},
        {"short polyline", "contour.polyline([[1,1]])", stroke},
        {"short polygon", "contour.polygon([[1,1], [6,1]])", outline},
        {"short filled polygon", "contour.polygon_fill([[1,1], [6,1]])", fill},
        {"short Bézier", "contour.bezier([[1,1], [6,1]], 2)", curve},
        {"excess contour points", "contour.polyline(Array(1025).fill([1,1]))", stroke},
        {"excess Bézier points", "contour.bezier(Array(17).fill([1,1]), 2)", curve},
        {"missing steps", "contour.bezier([[1,1], [4,6], [6,1]])", curve},
        {"too few steps", "contour.bezier([[1,1], [4,6], [6,1]], 1)", curve},
        {"fractional steps", "contour.bezier([[1,1], [4,6], [6,1]], 2.5)", curve},
        {"non-finite steps", "contour.bezier([[1,1], [4,6], [6,1]], Infinity)", curve},
        {"excess steps", "contour.bezier([[1,1], [4,6], [6,1]], 4097)", curve},
        {"over-budget Bézier", "contour.bezier(Array(16).fill([1,1]), 256)", curve},
        {"invalid packed color", "contour.polygon([[1,1], [6,1], [6,6]], 'red')", outline},
    };
    for (const auto &test : cases) {
        evaluate(context, "resetContour(); contour.pixel(7, 7);");
        const auto *pixels = static_cast<const uint32_t *>(layer->feed());
        std::array<uint32_t, 64> before;
        std::copy_n(pixels, before.size(), before.begin());
        evaluate(context, std::string("{ let caught = false; try { ") + test.call +
                          "; } catch (error) { caught = error instanceof Error; }"
                          " if (!caught) throw Error('expected a catchable contour error'); }",
                 test.name);
        pixels = static_cast<const uint32_t *>(layer->feed());
        require(std::equal(before.begin(), before.end(), pixels), test.name);
        evaluate(context, test.recovery, test.name);
        canvas = layer->feed();
        require(at(canvas, 1, 1) == default_color && at(canvas, 7, 7) == default_color,
                test.name);
    }
    std::printf("PASS contour errors: %zu rejected calls preserved the canvas and recovered\n",
                std::size(cases));
}

void large_contour_scene() {
    constexpr int extent = 32769;
    for (bool wide : {true, false}) {
        const int width = wide ? extent : 8;
        const int height = wide ? 8 : extent;
        Context context;
        auto *screen = attach_screen(context);
        evaluate(context, "var canvas = new GeometryLayer(" + std::to_string(width) +
                          ", " + std::to_string(height) + ");");
        evaluate(context, R"JS(
            if (!add_layer(canvas)) throw Error("register large contour canvas");
            canvas.color(226, 51, 68);
            canvas.polyline([[-2, 1], [6, 1], [6, 6]]);
            canvas.polygon_fill([[1, 3], [4, 3], [4, 6], [1, 6]], 0x318bd0ff);
        )JS");
        evaluate(context, wide ? "canvas.polyline([[32766, 0], [32767, 0]]);"
                               : "canvas.polyline([[0, 32766], [0, 32767]]);");
        evaluate(context, wide ? R"JS(
            canvas.polyline([[1, 2], [2, 2]], 0x80604080);
            canvas.polyline([[32766, 2], [32767, 2]], 0x80604080);
        )JS" : R"JS(
            canvas.polyline([[1, 6], [1, 7]], 0x80604080);
            canvas.polyline([[1, 32766], [1, 32767]], 0x80604080);
        )JS");
        auto *layer = dynamic_cast<GeoLayer *>(screen->layers.begin());
        require(layer && screen->layers.len() == 1, "find the large JS contour canvas");
        auto *pixels = static_cast<const uint32_t *>(layer->feed());
        auto at = [&](int x, int y) { return pixels[y * width + x]; };
        const auto stroke = pixel(226, 51, 68);
        const auto fill = pixel(49, 139, 208);
        require(at(0, 1) == stroke && at(6, 6) == stroke && at(0, 0) == 0,
                wide ? "clipped contour stroke on a wide canvas"
                     : "clipped contour stroke on a tall canvas");
        require(at(2, 4) == fill && at(5, 4) == 0,
                wide ? "filled contour on a wide canvas"
                     : "filled contour on a tall canvas");
        require(wide ? at(32767, 0) == stroke && at(32768, 0) == 0
                     : at(0, 32767) == stroke && at(0, 32768) == 0,
                "contour drawing reaches the maximum signed coordinate");
        const auto blend = wide ? at(2, 2) : at(1, 7);
        const auto signed_edge = wide ? at(32767, 2) : at(1, 32767);
        const auto next_pixel = wide ? at(32768, 2) : at(1, 32768);
        require((signed_edge & ~alpha_bitmask) == (pixel(64, 48, 32) & ~alpha_bitmask) &&
                signed_edge == blend && next_pixel == 0,
                "blended contour stroke reaches the maximum signed coordinate");

        evaluate(context, wide ? R"JS(
            canvas.draw(g => {
                g.clear(0);
                g.circle_fill(32767, 4, 1, 0x80604080);
            });
        )JS" : R"JS(
            canvas.draw(g => {
                g.clear(0);
                g.circle_fill(4, 32767, 1, 0x80604080);
            });
        )JS");
        pixels = static_cast<const uint32_t *>(layer->feed());
        require(wide ? at(32768, 4) == blend && at(32768, 5) == 0
                     : at(4, 32768) == blend && at(5, 32768) == 0,
                "clipped circle blends its last pixel beyond the signed center range");
        evaluate(context, "canvas.draw(g => { g.clear(0); g.circle_fill(0,0,32767); });");
        pixels = static_cast<const uint32_t *>(layer->feed());
        require(wide ? at(0, 0) == stroke && at(32767, 0) == stroke && at(32768, 0) == 0
                     : at(0, 0) == stroke && at(0, 32767) == stroke && at(0, 32768) == 0,
                "maximum radius reaches its axis endpoint after canvas clipping");
    }
    std::puts("PASS large contours: 32769-wide and 32769-tall canvases");
    std::puts("PASS scoped circles: clipped alpha spans and maximum radius on both axes");
}

void path_scene() {
    Context context;
    auto *screen = attach_screen(context);
    evaluate(context, R"JS(
        var drawing = new GeometryLayer(96, 64);
        if (!add_layer(drawing)) throw Error("register path canvas");
        function resetPathCanvas() {
            drawing.color(0, 0, 0, 0);
            drawing.clear();
            drawing.color(18, 52, 86);
        }
        function expectPoint(point, x, y) {
            if (!point || Math.hypot(point[0] - x, point[1] - y) > 1e-10)
                throw Error("unexpected path point: " + point + " expected " + [x, y]);
        }
        function expectPathError(call) {
            try { call(); } catch (error) {
                if (error instanceof Error) return;
                throw error;
            }
            throw Error("expected a catchable path error");
        }

        var empty = drawing.path();
        if (empty.closePath().pointAt(0.5) !== null) throw Error("empty path point");
        var anchor = drawing.path().moveTo(4.25, 4.5).moveTo(6.5, 6.25);
        anchor.lineTo(6.5, 6.25).closePath();
        expectPoint(anchor.pointAt(0), 6.5, 6.25);
        expectPoint(anchor.pointAt(1), 6.5, 6.25);
        var elbow = drawing.path().moveTo(2, 4).lineTo(32, 4)
            .lineTo(32, 4).lineTo(32, 14);
        expectPoint(elbow.pointAt(-2), 2, 4);
        expectPoint(elbow.pointAt(0.5), 22, 4);
        expectPoint(elbow.pointAt(0.75), 32, 4);
        expectPoint(elbow.pointAt(2), 32, 14);
        elbow.pointAt(0.5)[0] = 67;
        expectPoint(elbow.pointAt(0.5), 22, 4);
        resetPathCanvas();
        drawing.stroke(empty);
        drawing.stroke(anchor);
        drawing.stroke(elbow, {end: 0});
        drawing.stroke(elbow, {end: -1});
    )JS", "neutral paths and distance-weighted elbow");
    auto *layer = dynamic_cast<GeoLayer *>(screen->layers.begin());
    require(layer && screen->layers.len() == 1, "find the JS path canvas");
    auto canvas = [&] { return static_cast<const uint32_t *>(layer->feed()); };
    auto at = [](const uint32_t *pixels, int x, int y) { return pixels[96 * y + x]; };
    constexpr int pixel_count = 96 * 64;
    const uint32_t ink = pixel(18, 52, 86);
    const uint32_t other_ink = pixel(0xe2, 0x33, 0x44);
    const uint32_t *pixels = canvas();
    require(std::none_of(pixels, pixels + pixel_count, [](uint32_t p) { return p != 0; }),
            "empty, move-only and zero-progress strokes leave all pixels blank");

    evaluate(context, "drawing.stroke(elbow, {end: 0.5});", "forward elbow reveal");
    pixels = canvas();
    const std::vector<uint32_t> halfway(pixels, pixels + pixel_count);
    require(at(pixels, 2, 4) == ink && at(pixels, 22, 4) == ink && at(pixels, 23, 4) == 0 &&
            at(pixels, 32, 5) == 0, "half distance ends exactly at the forward tip");
    evaluate(context, "resetPathCanvas(); drawing.stroke(elbow, {end: 2});", "full elbow reveal");
    pixels = canvas();
    require(at(pixels, 32, 14) == ink && at(pixels, 31, 14) == 0, "clamped full elbow endpoint");
    evaluate(context, "resetPathCanvas(); drawing.stroke(elbow, {end: 0.5});", "reverse elbow reveal");
    require(std::equal(halfway.begin(), halfway.end(), canvas()), "reverse scrub reproduces the forward pixels");

    evaluate(context, R"JS(
        resetPathCanvas();
        drawing.stroke(elbow, {end: 0.5, offset: [1.5, 13.25]});
        drawing.stroke(elbow, {end: 0.5, offset: [40, 13], color: 0xe23344ff});
        expectPoint(elbow.pointAt(0.5), 22, 4);
    )JS", "one path and two offsets");
    pixels = canvas();
    require(at(pixels, 24, 17) == ink && at(pixels, 25, 17) == 0 &&
            at(pixels, 62, 17) == other_ink && at(pixels, 63, 17) == 0 &&
            at(pixels, 22, 4) == 0, "translation applies before rounding and only affects painting");

    evaluate(context, R"JS(
        var gap = drawing.path().moveTo(2, 22).lineTo(9, 22)
            .moveTo(25, 34).lineTo(43, 34).moveTo(90, 62);
        expectPoint(gap.pointAt(7 / 25), 9, 22);
        expectPoint(gap.pointAt(9 / 25), 27, 34);
        expectPoint(gap.pointAt(1), 43, 34);
        resetPathCanvas();
        drawing.stroke(gap, {end: 7 / 25});
    )JS", "exact disjoint breakpoint");
    pixels = canvas();
    require(at(pixels, 9, 22) == ink && at(pixels, 25, 34) == 0,
            "exact disjoint break paints only the preceding contour");
    evaluate(context, "resetPathCanvas(); drawing.stroke(gap, {end: 9/25});", "second contour reveal");
    pixels = canvas();
    require(at(pixels, 9, 22) == ink && at(pixels, 17, 28) == 0 && at(pixels, 25, 34) == ink &&
            at(pixels, 27, 34) == ink && at(pixels, 28, 34) == 0, "subpaths never paint across their gap");

    evaluate(context, R"JS(
        elbow.lineTo(62, 14);
        expectPoint(elbow.pointAt(0.5), 32, 9);
        resetPathCanvas();
        drawing.stroke(elbow, {end: 0.5});
    )JS", "path mutation updates measured distance");
    pixels = canvas();
    require(at(pixels, 32, 9) == ink && at(pixels, 32, 10) == 0, "mutation changes the measured raster tip");

    evaluate(context, R"JS(
        const controls = [[5, 27], [12, 55], [85, 6], [82, 48]];
        var curve = drawing.path().moveTo(...controls[0])
            .bezierCurveTo(...controls[1], ...controls[2], ...controls[3]);
        function referenceCubic(control) {
            const samples = [[...control[0], 0]];
            for (let i = 1; i <= 32768; ++i) {
                const t = i / 32768, u = 1 - t;
                const weights = [u*u*u, 3*u*u*t, 3*u*t*t, t*t*t];
                const x = control.reduce((sum, pair, j) => sum + pair[0] * weights[j], 0);
                const y = control.reduce((sum, pair, j) => sum + pair[1] * weights[j], 0);
                const prev = samples[i - 1];
                samples.push([x, y, prev[2] + Math.hypot(x - prev[0], y - prev[1])]);
            }
            return function (progress) {
                const distance = progress * samples[samples.length - 1][2];
                const i = samples.findIndex(point => point[2] >= distance);
                if (i === 0) return samples[0];
                const prev = samples[i - 1], next = samples[i];
                const t = (distance - prev[2]) / (next[2] - prev[2]);
                return [prev[0] + t * (next[0] - prev[0]), prev[1] + t * (next[1] - prev[1])];
            };
        }
        const curveReference = referenceCubic(controls);
        var curveTip;
        function scrubCurve(progress) {
            resetPathCanvas();
            drawing.stroke(curve, {end: progress});
            curveTip = curve.pointAt(progress);
            const reference = curveReference(progress);
            if (Math.hypot(curveTip[0] - reference[0], curveTip[1] - reference[1]) > 1)
                throw Error("cubic distance error at " + progress + ": " + curveTip + " vs " + reference);
        }
        expectPoint(curve.pointAt(0), 5, 27);
        expectPoint(curve.pointAt(1), 82, 48);
    )JS", "independent high-resolution cubic reference");
    const int steps[] = {10, 25, 50, 75, 90, 100, 90, 75, 50, 25, 10};
    for (int step : steps) {
        evaluate(context, "scrubCurve(" + std::to_string(step) + "/100);", "scrub cubic by distance");
        pixels = canvas();
        const std::vector<uint32_t> before(pixels, pixels + pixel_count);
        evaluate(context, "drawing.pixel(Math.round(curveTip[0]), Math.round(curveTip[1]), 0xe23344ff);",
                 "identify the rounded pointAt pixel");
        pixels = canvas();
        require(std::count(pixels, pixels + pixel_count, other_ink) == 1,
                "pointAt identifies one visible raster pixel");
        const auto tip = std::find(pixels, pixels + pixel_count, other_ink);
        require(before[tip - pixels] == ink, "the rendered curve reaches rounded pointAt during both scrub directions");
    }

    evaluate(context, R"JS(
        resetPathCanvas();
        drawing.pixel(0, 0);
        const outOfRange = drawing.path().moveTo(2, 2).lineTo(12, 2).lineTo(32767, 4);
        expectPathError(() => drawing.stroke(outOfRange, {offset: [1, 0]}));
        expectPathError(() => drawing.stroke(elbow, {end: NaN}));
        expectPathError(() => drawing.stroke(elbow, {end: Infinity}));
        expectPathError(() => drawing.stroke(elbow, {offset: [, 0]}));
        expectPathError(() => drawing.stroke(elbow, {offset: [0, NaN]}));
        expectPathError(() => drawing.stroke(elbow, {color: "red"}));
        expectPathError(() => drawing.stroke(Object.create(elbow)));
        expectPathError(() => elbow.pointAt(-Infinity));
        expectPathError(() => elbow.pointAt.call({}, 0.5));
        expectPathError(() => empty.lineTo(0, 0));
        expectPathError(() => elbow.bezierCurveTo(0, 0, 1, 1, 2, 32768));
        expectPoint(elbow.pointAt(1), 62, 14);

        const full = drawing.path().moveTo(0, 0);
        for (let i = 0; i < 65535; ++i) full.lineTo(1 + i % 2, 0);
        expectPathError(() => full.bezierCurveTo(5, 9, 20, 7, 30, 1));
        expectPoint(full.pointAt(1), 1, 0);
        full.lineTo(3, 0);
        expectPathError(() => full.lineTo(4, 0));
        expectPoint(full.pointAt(1), 3, 0);
    )JS", "path validation and bounded mutation");
    pixels = canvas();
    require(pixels[0] == ink &&
            std::none_of(pixels + 1, pixels + pixel_count, [](uint32_t p) { return p != 0; }),
            "rejected path operations preserve the entire canvas");
    evaluate(context, "drawing.stroke(elbow);", "valid stroke after rejected options");
    require(at(canvas(), 62, 14) == ink, "stroke recovers after validation errors");
    std::puts("PASS distance paths: neutral, elbow, gap, offsets, mutation, 11 cubic tips and validation");
}

#ifdef WITH_CAIRO
void vector_path_scene() {
    Context context;
    auto *screen = attach_screen(context);
    evaluate(context, R"JS(
        var vector = new VectorLayer(48, 32);
        var geometry = new GeometryLayer(48, 32);
        if (!add_layer(vector)) throw Error("register vector canvas");
        const route = geometry.path().moveTo(4.25, 8).lineTo(24.25, 8).lineTo(24.25, 18);
        const other = vector.path().moveTo(6, 25).lineTo(12, 25).moveTo(24, 21).lineTo(28, 21);
        const empty = vector.path();
        if (route.length() !== 30 || route.pointAt(0.5).join() !== "19.25,8" ||
            other.pointAt(0.6).join() !== "12,25" || empty.length() !== 0 ||
            empty.pointAt(0.5) !== null)
            throw Error("shared distance path measurements");
        geometry.stroke(other); // A VectorLayer path also works on GeometryLayer.
        vector.color(0x204060ff);
        vector.lineWidth = 2;
        vector.clear(0);
        vector.stroke(route, {end: 0.5, offset: [1.5, 2]});
    )JS", "vector path distance and cross-layer reuse");
    auto *layer = dynamic_cast<CairoLayer *>(screen->layers.begin());
    require(layer, "find the VectorLayer");
    const auto canvas = [&] { return static_cast<const uint32_t *>(layer->feed()); };
    const auto at = [](const uint32_t *pixels, int x, int y) { return pixels[y * 48 + x]; };
    const auto ink = pixel(32, 64, 96);
    const auto *pixels = canvas();
    require(at(pixels, 7, 9) == ink && (at(pixels, 20, 10) & alpha_bitmask) &&
            at(pixels, 21, 10) == 0 && at(pixels, 24, 15) == 0,
            "Cairo stroke reveals the fractional translated prefix");
    std::vector<uint32_t> halfway(pixels, pixels + 48 * 32);

    evaluate(context, R"JS(
        vector.clear(0);
        vector.stroke(route);
        vector.clear(0);
        vector.stroke(route, {end: 0.5, offset: [1.5, 2]});
    )JS", "vector path scrub backward");
    require(std::equal(halfway.begin(), halfway.end(), canvas()), "backward reveal reproduces every pixel");

    evaluate(context, R"JS(
        vector.clear(0);
        vector.stroke(other, {end: 0.6});
    )JS", "vector path contour break");
    pixels = canvas();
    require(at(pixels, 7, 24) == ink && at(pixels, 25, 20) == 0, "exact break excludes the next contour");
    evaluate(context, "vector.stroke(other, {end: 5});", "vector path full clamped progress");
    pixels = canvas();
    require(at(pixels, 25, 20) == ink && at(pixels, 18, 22) == 0, "contours are drawn without a bridge");

    evaluate(context, R"JS(
        vector.clear();
        vector.clear(0);
        vector.beginPath();
        vector.moveTo(10, 4);
        vector.lineTo(18, 4);
        vector.save();
        vector.translate(1, 2);
        vector.stroke(route, {end: 0.5, color: 0xff0000ff});
        vector.circle_fill(19.25, 8, 2, 0x00ff00ff);
        vector.restore();
        vector.stroke();
        vector.stroke(empty);
        vector.stroke(route, {end: -1});
    )JS", "stroke transform, tip marker, legacy path and ink");
    pixels = canvas();
    require(at(pixels, 13, 3) == ink && at(pixels, 8, 9) == pixel(255, 0, 0) &&
            at(pixels, 20, 10) == pixel(0, 255, 0) && at(pixels, 9, 7) == 0,
            "packed overrides preserve legacy path and ink, and Cairo transforms align the tip");

    std::vector<uint32_t> before_invalid(pixels, pixels + 48 * 32);
    evaluate(context, R"JS(
        function rejects(fn) {
            try { fn(); } catch (e) { if (e instanceof Error) return; throw e; }
            throw Error("expected catchable vector drawing error");
        }
        rejects(() => vector.stroke(route, {offset: [32767, 0]}));
        rejects(() => vector.stroke(route, {end: Infinity}));
        rejects(() => vector.stroke({}));
        rejects(() => vector.circle_fill(0, 0, -1));
    )JS", "invalid vector drawing arguments");
    require(std::equal(before_invalid.begin(), before_invalid.end(), canvas()), "invalid operations leave the canvas intact");

    evaluate(context, R"JS(
        vector.clear();
        const closed = vector.path().moveTo(4, 4).lineTo(14, 4).lineTo(14, 14).closePath();
        if (closed.pointAt(1).join() !== "4,4") throw Error("path closes at its anchor");
        vector.stroke(closed, {color: 0xff0000ff});
    )JS", "vector clear and closed stroke");
    pixels = canvas();
    require(at(pixels, 0, 0) == ink && at(pixels, 9, 9) == pixel(255, 0, 0),
            "clear uses layer ink and a closed contour strokes the closing edge");

    evaluate(context, R"JS(
        vector.clear(0);
        const curve = vector.path().moveTo(4, 25).bezierCurveTo(4, 5, 44, 5, 44, 25);
        const [x, y] = curve.pointAt(0.5);
        if (Math.hypot(x - 24, y - 10) > 1e-8) throw Error("symmetric cubic midpoint");
        vector.stroke(curve, {end: 0.5});
    )JS", "Cairo cubic reveal using measured distance");
    pixels = canvas();
    require(at(pixels, 4, 24) == ink && at(pixels, 23, 10) == ink && at(pixels, 25, 10) == 0,
            "Cairo draws the curved prefix up to the same measured point");
    std::puts("PASS VectorLayer path reuse, measured reveal, contours, tip marker and legacy stroke");
}

JS(expect_vector_worker_frame) {
    auto *context = js_get_owner(cx);
    auto *layer = context && context->screen ? context->screen->layers.begin() : nullptr;
    if (!layer || argc != 1 || !argv[0].isNumber()) JS_ERROR("expected a vector worker and color");
    auto current = freej_engine::FrameAccess::layer(*layer);
    const auto minimum = (current ? current->generation : 0) + 2;
    const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!current || current->generation < minimum) {
        if (std::chrono::steady_clock::now() >= stop) JS_ERROR("vector worker did not publish");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        current = freej_engine::FrameAccess::layer(*layer);
    }
    const auto ink = JS::ToUint32(argv[0].toNumber());
    if (!std::all_of(current->pixels.begin(), current->pixels.end(), [ink](auto p) { return p == ink; }))
        JS_ERROR("vector worker observed a partial or incorrect canvas");
    return true;
}

void vector_atomic_scene() {
    Context context;
    attach_screen(context);
    context.js->with_owner([&] {
        auto *cx = context.js->global_context;
        JsRealmScope realm(*context.js->global_runtime);
        JS::RootedObject global(cx, context.js->global_object);
        require(JS_DefineFunction(cx, global, "expectVectorWorkerFrame",
                                  js_method<expect_vector_worker_frame>, 1, 0), "install vector worker oracle");
    });
    evaluate(context, R"JS(
        const vector = new VectorLayer(32, 24);
        if (!add_layer(vector)) throw Error("attach vector canvas");
        vector.clear(0xff0000ff);
        vector.start();
        expectVectorWorkerFrame(0xffff0000);
        vector.draw(g => {
            g.clear();
            expectVectorWorkerFrame(0xffff0000);
            g.color(0x00ff00ff);
            g.fillRect(0, 0, 32, 24);
            expectVectorWorkerFrame(0xffff0000);
        });
        expectVectorWorkerFrame(0xff00ff00);
        const reason = new Error("cancel batch");
        try {
            vector.draw(g => {
                g.clear();
                expectVectorWorkerFrame(0xff00ff00);
                throw reason;
            });
            throw Error("expected draw failure");
        } catch (error) {
            if (error !== reason) throw error;
        }
        expectVectorWorkerFrame(0xff00ff00);
    )JS", "vector drawing publication while its worker reads the canvas");
    std::puts("PASS vector worker publishes the old pixels until the whole batch succeeds");
}

#endif

void drawing_scene() {
    Context context;
    auto *screen = attach_screen(context);
    evaluate(context, R"JS(
        var canvas = new GeometryLayer(16, 8);
        if (!add_layer(canvas)) throw Error("register drawing canvas");
        canvas.color(18, 52, 86);
        var route = canvas.path().moveTo(1, 0).lineTo(5, 0);
        var other = new GeometryLayer(2, 2), saved, thrown = {};
        function rejects(fn, expected) {
            try { fn(); } catch (e) {
                if (expected ? e === expected : e instanceof Error) return;
                throw e;
            }
            throw Error("expected draw error");
        }
        canvas.draw(g => {
            saved = g;
            g.clear(0x10203000);
            g.line(-3, 0, 3, 0);
            g.pixel(1, 0, 0xff0000ff);
            g.circle_fill(10, 4, 1, 0x00ff00ff);
            const points = [[0, 2], [4, 2], [4, 3]];
            g.polyline(points);
            points[0][1] = 7;
            const options = {offset:[1, 5], end:0.5};
            g.stroke(route, options);
            options.offset[1] = 7;
            route.lineTo(15, 0);
            other.draw(h => h.pixel(1, 1));
        });
    )JS", "record drawing and capture points, options and path");
    auto *layer = dynamic_cast<GeoLayer *>(screen->layers.begin());
    require(layer && screen->layers.len() == 1, "find the drawing canvas");
    std::array<uint32_t, 16 * 8> expected;
    expected.fill(pixel(16, 32, 48) & ~alpha_bitmask);
    const uint32_t ink = pixel(18, 52, 86);
    std::fill_n(expected.begin(), 4, ink);
    expected[1] = pixel(255, 0, 0);
    std::fill_n(expected.begin() + 2 * 16, 5, ink);
    expected[3 * 16 + 4] = ink;
    for (const int index : {3 * 16 + 10, 4 * 16 + 9, 4 * 16 + 10, 4 * 16 + 11, 5 * 16 + 10})
        expected[index] = pixel(0, 255, 0);
    std::fill_n(expected.begin() + 5 * 16 + 2, 3, ink);
    auto check = [&](const char *name) {
        const auto *pixels = static_cast<const uint32_t *>(layer->feed());
        require(pixels && std::equal(expected.begin(), expected.end(), pixels), name);
        require(layer->get_color() == 0x123456ff, name);
    };
    check("all six primitives and captured path match expected bytes");
    evaluate(context, "canvas.draw(g => g.pixel(0, 7));");
    expected[7 * 16] = ink;
    check("overlay retains existing ink and transparent RGB bytes");

    struct Failure { const char *name; const char *script; };
    const Failure failures[] = {
        {"escaped successful target", "rejects(() => saved.clear(0))"},
        {"original callback exception", "rejects(() => canvas.draw(g => { saved=g; g.clear(0); throw thrown }), thrown)"},
        {"escaped failed target", "rejects(() => saved.line(0,0,1,1))"},
        {"invalid last coordinate", "rejects(() => canvas.draw(g => { g.clear(0); g.pixel(1,NaN) }))"},
        {"caught invalid command", "rejects(() => canvas.draw(g => { g.clear(0); rejects(() => g.circle_fill(1,1,-1)) }))"},
        {"missing clear color", "rejects(() => canvas.draw(g => { g.pixel(2,2); g.clear() }))"},
        {"over-budget polyline sequence", "rejects(() => canvas.draw(g => { const p=Array(1024).fill([0,0]);"
                                         " for (let i=0;i<65;++i) g.polyline(p) }))"},
        {"nested drawing", "rejects(() => canvas.draw(g => { g.clear(0); canvas.draw(h => h.clear(0)) }))"},
        {"direct canvas write", "rejects(() => canvas.draw(g => { g.clear(0); canvas.rectangle_fill(0,0,5,5) }))"},
        {"direct ink write", "rejects(() => canvas.draw(g => { g.clear(0); canvas.color(255,0,0) }))"},
        {"stroke option exception", "rejects(() => canvas.draw(g => { saved=g; g.clear(0);"
                                    " g.stroke(route,{get color(){throw thrown}}) }), thrown); rejects(() => saved.clear(0))"},
        {"async callback", "rejects(() => canvas.draw(async g => { saved=g; g.clear(0) })); rejects(() => saved.clear(0))"},
        {"promise return", "rejects(() => canvas.draw(g => { g.clear(0); return Promise.resolve() }))"},
        {"thenable return", "rejects(() => canvas.draw(g => { g.clear(0); return {then(){}} }))"},
        {"target expired before then getter", "rejects(() => canvas.draw(g => { g.clear(0); return {get then(){"
                                               " rejects(() => g.clear(0)); throw thrown }} }), thrown)"},
    };
    for (const auto &failure : failures) {
        evaluate(context, failure.script, failure.name);
        check(failure.name);
        const bool red = expected[7 * 16 + 14] != pixel(255, 0, 0);
        evaluate(context, red ? "canvas.draw(g => g.pixel(14,7,0xff0000ff));" :
                                "canvas.draw(g => g.pixel(14,7));");
        expected[7 * 16 + 14] = red ? pixel(255, 0, 0) : ink;
        check("a fresh batch publishes after this rejection");
    }
    evaluate(context, "canvas.pixel(15,7);");
    expected[7 * 16 + 15] = ink;
    check("immediate drawing recovers with caller's ink");
    std::printf("PASS scoped drawing: six primitives, overlays, %zu rollbacks and recovery\n",
                std::size(failures));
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
    require(context.parse_js_cmd("if (console_token !== 17) throw Error('console global lost');") == 1,
            "commands share console globals");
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

    require(context.parse_js_cmd(R"JS(
        var title = "\u0141\u20ac\ud83d\ude42";
        layer.name = title;
        if (layer.name !== title) throw Error("layer name round trip");
        set_fps(29.5);
    )JS") == 1 && std::string(unsupported->name) == "\u0141\u20ac\U0001f642" &&
            context.fps.fps == 30, "UTF-8 layer name and rounded frame rate reach native state");
    require(context.parse_js_cmd(R"JS(layer.name = "\ud800";)JS") == 0 &&
            std::string(unsupported->name) == "\u0141\u20ac\U0001f642",
            "unpaired surrogate fails without changing the native name");
    for (const char *command : {"set_fps('30');", "set_fps(true);", "set_fps(NaN);",
                                 "set_fps(Infinity);", "set_fps(2147483648);",
                                 "set_fps(-2147483649);", "set_fps(0);"})
        require(context.parse_js_cmd(command) == 0 && context.fps.fps == 30, command);
    require(context.parse_js_cmd("set_fps(31);") == 1 && context.fps.fps == 31,
            "a valid host call recovers after conversion failures");
    std::puts("PASS entrypoints: independent globals, UTF-8 round trip, numeric conversions, error recovery");
}

void console_session() {
    FixtureDirectory directory;
    Context context;
    auto *parser = context.js;
    parser->with_owner([&] {
        auto *native_context = parser->global_context;
        JS::RootedObject native_global(native_context, parser->global_object);
        require(parser->runtime_count() == 1, "initial runtime is the native global");
        evaluate(context, "var native_token = 99;");

        require(context.parse_js_cmd("var token = 0;") == 1, "create console session");
        for (int i = 0; i < 20; ++i) {
            require(context.parse_js_cmd("token += 1;") == 1, "repeat a successful command");
            require(context.parse_js_cmd("var = ;") == 0, "repeat a syntax error");
            require(context.parse_js_cmd("token += 2; throw Error('deliberate failure');") == 0,
                    "repeat an uncaught exception");
            require(parser->runtime_count() == 2 && parser->runtimes.len() == 0,
                    "success and failure reuse one console runtime");
        }
        parser->gc();
        require(context.parse_js_cmd("if (token !== 60 || typeof native_token !== 'undefined')"
                                     "    throw Error('console state after errors');") == 1,
                "completed mutations survive failure and collection");

        require(context.parse_js_cmd(R"JS(
            var keep = new TriggerController();
            var replace = new KeyboardController();
            if (!register_controller(keep) || !register_controller(replace))
                throw Error('register earlier console listeners');
        )JS") == 1, "register two earlier console listeners");
        require(context.parse_js_cmd(R"JS(
            if (!rem_controller(replace)) throw Error('remove earlier controller');
            var abandoned = new KeyboardController();
            if (!register_controller(abandoned)) throw Error('register replacement');
            throw Error('discard replacement listener');
        )JS") == 0, "console errors after replacing an earlier controller");
        require(context.controllers.len() == 2 &&
                context.controllers.begin()->listeners.len() == 1 &&
                context.controllers.end()->listeners.len() == 0,
                "failure retires the new listener and preserves the earlier trigger listener");

        std::ofstream("helper.js") << "var included = 7;\n";
        std::ofstream("first.js") << R"JS(
            if (typeof token !== 'undefined') throw Error('console global leaked');
            var token = 31;
            include("helper.js");
            if (included !== 7) throw Error('include did not use show global');
            set_fps(token);
        )JS";
        std::ofstream("second.js") << R"JS(
            if (typeof token !== 'undefined' || typeof included !== 'undefined')
                throw Error('first show global leaked');
            var token = 32;
            var rejected = false;
            try { use("helper.js"); } catch (error) { rejected = true; }
            if (!rejected || typeof included !== 'undefined') throw Error('use failure changed');
            set_fps(token);
        )JS";
        char first[] = "first.js";
        require(context.open_script(first) == 1 && context.fps.fps == 31, "first isolated show");
        require(parser->open("second.js") == 1 && context.fps.fps == 32, "second isolated show");
        require(parser->runtime_count() == 4 && parser->runtimes.len() == 2,
                "include and use add no top-level runtimes");
        require(context.parse_js_cmd("if (token !== 60 || typeof included !== 'undefined')"
                                     "    throw Error('show globals leaked to console');") == 1,
                "shows leave console globals independent");

        require(context.parse_js_cmd("if (reset() !== true) throw Error('reset return');"
                                     "set_fps(token);") == 1 && context.fps.fps == 60,
                "reset waits for the active console command to return");
        require(parser->runtime_count() == 1 && parser->runtimes.len() == 0,
                "reset retires console and shows");
        require(parser->global_context == native_context && parser->global_object == native_global,
                "reset keeps the native aliases valid");
    });
    evaluate(context, "if (native_token !== 99) throw Error('native global reset');");
    require(context.parse_js_cmd("if (typeof token !== 'undefined') throw Error('stale console');"
                                 "var token = 10;") == 1,
            "next command starts a fresh console");

    std::ofstream("reset.js") << "reset(); set_fps(41);\n";
    require(parser->open("reset.js") == 1 && context.fps.fps == 41,
            "reset waits for the top-level file to return");
    require(parser->runtime_count() == 1 && parser->runtimes.len() == 0,
            "a file requesting reset is retired with the console");
    require(context.parse_js_cmd("if (typeof token !== 'undefined') throw Error('file reset lost');") == 1,
            "console recovers after a file resets the engine");
    context.reset();
    require(parser->runtime_count() == 1, "native reset retires the console");
    std::puts("PASS console session: bounded success/failure, file and include isolation, deferred reset");
}

void show_unload() {
    FixtureDirectory directory;
    Context context;
    context.poll_events = true;
    auto *screen = context.script_screen("soft");
    require(screen && screen->init(80, 60, 32) && context.add_screen(screen),
            "attach the shared show screen");
    auto *parser = context.js;
    require(context.parse_js_cmd("var console_token = 19; if (show_id() !== 0) throw 'console show id';"),
            "start the console independently");
    const auto baseline = parser->runtime_count();
    require(baseline == 2, "one native global and one console before loading shows");

    std::ofstream("same.js") << R"JS(
        var own = show_id();
        include("part.js");
        if (included !== own || !own) throw Error("show identity");
        var layer = new GeometryLayer(8, 6);
        layer.ownerOnly = own;
        layer.name = own + ":ready";
        if (!add_layer(layer)) throw Error("register show layer");
        if (typeof AudioJack === "function") {
            var audio = new AudioJack("freej-lifecycle-test:unused", 64, 48000);
            audio.add_output(layer);
        }
        var encoder = new VideoEncoder();
        if (!register_encoder(encoder)) throw Error("register show encoder");
        var trigger = new TriggerController(), count = 0;
        trigger.frame = function () {
            if (scandir(".").indexOf("./retire") >= 0) {
                if (!unload_show(own) || unload_show(own)) throw Error("self unload");
                layer.name = "finished";
            } else {
                layer.name = own + ":" + ++count;
            }
        };
        var skipped = new TriggerController();
        skipped.frame = function () {
            if (scandir(".").indexOf("./retire") >= 0) layer.name = "should be skipped";
        };
        if (!register_controller(trigger)) throw Error("register show callback");
    )JS";
    std::ofstream("part.js") << "var included = show_id();\n";

    auto first = parser->open_show("same.js");
    auto second = parser->open_show("same.js");
    require(first && second && first != second && parser->runtimes.len() == 2,
            "two loads of the same path have different identifiers");
    require(parser->runtime_count() == baseline + 2 && screen->layers.len() == 2 &&
            screen->encoders.len() == 2, "both shows own runtimes, layers and encoders");
    auto *second_layer = screen->layers.begin();
    auto *second_encoder = screen->encoders.begin()->next;
    context.cafudda(0);
    require(std::string(second_layer->name) == std::to_string(second) + ":1" &&
            std::string(screen->layers.end()->name) == std::to_string(first) + ":1",
            "both duplicate shows receive their first frame");

    auto *shared_trigger = context.controllers.begin();
    parser->with_owner([&] {
        auto *earlier_context = shared_trigger->jsenv;
        JS::RootedObject earlier_wrapper(shared_trigger->jsenv, shared_trigger->jsobj);
        std::ofstream("listener.js") << "var listener = new TriggerController();\n";
        auto recent = parser->open_show("listener.js");
        require(recent && shared_trigger->jsenv == earlier_context && shared_trigger->jsobj != earlier_wrapper &&
                parser->unload_show(recent) && shared_trigger->jsenv == earlier_context &&
                shared_trigger->jsobj == earlier_wrapper, "unload restores surviving native controller aliases");
    });

    require(parser->unload_show(first) && !parser->unload_show(first), "first unload and stale handle");
    require(parser->runtime_count() == 3 && parser->runtimes.len() == 1 &&
            screen->layers.len() == 1 && screen->encoders.len() == 1 &&
            screen->encoders.begin() == second_encoder && screen->layers.begin() == second_layer,
            "retire only the first duplicate's layer and encoder");
    context.cafudda(0);
    require(std::string(second_layer->name) == std::to_string(second) + ":2",
            "second duplicate continues to receive frames");

    std::ofstream("borrow.js") << R"JS(
        var screen = new Screen();
        var shared = screen.layers[0];
        if (typeof shared.ownerOnly !== 'undefined' || shared !== shared.next() ||
            shared !== screen.layers[0])
            throw Error("layer wrapper must be local and stable");
        var trigger = new TriggerController();
        trigger.frame = function () {
            if (shared.name === "finished" && shared.w === 8) shared.name = "borrower survived";
        };
        if (!register_controller(trigger)) throw Error("register borrow callback");
    )JS";
    const auto borrower = parser->open_show("borrow.js");
    require(borrower != 0, "load the show borrowing the second layer");
    std::ofstream("retire").close();
    context.cafudda(0);
    require(parser->runtimes.len() == 1 && !parser->unload_show(second) && screen->encoders.len() == 0,
            "self unload retires its realm and encoder after dispatch");
    require(screen->layers.len() == 1 && std::string(second_layer->name) == "borrower survived",
            "other show keeps the layer and receives the frame after self unload");
#ifdef WITH_AUDIO
    require(second_layer->audio && second_layer->audio->buffersize == 64,
            "the borrowed native layer keeps its audio collector alive");
#endif

    std::ofstream("failed.js") << R"JS(
        var layer = new GeometryLayer(8, 6);
        var encoder = new VideoEncoder();
        var trigger = new TriggerController();
        trigger.frame = function () { quit(); };
        if (add_layer(layer) && register_encoder(encoder) && register_controller(trigger))
            throw Error("deliberate show failure");
    )JS";
    require(parser->open_show("failed.js") == 0 && parser->open_show("missing.js") == 0,
            "failed loads provide no show identity");
    require(parser->runtime_count() == 3 && parser->runtimes.len() == 1 &&
            screen->layers.len() == 1 && screen->encoders.len() == 0,
            "failed show retires its layer and encoder");
    context.cafudda(0);
    require(!context.quit, "failed show's callback never runs");

    require(parser->unload_show(borrower) && screen->layers.len() == 0 &&
            parser->runtime_count() == baseline, "last borrower releases the layer");
    require(context.parse_js_cmd("if (console_token !== 19) throw Error('console was retired');"),
            "unloading shows preserves the console");
    std::filesystem::remove("retire");
    auto reset_show = parser->open_show("same.js");
    require(reset_show && reset_show != first && reset_show != second && reset_show != borrower,
            "new load does not reuse any stale identity");
    context.reset();
    require(!parser->unload_show(reset_show) && parser->runtimes.len() == 0 &&
            parser->runtime_count() == 1, "reset invalidates the last handle");
    std::puts("PASS show unload: duplicate ids, shared layer, callbacks, encoders, failed load, reset");
}

void show_reload() {
    FixtureDirectory directory;
    Context context;
    auto *screen = attach_screen(context);
    auto *parser = context.js;
    require(context.parse_js_cmd("var console_token = 27;"), "start the reload console");

    const auto write_scene = [](const char *name, const std::array<unsigned char, 4> &bgra,
                                int x, int y) {
        const unsigned char header[] = {0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,0x28};
        const std::string source(name);
        std::ofstream image(source + ".tga", std::ios::binary);
        image.write(reinterpret_cast<const char *>(header), sizeof header);
        image.write(reinterpret_cast<const char *>(bgra.data()), bgra.size());
        std::ofstream script(source + ".js");
        script << "var image = new ImageLayer(); image.open('" << source << ".tga');"
               << "image.set_position(" << x << "," << y << ");"
               << "if (!add_layer(image)) throw Error('register reload layer');"
               << "var osc = new OscController('0'), calls = 0;"
               << "osc.packet = function (code) {"
               << "  if (code === 2) quit(); image.name = '" << source << "-' + ++calls;"
               << "  return true;"
               << "}; osc.add_method('/reload', 'i', 'packet');"
               << "if (!register_controller(osc)) throw Error('register reload receiver');";
    };
    const auto publish = [](Layer *layer) {
        auto *image = dynamic_cast<ImageLayer *>(layer);
        require(image != nullptr, "decoded reload image");
        freej_engine::WorkerAccess::drain(*image);
        image->buffer = image->feed();
        require(image->buffer != nullptr, "publish reload image");
    };
    const auto enqueue = [](OscController *receiver, int code) {
        require(receiver != nullptr, "locate reload OSC receiver");
        lo_arg argument{};
        argument.i = code;
        lo_arg *args[] = {&argument};
        // The socket fixture covers liblo delivery. Feed the registered
        // handler here to admit the packet before advancing the frame.
        require(osc_command_handler("/reload", "i", args, 1, nullptr, receiver) == 0,
                "admit reload OSC packet");
    };

    write_scene("survivor", {0x10,0x20,0x30,0xff}, 0, 0);
    write_scene("transient", {0x40,0x50,0x60,0xff}, 1, 1);
    const auto survivor = parser->open_show("survivor.js");
    require(survivor != 0, "load survivor show");
    auto *survivor_layer = screen->layers.begin();
    auto *survivor_receiver = dynamic_cast<OscController *>(context.controllers.begin());
    publish(survivor_layer);
    const auto survivor_count = parser->runtime_count();
    require(survivor_count == 3 && parser->runtimes.len() == 1, "legacy, console and survivor");
    std::array<uint32_t, 20> survivor_frame{};
    survivor_frame[0] = pixel(0x30, 0x20, 0x10);
    auto combined_frame = survivor_frame;
    combined_frame[6] = pixel(0x60, 0x50, 0x40);
    const auto frame = [&] {
        auto *pixels = static_cast<uint32_t *>(screen->get_surface());
        // The memory viewport leaves its backing buffer to the caller.
        std::fill_n(pixels, survivor_frame.size(), 0);
        context.cafudda(0);
        return pixels;
    };

    constexpr int cycles = 20;
    for (int cycle = 1; cycle <= cycles; ++cycle) {
        const auto transient = parser->open_show("transient.js");
        require(transient != 0 && parser->runtime_count() == survivor_count + 1,
                "transient adds exactly one runtime");
        auto *transient_layer = screen->layers.begin();
        auto *transient_receiver = dynamic_cast<OscController *>(context.controllers.end());
        publish(transient_layer);
        enqueue(transient_receiver, 1);
        const auto *pixels = frame();
        require(std::equal(combined_frame.begin(), combined_frame.end(), pixels) &&
                std::string(transient_layer->name) == "transient-1", "active show pixels and callback");

        enqueue(transient_receiver, 2);
        require(parser->unload_show(transient) && !parser->unload_show(transient) &&
                parser->runtime_count() == survivor_count, "retire one runtime on each reload");
        enqueue(survivor_receiver, 1);
        pixels = frame();
        require(!context.quit && context.controllers.len() == 1 && screen->layers.len() == 1 &&
                std::equal(survivor_frame.begin(), survivor_frame.end(), pixels) &&
                std::string(survivor_layer->name) == "survivor-" + std::to_string(cycle),
                "only survivor pixels and callbacks after retirement");
    }

    require(parser->unload_show(survivor) && parser->runtime_count() == 2 &&
            context.controllers.len() == 0 && screen->layers.len() == 0,
            "release survivor resources while console remains");
    require(context.parse_js_cmd("if (console_token !== 27) throw Error('lost console');"),
            "preserve console through reloads");
    context.reset();
    require(parser->runtime_count() == 1, "reset returns to compatibility runtime only");
    std::printf("PASS reload: %d cycles, %d active and %d survivor callbacks, 0 retired, "
                "%d exact frames, runtime count 3/4/3 per cycle\n", cycles, cycles, cycles, 2 * cycles);
}

void show_recovery_order(bool create_a_first, bool destroy_a_first) {
    std::unique_ptr<Context> a, b;
    (create_a_first ? a : b) = std::make_unique<Context>();
    (create_a_first ? b : a) = std::make_unique<Context>();
    require(a->parse_js_cmd("var owner_token = 'a';") &&
            b->parse_js_cmd("var owner_token = 'b';"), "initialize both owner consoles");
    const auto peer_show = b->js->open_show("peer.js");
    require(peer_show != 0, "load the peer callback");
    ShowId previous = 0;
    for (int cycle = 0; cycle < 3; ++cycle) {
        auto *screen = attach_screen(*a);
        std::filesystem::remove("retry.js");
        require(a->js->open_show("nested.js") == 0 && a->fps.fps == 43,
                "nested failure reaches the deliberate top-level failure");
        require(a->js->runtime_count() == 2 && a->js->runtimes.len() == 0 &&
                screen->layers.len() == 0, "failed nested show releases its realm and layer");
        a->cafudda(0);
        require(!a->quit, "failed nested show callback cannot run");
        b->cafudda(0);
        require(b->fps.fps == 71 + cycle && b->js->runtime_count() == 3,
                "peer callback survives the other owner's failure");

        std::ofstream("retry.js") << "var retry_id = show_id();\n";
        const auto retried = a->js->open_show("nested.js");
        require(retried > previous && a->js->runtime_count() == 3 &&
                a->js->runtimes.len() == 1 && screen->layers.len() == 1,
                "retry of the same top-level file admits one fresh show");
        previous = retried;
        require(!b->js->unload_show(retried) && !a->js->unload_show(peer_show),
                "owners cannot retire each other's live shows");
        a->cafudda(0);
        require(a->fps.fps == 58 && !a->quit && b->fps.fps == 71 + cycle,
                "the retry gets its own callback and only its owner changes");
        require(a->js->unload_show(retried) && !a->js->unload_show(retried) &&
                a->js->runtime_count() == 2 && screen->layers.len() == 0,
                "retry unload returns to the console and native realm");
        require(a->parse_js_cmd("if (owner_token !== 'a' || typeof trace !== 'undefined')"
                                "    throw Error('nested show changed console');"),
                "nested includes stay out of the console");
        a->reset();
        require(a->js->runtime_count() == 1 && a->js->runtimes.len() == 0 &&
                a->parse_js_cmd("if (typeof owner_token !== 'undefined') throw Error('stale console');"
                                "var owner_token = 'a';"),
                "each reset begins with a fresh console");
        require(b->parse_js_cmd("if (owner_token !== 'b') throw Error('peer console changed');"),
                "the peer console survives the other owner's reset");
    }

    attach_screen(*a);
    const auto last_a_show = a->js->open_show("nested.js");
    require(last_a_show > previous, "load A again before peer teardown");
    if (destroy_a_first) {
        a.reset();
        b->cafudda(0);
        require(b->fps.fps == 74 && b->js->unload_show(peer_show),
                "B dispatches and unloads after A is destroyed");
    } else {
        b.reset();
        a->fps.set(25);
        a->cafudda(0);
        require(a->fps.fps == 58 && a->js->unload_show(last_a_show),
                "A dispatches and unloads after B is destroyed");
    }
}

void show_recovery() {
    FixtureDirectory directory;
    std::ofstream("peer.js") << R"JS(
        var peer = new TriggerController(), count = 0;
        peer.frame = function () { set_fps(70 + ++count); };
        if (!register_controller(peer)) throw Error("register peer");
    )JS";
    std::ofstream("syntax.js") << "var = ;\n";
    std::ofstream("leaf.js") << R"JS(
        trace += "L";
        if (show_id() !== own) throw Error("leaf lost its show ID");
        include("syntax.js");
        trace += "S";
        include("retry.js");
        trace += "R";
        throw Error("deliberate included exception");
        trace += "unreachable";
    )JS";
    std::ofstream("middle.js") << R"JS(
        trace += "M";
        include("leaf.js");
        trace += "l";
    )JS";
    std::ofstream("nested.js") << R"JS(
        var own = show_id(), trace = "";
        var layer = new GeometryLayer(8, 6);
        if (!add_layer(layer)) throw Error("register nested layer");
        var trigger = new TriggerController();
        trigger.frame = function () { quit(); };
        if (!register_controller(trigger)) throw Error("register nested listener");
        include("middle.js");
        if (!own || trace !== "MLSRl") throw Error("nested include did not resume");
        if (typeof retry_id === "undefined") {
            set_fps(43);
            throw Error("deliberate top-level failure without retry file");
        }
        if (retry_id !== own) throw Error("retry file lost the show ID");
        trigger.frame = function () { set_fps(58); };
    )JS";
    for (const bool create_a_first : {true, false})
        for (const bool destroy_a_first : {true, false})
            show_recovery_order(create_a_first, destroy_a_first);
    std::puts("PASS show recovery: 4 owner orders, 12 failed shows and retries, unload/reset, peer survives");
}

void dispatch_removal() {
    Context context;
    require(context.parse_js_cmd(R"JS(
        var trigger = new TriggerController(), trace = [];
        var receiver = new OscController("0");
        receiver.packet = function (code) { trace.push("osc:" + code); return true; };
        receiver.add_method("/removal", "i", "packet");
        trigger.frame = function () {
            trace.push("trigger");
            if (trace.length === 3) {
                if (!rem_controller(receiver) || rem_controller(receiver))
                    throw Error("remove the queued receiver exactly once");
                trace.push("removed");
                throw Error("deliberate exception after removal");
            }
        };
        if (!register_controller(trigger) || !register_controller(receiver))
            throw Error("register ordered dispatch fixtures");
    )JS"), "register trigger before OSC receiver");
    require(context.controllers.len() == 2, "both dispatch fixtures are admitted");
    auto *receiver = dynamic_cast<OscController *>(context.controllers.end());
    require(receiver != nullptr, "OSC receiver follows trigger in the poll");
    lo_arg argument{};
    argument.i = 17;
    lo_arg *args[] = {&argument};
    require(osc_command_handler("/removal", "i", args, 1, nullptr, receiver) == 0,
            "admit a packet to the original receiver");
    context.cafudda(0);
    require(context.parse_js_cmd("if (trace.join(',') !== 'trigger,osc:17') throw Error('initial poll');"),
            "the original receiver dispatches after the trigger before removal");
    argument.i = 29;
    require(osc_command_handler("/removal", "i", args, 1, nullptr, receiver) == 0,
            "admit packet before the removal poll");
    context.cafudda(0);
    require(context.parse_js_cmd("if (trace.join(',') !== 'trigger,osc:17,trigger,removed')"
                                 "    throw Error('removed OSC callback ran');"),
            "remove an already-queued receiver from the current poll");
    require(context.controllers.len() == 1, "the receiver left the controller registry");

    require(context.parse_js_cmd(R"JS(
        var replacement = new OscController("0");
        replacement.packet = function (code) { trace.push("replacement:" + code); return true; };
        replacement.add_method("/removal", "i", "packet");
        if (!register_controller(replacement)) throw Error("register replacement receiver");
    )JS"), "reuse the callback route after the removal and exception");
    auto *replacement = dynamic_cast<OscController *>(context.controllers.end());
    argument.i = 31;
    require(replacement && osc_command_handler("/removal", "i", args, 1, nullptr, replacement) == 0,
            "admit a packet to the replacement");
    context.cafudda(0);
    require(context.parse_js_cmd("if (trace.join(',') !== 'trigger,osc:17,trigger,removed,trigger,replacement:31')"
                                 "    throw Error('replacement dispatch order');"),
            "the trigger retries and the replacement receives only its own packet");
    FixtureDirectory directory;
    std::ofstream("receiver.js") << R"JS(
        const receiver = new OscController("0");
        receiver.packet = function (code) { set_fps(code); return true; };
        receiver.add_method("/retire", "i", "packet");
        if (!register_controller(receiver)) throw Error("register show receiver");
    )JS";
    const auto show = context.js->open_show("receiver.js");
    auto *retired = dynamic_cast<OscController *>(context.controllers.end());
    require(show && retired && retired != replacement, "register a show-owned receiver");
    argument.i = 73;
    require(osc_command_handler("/retire", "i", args, 1, nullptr, retired) == 0,
            "admit a packet before unloading the owning show");
    require(context.js->unload_show(show) && context.controllers.len() == 2,
            "retire the receiver with its packet pending");
    const auto rate = context.fps.fps;
    context.cafudda(0);
    require(context.fps.fps == rate && rate != 73,
            "the retired show's pending packet did not affect the survivor");
    std::puts("PASS dispatch removal: queued receiver skipped, callback retried, replacement dispatched");
}

void effect_lifecycle() {
    FixtureDirectory directory;
    Context context;
#ifdef FREEJ_FREI0R_BUNDLED
    const char *source_name = "onecol0r";
    const char *filter_name = "Invert0r";
    const std::array<unsigned char, 3> input_bytes{63, 127, 255};
    const std::array<unsigned char, 3> output_bytes{192, 128, 0};
#else
    const char *source_name = "Clock source";
    const char *filter_name = "Clock filter";
    const std::array<unsigned char, 3> input_bytes{0x12, 0x34, 0x56};
    const std::array<unsigned char, 3> output_bytes{0xed, 0x34, 0x56};
#endif
    auto *source = context.generators.search(source_name);
    auto *filter = context.filters.search(filter_name);
    require(source && filter, "discover the profile's frei0r source and filter");
    std::ofstream("effect-show.js")
        << "var layer = new GeneratorLayer(8, 6, '" << source_name << "');"
        << "var effect = new Filter('" << filter_name << "');"
        << "layer.add_filter(effect);"
        << "if (!add_layer(layer)) throw Error('register generator layer');";

    const auto check_effect = [&](Layer *layer) {
        auto *generator = dynamic_cast<GeneratorLayer *>(layer);
        require(generator && generator->generator && generator->generator->proto == source &&
                generator->filters.len() == 1 && generator->filters.begin()->proto == filter,
                "JS show uses the profile's source and filter instances");
#ifdef FREEJ_FREI0R_BUNDLED
        double color[] = {1.0, 0.5, 0.25};
        auto *parameter = generator->parameters->pick(1);
        require(parameter && parameter->set(color) && generator->set_parameter(1),
                "set the built-in generator's reference color");
#endif
        auto *frame = generator->generator->process(0.125, nullptr);
        require(frame != nullptr, "frei0r source produced a frame");
        // Pixel one is altered by the dynamic fixture and the built-in inversion.
        auto *input = reinterpret_cast<const unsigned char *>(frame + 1);
        require(std::equal(input_bytes.begin(), input_bytes.end(), input), "source pixel before filter");
        const auto alpha = input[3];
        auto *output = generator->filters.begin()->process(0.125, frame);
        require(output != nullptr, "frei0r filter produced a frame");
        auto *pixel = reinterpret_cast<const unsigned char *>(output + 1);
        require(std::equal(output_bytes.begin(), output_bytes.end(), pixel) && pixel[3] == alpha,
                "filtered pixel and preserved alpha");
    };

    auto *parser = context.js;
    for (int cycle = 0; cycle < 3; ++cycle) {
        auto *screen = attach_screen(context);
        const auto first = parser->open_show("effect-show.js");
        const auto second = parser->open_show("effect-show.js");
        require(first && second > first && screen->layers.len() == 2, "load both effect shows");
        auto *survivor = screen->layers.begin();
        check_effect(screen->layers.end());
        check_effect(survivor);
        require(parser->unload_show(first) && screen->layers.len() == 1 &&
                screen->layers.begin() == survivor && parser->runtime_count() == 2,
                "unload only the selected source and filter");
        check_effect(survivor);
        context.reset();
        require(!parser->unload_show(second) && parser->runtime_count() == 1,
                "reset releases the surviving show");
    }
    std::puts("PASS effect lifecycle: 3 cycles, 9 exact source/filter pixels, survivor renders after unload");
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

    require(a->parse_js_cmd("var survivor_token = 99;"), "set owner A console global");
    require(b->parse_js_cmd("if (typeof survivor_token !== 'undefined') throw Error('peer console');"
                            "var survivor_token = 47;"), "start the independent surviving console");
    a.reset();
    require(b->parse_js_cmd("set_fps(55); if (survivor_token !== 47 || strstr('ok', '') !== 1)"
                            "    throw Error('survivor state');"),
            "owner B console still works after owner A teardown");
    require(b->fps.fps == 55, "surviving owner changed its own rate");
}

void ownership() {
    FixtureDirectory directory;
    std::ofstream("ownership-\u0141\u6771\U0001F680.js") << "var owner_marker = 'loaded';\n";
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

    // The failed console command registered a listener before evaluation failed.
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
    check_detached_layer_prototype(*a, layer_a);
    require(layer_a->filters.begin()->proto == effect_a.get() && layer_b->filters.begin()->proto == effect_b.get(),
            "filter instances use their own engine registry");
    require(a->controllers.len() == 1 && b->controllers.len() == 1 &&
            a->controllers.begin() != b->controllers.begin() &&
            a->controllers.begin()->listeners.len() == 2 && b->controllers.begin()->listeners.len() == 2,
            "shared trigger has exactly two live listeners per engine");

    a->cafudda(0);
    require(!a->quit && a->fps.fps == 72 && b->fps.fps == 25 &&
            std::string(layer_a->name) == "Aab" && std::string(layer_b->name) == "B\u0141",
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
        require(address && lo_send(address.get(), "/owner", "s", "\u6771\U0001F680") > 0,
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

void show_collection() {
    FixtureDirectory directory;
    Context context;
    context.poll_events = true;
    auto *screen = attach_screen(context);
    auto *parser = context.js;
    require(context.parse_js_cmd(R"JS(
        var consoleCount = 40;
        var survivor = new TriggerController();
        survivor.frame = function () { set_fps(++consoleCount); };
        if (!register_controller(survivor)) throw Error("register console listener");
    )JS") == 1, "register a surviving console callback");
    auto *controller = context.controllers.begin();
    require(controller && controller->listeners.len() == 1, "one console listener");
    auto *survivor = controller->listeners.begin();

    std::ofstream("collect.js") << R"JS(
        (function () {
            var layer = new GeometryLayer(8, 6);
            layer.wrapperToken = "owned";
            if (!add_layer(layer)) throw Error("register show layer");
            var trigger = new TriggerController();
            trigger.receiverCount = 0;
            trigger.frame = function onFrame() {
                var current = new Screen().layers[0];
                if (this.frame !== onFrame || current.wrapperToken !== "owned" ||
                    current !== new Screen().layers[0] || current.w !== 8)
                    throw Error("callback receiver or owned layer wrapper changed");
                current.name = "collected:" + ++this.receiverCount;
            };
            if (!register_controller(trigger)) throw Error("register show listener");
            layer = trigger = null;
        }());
    )JS";
    const auto show = parser->open_show("collect.js");
    require(show && parser->runtime_count() == 3 && controller->listeners.len() == 2 &&
            screen->layers.len() == 1, "show owns one execution, one listener and one layer");
    context.js->with_owner([&] { collect_script_objects(*controller->listeners.end()); });
    context.cafudda(0);
    require(std::string(screen->layers.begin()->name) == "collected:1" && context.fps.fps == 41,
            "registered callback and receiver state survive the first forced collection");
    context.js->with_owner([&] { collect_script_objects(*controller->listeners.end()); });
    context.cafudda(0);
    require(std::string(screen->layers.begin()->name) == "collected:2" && context.fps.fps == 42,
            "the same callback and owned wrapper retain their state through a second collection");

    require(parser->unload_show(show) && parser->runtime_count() == 2 &&
            controller->listeners.len() == 1 && controller->listeners.begin() == survivor &&
            screen->layers.len() == 0, "retire the show listener and layer while keeping the console");
    context.js->with_owner([&] { collect_script_objects(*survivor); });
    context.cafudda(0);
    require(context.fps.fps == 43 &&
            context.parse_js_cmd("if (consoleCount !== 43) throw Error('survivor changed');") == 1,
            "only the surviving listener dispatches after the show is retired");
    std::puts("PASS show collection: forced=3 dispatches=2 retired_bindings=1 survivor_dispatches=3");
}

void scheduling() {
    FixtureDirectory directory;
    Context context;
    context.poll_events = true;
    auto *screen = context.script_screen("soft");
    require(screen && screen->init(80, 60, 32) && context.add_screen(screen), "attach scheduling screen");
    std::ofstream("inner.js") << R"JS(
        const view = new Screen("soft").layers[0];
        view.name += "i";
        Promise.resolve().then(() => { view.name += "j"; });
    )JS";
    require(context.parse_js_cmd(R"JS(
        const layer = new GeometryLayer(8, 6);
        add_layer(layer);
        layer.name = "a";
        if (!open_show("inner.js") || layer.name !== "ai") throw Error("nested job ran too early");
        layer.name += "b";
    )JS") == 1, "return to console before inner-show job");
    auto *layer = screen->layers.begin();
    require(layer && std::string(layer->name) == "aibj", "run the job on outer evaluation return");

    std::ofstream("retire.js") << "const v = new Screen('soft').layers[0];"
                                 "Promise.resolve().then(() => { v.name += 'x'; });";
    std::ofstream("survive.js") << "const v = new Screen('soft').layers[0];"
                                  "Promise.resolve().then(() => { v.name += 's'; });";
    require(context.parse_js_cmd("const retiring = open_show('retire.js');"
                                 "if (!open_show('survive.js') || !unload_show(retiring)) throw Error('retire');") == 1 &&
            std::string(layer->name) == "aibjs", "retired job dropped and peer job dispatched");

    require(context.parse_js_cmd(R"JS(
        layer.name = "";
        const trigger = new TriggerController();
        let frames = 0;
        function chain(i) {
            layer.name += String(i);
            if (i < 6) Promise.resolve().then(() => chain(i + 1));
        }
        trigger.frame = function () {
            layer.name += "F";
            if (++frames === 1) {
                Promise.resolve().then(() => chain(1));
                Promise.resolve().then(() => { layer.name += "0"; });
            }
        };
        if (!register_controller(trigger)) throw Error("register scheduling trigger");
    )JS") == 1, "install frame workload");
    for (const char *trace : {"F10", "F10F23", "F10F23F45", "F10F23F45F6"}) {
        context.cafudda(0);
        require(std::string(layer->name) == trace, "frame tick and bounded FIFO batch order");
    }
    std::puts("PASS scheduling: nested return, retired job, 7 jobs over 4 frames in FIFO order");
}

class FrameObserver final : public Controller {
public:
    std::promise<pthread_t> first_poll;
    unsigned polls = 0;
    int dispatch() override { return 0; }
    int poll() override {
        if (++polls == 1) first_poll.set_value(pthread_self());
        return 1;
    }
};

void threaded_loop(bool window) {
    Context context;
    if (window) {
        auto *screen = context.script_screen("sdl");
        require(screen && screen->init(80, 60, 32) && context.add_screen(screen), "open SDL viewport on caller");
    }
    auto observer = std::make_unique<FrameObserver>();
    auto frame_thread = observer->first_poll.get_future();
    auto *capture = observer.get();
    require(context.register_controller(observer.get()), "register native frame observer");
    observer.release();
    require(context.parse_js_cmd(R"JS(
        var token = 30;
        var dispatch = new TriggerController();
        dispatch.frame = function () {
            set_fps(++token);
            if (token === 32) quit();
            return true;
        };
        if (!register_controller(dispatch)) throw Error('register');
    )JS") == 1, "preload threaded callback");
    context.start_threaded();
    if (frame_thread.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
        std::_Exit(3);
    const auto worker = frame_thread.get();
    if (pthread_equal(pthread_self(), worker)) std::_Exit(4);
    if (window)
        require(context.parse_js_cmd("if (token < 31 || token > 32) throw Error('frame order');") == 1,
                "synchronous main caller services a pending native presentation");
    // CTest bounds the join. The main caller services window presentations.
    context.join_threaded();
    require(capture->polls == 2 && context.fps.fps == 32, "two ordered threaded callbacks");
    require(context.parse_js_cmd("if (token !== 32) throw Error('state'); set_fps(++token);")
            && context.fps.fps == 33, "caller resumes the preloaded console");
}

void threaded_frames() {
    // Capture the synchronous nested frame before the asynchronous frame loop.
    {
        Context context;
        auto observer = std::make_unique<FrameObserver>();
        auto frame_thread = observer->first_poll.get_future();
        require(context.register_controller(observer.get()), "register nested host observer");
        observer.release();
        const auto caller = std::this_thread::get_id();
        context.js->with_owner([&] {
            require(std::this_thread::get_id() != caller, "JS uses a persistent owner");
            require(context.parse_js_cmd("run(0);") == 1, "nested host frame");
        });
        require(frame_thread.wait_for(std::chrono::seconds(1)) == std::future_status::ready &&
                pthread_equal(pthread_self(), frame_thread.get()),
                "nested frame polls on the original host caller");
    }
    threaded_loop(false);
    threaded_loop(true);
    {
        Context context;
        auto observer = std::make_unique<FrameObserver>();
        auto entered = observer->first_poll.get_future();
        require(context.register_controller(observer.get()), "register shutdown observer");
        observer.release();
        context.start_threaded();
        require(entered.wait_for(std::chrono::seconds(3)) == std::future_status::ready,
                "worker started before Context teardown");
    }
    std::puts("PASS threaded frames: host reentry, software and SDL dispatch, joined shutdown");
}

void running_stop(bool worker_evaluates) {
    Context target, peer;
    require(target.parse_js_cmd(R"JS(
        var token = 30;
        if (!register_controller(new TriggerController())) throw Error("register console listener");
    )JS") == 1 && peer.parse_js_cmd("var token = 70; set_fps(token);") == 1,
            "initialize independent consoles");
    auto *controller = target.controllers.begin();
    require(controller && controller->listeners.len() == 1, "find the target console listener");
    target.js->with_owner([&] { define_stop_gate(*controller->listeners.begin()); });

    ScriptStopGate gate;
    gate.peer = &peer;
    auto entered = gate.entered.get_future();
    target.js->with_owner([&] {
        require(target.js->global_context == peer.js->global_context && JsParser::physical_context_count() == 1,
                "both parsers share one physical script-thread context");
    });
    bool running = false;
    int result = -1;
    auto stop = [&] {
        running = entered.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
        if (running) target.js->stop();
        gate.release.set_value();
    };
    auto evaluate = [&] {
        result = target.parse_js_cmd(R"JS(
            token = 31;
            waitForNativeStop();
            for (var turn = 0; turn < 100000; ++turn) {}
            token = 32;
        )JS");
    };
    script_stop_gate = &gate;
    if (worker_evaluates) {
        std::thread worker(evaluate);
        stop();
        worker.join();
    } else {
        std::thread worker(stop);
        evaluate();
        worker.join();
    }
    script_stop_gate = nullptr;

    require(running && gate.resumed, "native stop was issued while the target script was running");
    require(result == 0 && target.js->runtime_count() == 2, "stop aborts the active console command");
    require(target.parse_js_cmd("if (token !== 31) throw Error('command passed stop'); set_fps(++token);") == 1 &&
            target.fps.fps == 32, "the interrupted console keeps completed state and accepts commands");
    require(gate.nested_peer_ran && peer.fps.fps == 71 && peer.js->runtime_count() == 2 &&
            peer.parse_js_cmd("if (token !== 71) throw Error('peer changed'); set_fps(++token);") == 1 &&
            peer.fps.fps == 72, "the nested peer and subsequent peer evaluation survive the targeted stop");
    std::puts("PASS running stop: entered=1 released=1 joined=1 aborted=1 resumed=1 peer_preserved=1");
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
        if (argc == 4 && std::string(argv[1]) == "blender-js-show") {
            blender_js_show(argv[2],argv[3]);
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "pdf-js-show") {
            pdf_js_show();
            return EXIT_SUCCESS;
        }
#ifdef WITH_AUDIO
        if (argc == 2 && std::string(argv[1]) == "beat-lifecycle") {
            check_beat_lifecycle();
            return EXIT_SUCCESS;
        }
        if (argc == 3 && std::string(argv[1]) == "beat-events") {
            beat_events(argv[2]);
            return EXIT_SUCCESS;
        }
#endif
#ifdef WITH_LUNASVG
        if (argc == 2 && std::string(argv[1]) == "svg-js-lifetime") {
            svg_js_lifetime();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "svg-js-animation") {
            svg_js_animation();
            return EXIT_SUCCESS;
        }
#endif
        if (argc == 2 && std::string(argv[1]) == "entrypoints") {
            entrypoints();
            console_session();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "show-unload") {
            show_unload();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "show-reload") {
            show_reload();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "show-recovery") {
            show_recovery();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "dispatch-removal") {
            dispatch_removal();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "effect-lifecycle") {
            effect_lifecycle();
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
        if (argc == 2 && std::string(argv[1]) == "show-collection") {
            show_collection();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "scheduling") {
            scheduling();
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "threaded-frames") {
            threaded_frames();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "running-stop") {
            running_stop(false);
            running_stop(true);
            return EXIT_SUCCESS;
        }
        if (argc == 3 && std::string(argv[1]) == "layer-formats") {
            layer_formats(argv[2]);
            return EXIT_SUCCESS;
        }
#ifdef WITH_CAIRO
        if (argc == 2 && std::string(argv[1]) == "vector-path") {
            vector_path_scene();
            return EXIT_SUCCESS;
        }
        if (argc == 2 && std::string(argv[1]) == "vector-atomic") {
            vector_atomic_scene();
            return EXIT_SUCCESS;
        }
#endif
        if (argc == 2 && std::string(argv[1]) == "scene") {
            scene();
            contour_scene();
            large_contour_scene();
            path_scene();
            drawing_scene();
            return EXIT_SUCCESS;
        }
        if (argc == 3 && std::string(argv[1]) == "scroller")
            return scroller(argv[2]);
        if (argc == 4 && std::string(argv[1]) == "sample-frame") {
            sample_script_frame(argv[2], argv[3]);
            return EXIT_SUCCESS;
        }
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
