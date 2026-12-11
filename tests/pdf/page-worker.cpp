#include "pdf_page_controller.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace std::chrono_literals;
using Controller = freej::PdfPageController;
using Document = freej::PdfDocument;
using Error = Document::Error;
using Phase = Controller::Phase;
int checks = 0, cleanups = 0, cleanupFailures = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
template<class Predicate> void until(Predicate predicate, const char* message)
{
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    for (;;) {
        if (predicate()) { require(true, message); return; }
        if (std::chrono::steady_clock::now() >= deadline) require(false, message);
        std::this_thread::sleep_for(1ms);
    }
}
std::uint32_t token(int pages, int page) { return 0xff000000u | unsigned(pages << 8) | unsigned(page); }
std::uint32_t token(const Controller::FramePtr& frame) { return frame ? frame->pixels[0] : 0; }

struct FakeRenderer {
    struct Gate { int page; bool entered = false, released = false; };
    enum class Mode { Fail, Throw, WrongGeometry };
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::shared_ptr<Gate>> gates;
    std::vector<std::pair<int, int>> started;
    std::map<int, Mode> modes;
    std::map<std::pair<int, int>, std::weak_ptr<const Document::Frame>> results;
    int active = 0, maxActive = 0, gateTimeouts = 0, changedSelection = 0;

    std::shared_ptr<Gate> hold(int page)
    {
        std::lock_guard lock(mutex);
        auto gate = std::make_shared<Gate>(Gate{page});
        gates.push_back(gate);
        return gate;
    }
    void entered(const std::shared_ptr<Gate>& gate)
    {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock, 2s, [&] { return gate->entered; }), "render entered injected gate");
        require(!gate->released && active == 1, "injected render is held and active");
    }
    void release(const std::shared_ptr<Gate>& gate)
    {
        std::lock_guard lock(mutex);
        gate->released = true;
        changed.notify_all();
    }
    void releaseAll()
    {
        std::lock_guard lock(mutex);
        for (auto& gate : gates) gate->released = true;
        changed.notify_all();
    }
    void mode(int page, Mode value) { std::lock_guard lock(mutex); modes[page] = value; }
    void clearMode(int page) { std::lock_guard lock(mutex); modes.erase(page); }
    std::vector<std::pair<int, int>> calls() { std::lock_guard lock(mutex); return started; }
    bool discarded(int pages, int page)
    {
        std::lock_guard lock(mutex);
        const auto result = results.find({pages, page});
        return result != results.end() && result->second.expired();
    }
    Controller::FramePtr render(const Document& document, int width, int height, Error& error)
    {
        const int page = document.pageInfo().number, pages = document.pageCount();
        std::optional<Mode> behavior;
        {
            std::unique_lock lock(mutex);
            ++active;
            maxActive = std::max(maxActive, active);
            started.emplace_back(pages, page);
        }
        struct ActiveCall {
            FakeRenderer& renderer;
            ~ActiveCall() {
                std::lock_guard lock(renderer.mutex);
                --renderer.active;
                renderer.changed.notify_all();
            }
        } activeCall{*this};
        {
            std::unique_lock lock(mutex);
            std::shared_ptr<Gate> held;
            for (const auto& gate : gates) {
                if (gate->page == page && !gate->entered) { held = gate; break; }
            }
            if (held) {
                held->entered = true;
                changed.notify_all();
                if (!changed.wait_for(lock, 3s, [&] { return held->released; })) {
                    ++gateTimeouts;
                    error = Error::RenderFailed;
                    return {};
                }
            }
            if (document.pageInfo().number != page) ++changedSelection;
            if (auto entry = modes.find(page); entry != modes.end()) behavior = entry->second;
        }
        if (behavior == Mode::Throw) throw std::runtime_error("injected renderer error");
        if (behavior == Mode::Fail) { error = Error::RenderFailed; return {}; }
        auto frame = std::make_shared<Document::Frame>();
        frame->width = width; frame->height = height; frame->stride = width * 4;
        frame->pixels.resize(std::size_t(width) * height, token(pages, page));
        if (behavior == Mode::WrongGeometry) ++frame->width;
        {
            std::lock_guard lock(mutex);
            results[{pages, page}] = frame;
        }
        error = Error::None;
        return frame;
    }
};

