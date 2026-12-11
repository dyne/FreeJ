#include <context.h>
#include <callbacks_js.h>
#include <jsparser.h>
#include <jsparser_data.h>
#include <sdl_screen.h>
#include <pdf_layer.h>
#include "frame_storage.h"
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/GCAPI.h>
#include <js/SourceText.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
void evaluate(Context &context, const std::string &source) {
    context.js->with_owner([&] {
        auto *cx = context.js->global_context;
        JsRealmScope realm(*context.js->global_runtime);
        JS::CompileOptions options(cx);
        options.setFileAndLine("PDF show contract", 1);
        JS::SourceText<mozilla::Utf8Unit> text;
        JS::RootedValue result(cx);
        const bool ok = text.init(cx, source.data(), source.size(), JS::SourceOwnership::Borrowed) &&
                        JS::Evaluate(cx, options, text, &result);
        if (!ok) js_report_exception(cx);
        require(ok, "PDF show script failed");
    });
}
void collect(Context &context) {
    context.js->with_owner([&] {
        auto *cx = context.js->global_context;
        JsRealmScope realm(*context.js->global_runtime);
        JS::PrepareForFullGC(cx);
        JS::NonIncrementalGC(cx, JS::GCOptions::Shrink, JS::GCReason::API);
    });
}
#ifdef WITH_PDF
template<class Predicate> void until(Predicate predicate, const char *why) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!predicate()) {
        require(std::chrono::steady_clock::now() < end, why);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
PDFLayer *pdf_named(ViewPort &screen, const char *name) {
    for (Layer *layer = screen.layers.begin(); layer; layer = static_cast<Layer *>(layer->next))
        if (std::string_view(layer->get_name()) == name) return dynamic_cast<PDFLayer *>(layer);
    return nullptr;
}
#endif
}

void pdf_js_show() {
    Context context;
    require(context.js != nullptr, "native script interpreter missing");
#ifdef WITH_PDF
    auto screen = std::make_unique<SdlScreen>();
    require(screen->init(128, 48, 32) && context.add_screen(screen.get()), "attach headless SDL screen");
    auto *viewport = screen.release(); // Context owns registered screens.
    context.poll_events = true;
    context.fps.set(1000);
    std::ifstream input("js-show.js");
    require(bool(input), "open actual JS show fixture");
    evaluate(context, std::string(std::istreambuf_iterator<char>{input}, {}));
    auto *deck = pdf_named(*viewport, "pdf-primary");
    auto *other = pdf_named(*viewport, "pdf-secondary");
    require(deck && other && viewport->layers.len() == 3, "two PDF sources and ordinary background");
    until([&] {
        { std::lock_guard<Layer> lock(*other); if (other->geo.x != 64) return false; }
        for (auto *layer = viewport->layers.begin(); layer; layer = static_cast<Layer *>(layer->next))
            if (!freej_engine::FrameAccess::layer(*layer)) return false;
        return true;
    }, "normal workers failed to apply positions and publish initial frames");
    // Export/replay hosts may stop the independent producers. Exact page
    // selection must itself publish through the ordinary Layer frame store.
    evaluate(context, "deck.stop(); other.stop(); background.stop();"
                      "deck.activate(); other.activate(); background.activate();");
    collect(context);
    std::vector<std::vector<std::uint32_t>> frames;
    for (int time : {0, 1, 2, 2, 1, 0}) {
        evaluate(context, "elapsedSeconds = " + std::to_string(time));
        context.cafudda(0);
        require(deck->readyPage() == (time == 1 ? 2 : 1) && other->readyPage() == (time == 1 ? 6 : 1),
                "engine callback did not select exact pages");
        const auto *pixels = static_cast<const std::uint32_t *>(viewport->get_surface());
        require(pixels[24 * 128 + 32] == (time == 1 ? 0xff0000ff : 0xffff0000),
                "same frame composition used a previous PDF publication");
        require(pixels[24 * 128 + 96] == 0xffffffff && pixels[0] == 0xff286cb0,
                "second independent deck or transparent padding over background differs");
        frames.emplace_back(pixels, pixels + 128 * 48);
    }
    evaluate(context, "verifyReplay(); deck.page = 2; check(deck.page === 2, 'live page request');");
    until([&] { return deck->readyPage() == 2; }, "live request never finished");
    evaluate(context, "check(deck.setPageSync(1) && other.readyPage === 1, 'independent live source');");
    require(frames[0] == frames[5] && frames[1] == frames[4] && frames[2] == frames[3] &&
            frames[0] == frames[2] && frames[0] != frames[1], "frame bytes differ on deterministic replay");
    // Native show ownership must close and join a page worker at realm unload.
    const auto baseline = context.js->runtime_count();
    const auto show = context.js->open_show("js-pending-show.js");
    require(show && context.js->runtime_count() == baseline + 1, "load pending-render show realm");
    auto *retiring = pdf_named(*viewport, "pdf-retiring");
    require(retiring && retiring->requestedPage() == 3, "actual cold render request was issued");
    collect(context);
    require(context.js->unload_show(show) && context.js->runtime_count() == baseline &&
            viewport->layers.len() == 3 && !pdf_named(*viewport, "pdf-retiring"),
            "unload did not retire pending source and its realm");
    evaluate(context, "deck.close(); other.close(); check(deck.pageCount === 0 && deck.page === 0 &&"
                      "deck.readyPage === 0 && other.pageCount === 0, 'closed script state');"
                      "check(deck.open('two-pages.pdf') && deck.setPageSync(2), 'reopen script source');"
                      "deck.close();");
    require(!deck->is_running() && !other->is_running() && !deck->buffer && !other->buffer,
            "script close left producers or published frames");
    std::puts("PASS pdf-js-show: frames=6 pages=1,last,1 deterministic bytes; two decks; "
              "validation/GC/live request/observed pending render/unload/close/reopen verified");
#else
    evaluate(context, "if (typeof PDFLayer !== 'undefined') throw Error('PDF binding leaked into OFF build');");
    require(!Factory<Layer>::new_instance("PDFLayer"), "PDF factory leaked into OFF build");
    std::puts("PASS pdf-js-absent: disabled native build has no PDF constructor or factory");
#endif
}
