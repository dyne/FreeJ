#include "pdf_page_controller.h"

#include <condition_variable>
#include <list>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

namespace freej {
namespace {
using Error = PdfDocument::Error;
bool validTarget(int width, int height)
{
    return width > 0 && height > 0 && width <= PdfDocument::maxDimension &&
        height <= PdfDocument::maxDimension &&
        std::size_t(width) <= PdfDocument::maxFrameBytes / 4 / std::size_t(height);
}

std::size_t storage(const PdfDocument::Frame& frame)
{
    if (!validTarget(frame.width, frame.height) || frame.stride <= 0 ||
        frame.stride % 4 != 0 || std::size_t(frame.stride) < std::size_t(frame.width) * 4 ||
        std::size_t(frame.stride) > PdfDocument::maxFrameBytes / std::size_t(frame.height)) return 0;
    const auto bytes = std::size_t(frame.stride) * std::size_t(frame.height);
    return frame.pixels.size() == bytes / 4 ? bytes : 0;
}
}

struct PdfPageController::State {
    struct Key {
        std::uint64_t generation;
        int page, width, height;
        bool operator==(const Key&) const = default;
        // Paper, fit, format and antialiasing are fixed by PdfDocument. If those
        // become configurable, their effective values must join this key.
    };
    struct Entry { Key key; FramePtr frame; std::size_t bytes; };
    struct Completion {
        bool done = false;
        Error error = Error::None;
        FramePtr frame;
    };
    struct Request {
        Key key;
        std::uint64_t sequence;
        std::shared_ptr<PdfDocument> document;
        std::shared_ptr<Completion> completion; // Present only for exact selection.
    };

    mutable std::mutex mutex;
    std::mutex lifecycle; // Serializes open/close; never acquired by feed or worker.
    std::condition_variable lifecycleChanged;
    bool lifecycleBusy = false;
    struct LifecycleOperation {
        State& owner;
        explicit LifecycleOperation(State& state) : owner(state)
        {
            std::unique_lock lock(owner.lifecycle);
            owner.lifecycleChanged.wait(lock, [&] { return !owner.lifecycleBusy; });
            owner.lifecycleBusy = true;
        }
        ~LifecycleOperation()
        {
            std::lock_guard lock(owner.lifecycle);
            owner.lifecycleBusy = false;
            owner.lifecycleChanged.notify_all();
        }
    }; // Serial ownership token; no mutex stays held during parsing or join.
    std::condition_variable changed;
    std::thread worker;
    bool stopping = false;
    std::optional<Request> pending;
    std::shared_ptr<Completion> runningCompletion;
    std::shared_ptr<PdfDocument> document;
    int pages = 0;
    Renderer renderer;
    const std::size_t budget;
    Status status;
    std::list<Entry> cache; // Most recently used first.
    std::size_t cacheBytes = 0;
    FramePtr displayed;