struct Result { Controller::FramePtr frame; Error error = Error::None; };
struct Harness {
    const char* name;
    std::shared_ptr<FakeRenderer> fake = std::make_shared<FakeRenderer>();
    std::unique_ptr<Controller> controller;
    std::vector<std::future<Result>> jobs;
    bool cleaned = false;
    bool destructionOwned = false;
    explicit Harness(const char* label) : name(label), controller(std::make_unique<Controller>(4096,
        [renderer = fake](const Document& document, int width, int height, Error& error) {
            return renderer->render(document, width, height, error);
        })) {}
    ~Harness() {
        if (!cleaned) {
            try { cleanup(); }
            catch (const std::exception& error) { std::cerr << name << " cleanup failure: " << error.what() << '\n'; }
        }
    }
    template<class Operation> std::size_t start(Operation operation)
    {
        jobs.push_back(std::async(std::launch::async, std::move(operation)));
        return jobs.size() - 1;
    }
    std::size_t exact(int page)
    {
        return start([this, page] {
            Result result;
            result.frame = controller->selectExact(page, 8, 8, result.error);
            return result;
        });
    }
    std::size_t feed() { return start([this] { return Result{controller->readyFrame()}; }); }
    Result await(std::size_t job)
    {
        require(jobs[job].wait_for(2s) == std::future_status::ready, "owned operation settles within deadline");
        return jobs[job].get();
    }
    void cleanup()
    {
        // Release before joining futures or destroying the controller, including
        // on assertions/exceptions. The renderer also has a bounded safety wait.
        fake->releaseAll();
        if (!destructionOwned && controller) controller->close();
        int unsettled = 0;
        for (auto& job : jobs) {
            if (!job.valid()) continue;
            if (job.wait_for(2s) != std::future_status::ready) ++unsettled;
            else { try { job.get(); } catch (...) { ++unsettled; } }
        }
        // A destruction job owns the unique_ptr until its future settles.
        // Do not read that pointer concurrently on an assertion/timeout path.
        if (!unsettled && controller) controller->close();
        std::lock_guard lock(fake->mutex);
        const auto held = std::count_if(fake->gates.begin(), fake->gates.end(), [](const auto& gate) {
            return gate->entered && !gate->released;
        });
        std::cout << name << " cleanup: held=" << held << " active=" << fake->active
                  << " unsettled=" << unsettled << " gate_timeouts=" << fake->gateTimeouts
                  << " max_active=" << fake->maxActive << '\n';
        cleaned = true;
        ++cleanups;
        if (held || fake->active || unsettled || fake->gateTimeouts || fake->changedSelection || fake->maxActive > 1) {
            ++cleanupFailures;
            throw std::runtime_error("controlled harness cleanup or serialized document access failed");
        }
    }
    void open(const std::filesystem::path& path)
    {
        Error error;
        require(controller->open(path.string(), error) && error == Error::None, "open controller fixture");
    }
    Controller::FramePtr select(int page)
    {
        auto result = await(exact(page));
        require(result.frame && result.error == Error::None, "exact selection succeeds for its own request");
        return result.frame;
    }
    void live(int page)
    {
        Error error;
        require(controller->requestLive(page, 8, 8, error) && error == Error::None, "live request accepted");
    }
    void ready(int page)
    {
        until([&] {
            const auto state = controller->status();
            return state.phase == Phase::Ready && state.readyPage == page && !state.running && !state.pending;
        }, "latest ready publication settles");
    }
};

