#ifndef FREEJ_PDF_PAGE_CONTROLLER_H
#define FREEJ_PDF_PAGE_CONTROLLER_H

#include "pdf_document.h"

#include <functional>

#if defined(__GNUC__)
#pragma GCC visibility push(hidden)
#endif
namespace freej {

// Internal, thread-safe per-layer owner. All page selection/rendering runs on
// one worker. Hosts must finish their calls before destroying the controller.
// A custom renderer must return immutable owned pixels and must not reenter it.
class PdfPageController {
public:
    using Error = PdfDocument::Error;
    using Frame = PdfDocument::Frame;
    using FramePtr = std::shared_ptr<const Frame>;
    using Renderer = std::function<FramePtr(const PdfDocument&, int, int, Error&)>;
    static constexpr std::size_t defaultCacheBytes = 64 * 1024 * 1024;
    enum class Phase { Closed, Idle, Rendering, Ready, Failed };
    struct Status {
        Phase phase = Phase::Closed;
        Error error = Error::None;
        std::uint64_t generation = 0, sequence = 0;
        int requestedPage = 0, readyPage = 0;
        bool running = false, pending = false;
    };
    struct Memory {
        std::size_t cacheBytes = 0;
        std::size_t displayedBytes = 0;
        std::size_t displayedSharedWithCacheBytes = 0;
        std::size_t retainedPixelBytes = 0; // Unique cache + displayed storage.
        std::size_t cachedFrames = 0;
    };

    explicit PdfPageController(std::size_t cacheBytes = defaultCacheBytes,
                               Renderer renderer = {});
    ~PdfPageController();
    PdfPageController(const PdfPageController&) = delete;
    PdfPageController& operator=(const PdfPageController&) = delete;

    // Failed replacement preserves document, generation, cache and displayed frame.
    bool open(const std::string& path, Error& error);
    // Cancels waiters/pending work, then joins outside the state lock. Poppler
    // has no interrupt hook: a running render must return before close finishes.
    // Repeated close and reopening after close are supported.
    void close();
    int pageCount() const;
    std::uint64_t generation() const;
    // Cache hits publish immediately. Misses replace the single pending request.
    // Invalid requests leave the current request and ready frame unchanged.
    bool requestLive(int oneBasedPage, int width, int height, Error& error);
    // Waits for this request outside the host's layer locks. A superseding
    // request, open or close returns Cancelled, never another request's frame.
    FramePtr selectExact(int oneBasedPage, int width, int height, Error& error);
    // Only takes the short state lock; performs no PDF I/O or render wait.
    FramePtr readyFrame() const;
    Status status() const;
    Memory memory() const;
    std::size_t cacheBudget() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace freej
#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