    State(std::size_t bytes, Renderer render) : renderer(std::move(render)), budget(bytes)
    {
        if (!renderer) renderer = [](const PdfDocument& document, int width, int height, Error& error) {
            return document.render(width, height, error);
        };
    }
    static void cancel(const std::shared_ptr<Completion>& completion)
    {
        if (completion && !completion->done) {
            completion->error = Error::Cancelled;
            completion->done = true;
        }
    }
    void supersede()
    {
        cancel(runningCompletion);
        if (pending) cancel(pending->completion);
        pending.reset();
    }
    void clearFrames()
    {
        cache.clear();
        cacheBytes = 0;
        displayed.reset();
        status.readyPage = 0;
    }
    FramePtr find(const Key& key)
    {
        for (auto entry = cache.begin(); entry != cache.end(); ++entry) {
            if (entry->key == key) {
                cache.splice(cache.begin(), cache, entry);
                return cache.front().frame;
            }
        }
        return {};
    }
    void retain(const Key& key, const FramePtr& frame, std::size_t bytes)
    {
        if (bytes > budget) return;
        while (cacheBytes > budget - bytes) {
            cacheBytes -= cache.back().bytes;
            cache.pop_back();
        }
        try {
            cache.push_front({key, frame, bytes});
            cacheBytes += bytes;
        } catch (const std::bad_alloc&) {} // Valid render remains usable uncached.
    }
    bool request(int page, int width, int height, const std::shared_ptr<Completion>& completion, Error& error)
    {
        if (!document) { error = Error::NotOpen; return false; }
        if (page < 1 || page > pages) { error = Error::OutOfRange; return false; }
        if (!validTarget(width, height)) { error = Error::InvalidTarget; return false; }
        const Key key{status.generation, page, width, height};
        auto cached = find(key);
        if (!cached && !worker.joinable()) {
            try { worker = std::thread([this] { run(); }); }
            catch (const std::system_error&) { error = Error::RenderFailed; return false; }
            catch (const std::bad_alloc&) { error = Error::AllocationFailed; return false; }
        }
        supersede();
        ++status.sequence;
        status.requestedPage = page;
        status.error = Error::None;
        if (cached) {
            displayed = cached;
            status.phase = Phase::Ready;
            status.readyPage = page;
            if (completion) {
                completion->frame = cached;
                completion->done = true;
            }
        } else {
            pending.emplace(Request{key, status.sequence, document, completion});
            status.phase = Phase::Rendering;
        }
        error = Error::None;
        return true;
    }
    void run()
    {
        std::unique_lock lock(mutex);
        for (;;) {
            changed.wait(lock, [this] { return stopping || pending.has_value(); });
            if (stopping) return;
            auto request = std::move(*pending);
            pending.reset();
            status.running = true;
            runningCompletion = request.completion;
            lock.unlock();

            // Only this worker accesses selected-page state. Every request owns
            // its captured document, including across replacement/close.
            Error error = Error::None;
            FramePtr frame;
            std::size_t bytes = 0;
            try {
                if (request.document->selectPage(request.key.page, error)) {
                    frame = renderer(*request.document, request.key.width, request.key.height, error);
                    if (frame) {
                        bytes = storage(*frame);
                        if (!bytes || frame->width != request.key.width || frame->height != request.key.height) {
                            frame.reset();
                            error = Error::RenderFailed;
                        } else error = Error::None;
                    }
                }
                if (!frame && error == Error::None) error = Error::RenderFailed;
            } catch (const std::bad_alloc&) { error = Error::AllocationFailed; }
              catch (const std::length_error&) { error = Error::AllocationFailed; }
              catch (...) { error = Error::RenderFailed; }

            lock.lock();
            const bool current = !stopping && request.key.generation == status.generation &&
                request.sequence == status.sequence;
            if (current) {
                if (frame) {
                    retain(request.key, frame, bytes);
                    displayed = frame;
                    status.readyPage = request.key.page;
                    status.phase = Phase::Ready;
                } else status.phase = Phase::Failed;
                status.error = error;
            }
            if (request.completion && !request.completion->done) {
                request.completion->error = current ? error : Error::Cancelled;
                if (current) request.completion->frame = frame;
                request.completion->done = true;
            }
            runningCompletion.reset();
            status.running = false;
            changed.notify_all();
            // PDF and discarded pixel destruction also stay outside feed's lock.
            lock.unlock();
            request.document.reset();
            request.completion.reset();
            frame.reset();
            lock.lock();
        }
    }
};

PdfPageController::PdfPageController(std::size_t bytes, Renderer renderer)
    : state_(std::make_unique<State>(bytes, std::move(renderer))) {}
PdfPageController::~PdfPageController() { close(); }

bool PdfPageController::open(const std::string& path, Error& error)
{
    State::LifecycleOperation lifecycle(*state_);
    std::shared_ptr<PdfDocument> replacement;
    try { replacement = std::make_shared<PdfDocument>(); }
    catch (const std::bad_alloc&) { error = Error::AllocationFailed; return false; }
    if (!replacement->open(path, error)) return false;
    const int pages = replacement->pageCount();
    std::shared_ptr<PdfDocument> retired;
    {
        std::lock_guard lock(state_->mutex);
        state_->supersede();
        ++state_->status.generation;
        ++state_->status.sequence;
        state_->clearFrames();
        retired = std::exchange(state_->document, std::move(replacement));
        state_->pages = pages;
        state_->stopping = false;
        state_->status.phase = Phase::Idle;
        state_->status.error = Error::None;
        state_->status.requestedPage = 0;
    }
    state_->changed.notify_all();
    return true;
}

void PdfPageController::close()
{
    State::LifecycleOperation lifecycle(*state_);
    std::thread worker;
    std::shared_ptr<PdfDocument> retired;
    {
        std::lock_guard lock(state_->mutex);
        state_->stopping = true;
        state_->supersede();
        ++state_->status.generation;
        ++state_->status.sequence;
        state_->clearFrames();
        retired = std::move(state_->document);
        state_->pages = 0;
        state_->status.phase = Phase::Closed;
        state_->status.error = Error::None;
        state_->status.requestedPage = 0;
        worker = std::move(state_->worker);
    }
    state_->changed.notify_all();
    if (worker.joinable()) worker.join();
}

int PdfPageController::pageCount() const
{
    std::lock_guard lock(state_->mutex);
    return state_->pages;
}
std::uint64_t PdfPageController::generation() const
{
    std::lock_guard lock(state_->mutex);
    return state_->status.generation;
}
std::size_t PdfPageController::cacheBudget() const { return state_->budget; }
PdfPageController::FramePtr PdfPageController::readyFrame() const
{
    std::lock_guard lock(state_->mutex);
    return state_->displayed;
}
PdfPageController::Status PdfPageController::status() const
{
    std::lock_guard lock(state_->mutex);
    auto result = state_->status;
    result.pending = state_->pending.has_value();
    return result;
}

bool PdfPageController::requestLive(int page, int width, int height, Error& error)
{
    bool accepted;
    {
        std::lock_guard lock(state_->mutex);
        accepted = state_->request(page, width, height, {}, error);
    }
    state_->changed.notify_all();
    return accepted;
}

PdfPageController::FramePtr PdfPageController::selectExact(int page, int width, int height, Error& error)
{
    std::shared_ptr<State::Completion> completion;
    try { completion = std::make_shared<State::Completion>(); }
    catch (const std::bad_alloc&) { error = Error::AllocationFailed; return {}; }
    std::unique_lock lock(state_->mutex);
    if (!state_->request(page, width, height, completion, error)) return {};
    state_->changed.notify_all();
    state_->changed.wait(lock, [&] { return completion->done; });
    error = completion->error;
    return completion->frame;
}

PdfPageController::Memory PdfPageController::memory() const
{
    std::lock_guard lock(state_->mutex);
    Memory result;
    result.cacheBytes = state_->cacheBytes;
    result.cachedFrames = state_->cache.size();
    if (state_->displayed) {
        result.displayedBytes = storage(*state_->displayed);
        for (const auto& entry : state_->cache) {
            if (entry.frame == state_->displayed) {
                result.displayedSharedWithCacheBytes = result.displayedBytes;
                break;
            }
        }
    }
    result.retainedPixelBytes = result.cacheBytes + result.displayedBytes - result.displayedSharedWithCacheBytes;
    return result;
}

} // namespace freej