void latest(const std::filesystem::path& fixtures)
{
    Harness test("latest-only");
    test.open(fixtures / "mixed-slides.pdf");
    auto first = test.select(1);
    auto gate = test.fake->hold(2);
    test.live(2);
    test.fake->entered(gate);
    auto state = test.controller->status();
    require(state.phase == Phase::Rendering && state.running && !state.pending && state.readyPage == 1,
            "live miss exposes running state and retains page one");
    test.live(3);
    test.live(4);
    state = test.controller->status();
    require(state.running && state.pending && state.requestedPage == 4, "one running and replaceable pending latest request");
    require(test.fake->calls() == std::vector<std::pair<int, int>>{{6, 1}, {6, 2}}, "pending pages do not start while gate held");
    require(test.await(test.feed()).frame == first, "feed returns page one before releasing cold render");
    Error error;
    require(!test.controller->requestLive(0, 8, 8, error) && error == Error::OutOfRange, "invalid live page rejected");
    require(!test.controller->requestLive(1, 0, 8, error) && error == Error::InvalidTarget, "invalid live geometry rejected");
    require(test.controller->status().sequence == state.sequence, "invalid request does not supersede latest valid request");
    test.fake->release(gate);
    test.ready(4);
    require(token(test.controller->readyFrame()) == token(6, 4), "only page four becomes ready");
    require(test.fake->calls() == std::vector<std::pair<int, int>>{{6, 1}, {6, 2}, {6, 4}}, "page three was replaced without rendering");
    require(test.fake->discarded(6, 2), "stale page two pixels are not retained in cache");
    auto cacheGate = test.fake->hold(5);
    test.live(5);
    test.fake->entered(cacheGate);
    test.live(1);
    require(test.controller->readyFrame() == first && test.controller->status().phase == Phase::Ready,
            "cache hit publishes immediately over old running miss");
    const auto sequence = test.controller->status().sequence;
    test.fake->release(cacheGate);
    test.ready(1);
    require(test.controller->readyFrame() == first && test.controller->status().sequence == sequence,
            "late completion cannot overwrite newer cache hit");
    test.cleanup();
}

void reopen(const std::filesystem::path& fixtures)
{
    Harness test("reopen");
    test.open(fixtures / "mixed-slides.pdf");
    test.select(1);
    auto gate = test.fake->hold(2);
    test.live(2);
    test.fake->entered(gate);
    test.live(3);
    const auto before = test.controller->status();
    Error error;
    require(!test.controller->open((fixtures / "absent.pdf").string(), error) && error == Error::Missing,
            "failed reopen while rendering reports its own error");
    auto state = test.controller->status();
    require(state.generation == before.generation && state.sequence == before.sequence && state.pending,
            "failed reopen preserves active generation and pending work");
    test.open(fixtures / "two-pages.pdf");
    state = test.controller->status();
    require(state.generation != before.generation && state.phase == Phase::Idle && !state.pending &&
            state.running && !test.controller->readyFrame(), "successful reopen fences old render without joining it");
    test.live(1);
    require(test.controller->status().pending, "new document request waits in single pending slot");
    test.fake->release(gate);
    test.ready(1);
    require(token(test.controller->readyFrame()) == token(2, 1), "new document pixels become ready");
    require(test.fake->calls() == std::vector<std::pair<int, int>>{{6, 1}, {6, 2}, {2, 1}},
            "old pending request cancelled and running request retained its captured document");
    require(test.fake->discarded(6, 2), "old-generation render cannot enter new cache");
    test.cleanup();
}

