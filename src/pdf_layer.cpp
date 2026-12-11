#include <pdf_layer.h>

#ifdef WITH_PDF
#include "pdf_page_controller.h"
#include "pdf_layer_js.h"
#include <factory.h>
#include <mutex>
#include <utility>

using Controller = freej::PdfPageController;
using Document = freej::PdfDocument;

struct PDFLayer::State {
    // Serialize source publication/retirement. Exact render waits happen before
    // taking this lock, so close can still cancel them.
    std::mutex publication;
    mutable std::mutex mutex;
    std::shared_ptr<Controller> controller;
    Document::Error error = Document::Error::None;
    // Only the quiescent producer or Layer worker writes this buffer. Cache
    // storage is immutable; every feed restores the complete native input.
    std::vector<std::uint32_t> filterInput;
};

namespace {
void *make_pdf_layer() { return static_cast<Layer *>(new PDFLayer); }
}

void register_pdf_layer() {
    static const int registered = Factory<Layer>::register_instantiator(
        "PDFLayer", "poppler", make_pdf_layer);
    (void)registered;
}

PDFLayer::PDFLayer() : state_(std::make_unique<State>()) {
    set_name("PDF");
    type = UNKNOWN;
    jsclass = &pdf_layer_class;
}

PDFLayer::~PDFLayer() { close(); }

bool PDFLayer::init(int width, int height, int bpp) {
    if (width <= 0 || height <= 0 || width > Document::maxDimension ||
        height > Document::maxDimension || (bpp != 0 && bpp != 32) ||
        std::size_t(width) * height > Document::maxFrameBytes / 4)
        return false;
    std::lock_guard publication(state_->publication);
    std::lock_guard<Layer> layerLock(*this);
    if (opened || screen || is_running())
        return false;
    return Layer::init(width, height, 32);
}

bool PDFLayer::open(const char *file) {
    int width, height;
    {
        std::lock_guard<Layer> layerLock(*this);
        width = geo.w;
        height = geo.h;
    }
    Document::Error error = Document::Error::None;
    auto candidate = std::make_shared<Controller>();
    if (!candidate->open(file ? file : "", error) ||
        !candidate->selectExact(1, width, height, error)) {
        std::lock_guard lock(state_->mutex);
        state_->error = error;
        return false;
    }

    // Stage all PDF I/O before touching the active source. Quiesce the feed
    // and its filters before replacing writable storage or publishing here.
    std::lock_guard publication(state_->publication);
    {
        std::lock_guard<Layer> layerLock(*this);
        if (width != geo.w || height != geo.h) {
            std::lock_guard lock(state_->mutex);
            state_->error = Document::Error::InvalidTarget;
            return false;
        }
    }
    const bool running = is_running();
    stop();
    std::shared_ptr<Controller> retired;
    {
        std::lock_guard<Layer> layerLock(*this);
        std::lock_guard lock(state_->mutex);
        retired = std::exchange(state_->controller, std::move(candidate));
        state_->error = Document::Error::None;
        set_filename(file);
        opened = true;
    }
    publish_frame(feed());
    if (retired)
        retired->close();
    if (running)
        start();
    return true;
}

void PDFLayer::close() {
    std::lock_guard publication(state_->publication);
    stop(); // Filters may still borrow filterInput until this join finishes.
    std::shared_ptr<Controller> retired;
    {
        std::lock_guard<Layer> layerLock(*this);
        std::lock_guard lock(state_->mutex);
        retired = std::move(state_->controller);
        state_->error = Document::Error::None;
        clear_frame();
        opened = false;
        state_->filterInput.clear();
    }
    // Never hold the layer/state lock while waiting for Poppler or its worker.
    if (retired)
        retired->close();
}

int PDFLayer::pageCount() const {
    std::lock_guard lock(state_->mutex);
    return state_->controller ? state_->controller->pageCount() : 0;
}

int PDFLayer::requestedPage() const {
    std::lock_guard lock(state_->mutex);
    return state_->controller ? state_->controller->status().requestedPage : 0;
}

int PDFLayer::readyPage() const {
    std::lock_guard lock(state_->mutex);
    return state_->controller ? state_->controller->status().readyPage : 0;
}

std::string PDFLayer::lastError() const {
    std::lock_guard lock(state_->mutex);
    return Document::errorMessage(state_->error);
}

bool PDFLayer::setPage(int page) { return select(page, false); }
bool PDFLayer::setPageSync(int page) { return select(page, true); }

bool PDFLayer::select(int page, bool synchronous) {
    std::shared_ptr<Controller> controller;
    int width, height;
    {
        std::lock_guard<Layer> layerLock(*this);
        std::lock_guard lock(state_->mutex);
        controller = state_->controller;
        width = geo.w;
        height = geo.h;
    }
    auto error = Document::Error::NotOpen;
    // Keep render waits outside publication and Layer locks. A close can cancel
    // the exact request, then the identity check prevents late publication.
    const auto exact = synchronous && controller
        ? controller->selectExact(page, width, height, error) : nullptr;
    std::lock_guard publication(state_->publication);
    bool result = false;
    {
        std::lock_guard lock(state_->mutex);
        if (controller != state_->controller ||
            (exact && controller->readyFrame() != exact)) {
            state_->error = Document::Error::Cancelled;
            return false;
        }
        result = synchronous ? bool(exact)
            : controller && controller->requestLive(page, width, height, error);
        state_->error = error;
    }
    if (synchronous && result) {
        const bool running = is_running();
        stop();
        state_->filterInput.assign(exact->pixels.begin(), exact->pixels.end());
        publish_frame(state_->filterInput.data());
        if (running)
            start();
    }
    return result;
}

void *PDFLayer::feed() {
    Controller::FramePtr frame;
    {
        std::lock_guard lock(state_->mutex);
        if (state_->controller)
            frame = state_->controller->readyFrame();
    }
    if (!frame)
        return nullptr;
    state_->filterInput.assign(frame->pixels.begin(), frame->pixels.end());
    return state_->filterInput.data();
}
#endif