void errors(const std::filesystem::path& fixtures)
{
    Harness test("errors");
    test.open(fixtures / "mixed-slides.pdf");
    auto first = test.select(1);
    test.fake->mode(2, FakeRenderer::Mode::Fail);
    test.live(2);
    until([&] { return test.controller->status().phase == Phase::Failed; }, "failed live render reports status");
    auto state = test.controller->status();
    require(state.error == Error::RenderFailed && state.requestedPage == 2 && state.readyPage == 1 &&
            test.controller->readyFrame() == first, "failure preserves last ready frame and reports requested page");
    auto failed = test.await(test.exact(2));
    require(!failed.frame && failed.error == Error::RenderFailed, "exact error never substitutes last ready page");
    test.fake->mode(3, FakeRenderer::Mode::Throw);
    auto thrown = test.await(test.exact(3));
    require(!thrown.frame && thrown.error == Error::RenderFailed && test.controller->readyFrame() == first,
            "renderer exception is bounded and worker retains ready pixels");
    test.fake->mode(4, FakeRenderer::Mode::WrongGeometry);
    auto malformed = test.await(test.exact(4));
    require(!malformed.frame && malformed.error == Error::RenderFailed, "invalid renderer output is rejected");
    test.fake->clearMode(4);
    require(token(test.select(4)) == token(6, 4), "worker recovers and exact selection returns its own page");
    test.cleanup();
}

void exactCancellation(const std::filesystem::path& fixtures)
{
    Harness test("exact-cancellation");
    test.open(fixtures / "mixed-slides.pdf");
    auto first = test.select(1);
    auto gate = test.fake->hold(2);
    auto running = test.exact(2);
    test.fake->entered(gate);
    auto pending = test.exact(3);
    until([&] { const auto state = test.controller->status(); return state.pending && state.requestedPage == 3; },
          "exact page three is pending behind held page two");
    require(test.await(test.feed()).frame == first, "feed remains available during exact wait");
    test.live(4);
    auto oldRunning = test.await(running), oldPending = test.await(pending);
    require(!oldRunning.frame && oldRunning.error == Error::Cancelled &&
            !oldPending.frame && oldPending.error == Error::Cancelled, "superseded exact requests cancel before render release");
    test.fake->release(gate);
    test.ready(4);
    require(test.fake->calls() == std::vector<std::pair<int, int>>{{6, 1}, {6, 2}, {6, 4}},
            "superseded exact pending page never renders");
    auto reopenGate = test.fake->hold(5);
    auto oldDocument = test.exact(5);
    test.fake->entered(reopenGate);
    test.open(fixtures / "two-pages.pdf");
    auto cancelled = test.await(oldDocument);
    require(!cancelled.frame && cancelled.error == Error::Cancelled, "reopen cancels running exact result");
    test.live(2);
    test.fake->release(reopenGate);
    test.ready(2);
    require(token(test.controller->readyFrame()) == token(2, 2), "reopen exact cancellation cannot publish old document");
    require(token(test.select(1)) == token(2, 1), "exact success returns specifically requested new document page");
    test.cleanup();
}

void closeDuringWork(const std::filesystem::path& fixtures)
{
    Harness test("close");
    test.open(fixtures / "mixed-slides.pdf");
    auto gate = test.fake->hold(2);
    auto running = test.exact(2);
    test.fake->entered(gate);
    auto pending = test.exact(3);
    until([&] { return test.controller->status().pending; }, "pending exact request present before close");
    auto closing = test.start([&] { test.controller->close(); return Result{}; });
    until([&] { return test.controller->status().phase == Phase::Closed; }, "close invalidates state before join");
    auto oldRunning = test.await(running), oldPending = test.await(pending);
    require(oldRunning.error == Error::Cancelled && !oldRunning.frame &&
            oldPending.error == Error::Cancelled && !oldPending.frame, "close cancels running and pending exact callers");
    require(!test.await(test.feed()).frame, "feed returns closed state while close joins outside lock");
    require(test.controller->status().running && !test.controller->status().pending &&
            test.jobs[closing].wait_for(0ms) != std::future_status::ready, "close owns join while render remains held");
    auto openStarted = std::make_shared<std::promise<void>>();
    auto openEntered = openStarted->get_future();
    auto reopening = test.start([&, openStarted] {
        openStarted->set_value();
        Result result;
        test.controller->open((fixtures / "two-pages.pdf").string(), result.error);
        return result;
    });
    require(openEntered.wait_for(2s) == std::future_status::ready, "concurrent reopen owner operation started");
    require(test.jobs[reopening].wait_for(20ms) != std::future_status::ready,
            "concurrent reopen waits for close ownership without reviving old worker");
    require(!test.await(test.feed()).frame, "feed remains available while reopen waits for close");
    test.fake->release(gate);
    test.await(closing);
    require(test.await(reopening).error == Error::None && test.controller->pageCount() == 2,
            "concurrent reopen succeeds after close joins");
    require(!test.controller->status().running && !test.controller->memory().retainedPixelBytes,
            "close joins and releases all frame owners");
    require(test.fake->calls() == std::vector<std::pair<int, int>>{{6, 2}}, "close cancels pending page before render");
    test.controller->close();
    Error error;
    require(!test.controller->requestLive(1, 8, 8, error) && error == Error::NotOpen, "closed live request rejected");
    test.open(fixtures / "two-pages.pdf");
    require(token(test.select(1)) == token(2, 1), "reopen after repeated close starts usable new worker");
    test.cleanup();
}

void destroyDuringWork(const std::filesystem::path& fixtures)
{
    for (int repeat = 0; repeat != 2; ++repeat) {
        Harness test(repeat ? "destroy-second" : "destroy-first");
        test.open(fixtures / "mixed-slides.pdf");
        auto gate = test.fake->hold(2);
        test.live(2);
        test.fake->entered(gate);
        // Exact waiters are tested through close. Here there are no outstanding
        // host calls when destruction begins, matching the lifetime contract.
        auto started = std::make_shared<std::promise<void>>();
        auto entered = started->get_future();
        test.destructionOwned = true;
        auto destroying = test.start([&, started] { started->set_value(); test.controller.reset(); return Result{}; });
        require(entered.wait_for(2s) == std::future_status::ready, "destructor owner operation started");
        require(test.jobs[destroying].wait_for(30ms) != std::future_status::ready,
                "destructor cannot finish with held active render");
        test.fake->release(gate);
        test.await(destroying);
        require(!test.controller, "owning lifetime destruction joins worker");
        test.cleanup();
    }
}

void cleanupAfterException(const std::filesystem::path& fixtures)
{
    struct InjectedFailure {};
    std::shared_ptr<FakeRenderer> renderer;
    try {
        Harness test("exception-cleanup");
        renderer = test.fake;
        test.open(fixtures / "mixed-slides.pdf");
        auto gate = test.fake->hold(2);
        test.live(2);
        test.fake->entered(gate);
        test.exact(3);
        until([&] { return test.controller->status().pending; }, "cleanup probe owns pending exact operation");
        throw InjectedFailure{};
    } catch (const InjectedFailure&) {}
    std::lock_guard lock(renderer->mutex);
    require(renderer->active == 0 && renderer->gateTimeouts == 0 &&
            std::all_of(renderer->gates.begin(), renderer->gates.end(), [](const auto& gate) { return gate->released; }),
            "exception cleanup releases all gates and settles active renderer");
}
}

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "fixture directory required");
        const std::filesystem::path fixtures = argv[1];
        latest(fixtures);
        reopen(fixtures);
        errors(fixtures);
        exactCancellation(fixtures);
        closeDuringWork(fixtures);
        destroyDuringWork(fixtures);
        cleanupAfterException(fixtures);
        require(cleanups == 8 && cleanupFailures == 0, "every controlled harness cleaned up without failure");
        std::cout << "pdf-page-worker: " << checks << " assertions passed; " << cleanups
                  << " cleanups; held=0 active=0 unsettled=0 gate_timeouts=0\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "pdf-page-worker: assertion " << checks << ": " << error.what() << '\n';
        return 1;
    }
}
