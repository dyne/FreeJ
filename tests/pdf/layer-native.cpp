#include <pdf_layer.h>
#include <context.h>
#include <sdl_screen.h>
#include <blitter.h>
#include "frame_storage.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using freej_engine::FrameAccess;
using freej_engine::FrameLease;
constexpr int width = 64, height = 48;
constexpr std::uint32_t background = 0xff286cb0;
int checks = 0;
void require(bool condition, const char *reason) {
    ++checks;
    if (!condition) throw std::runtime_error(reason);
}
template<class Predicate> bool await(Predicate predicate) {
    const auto end = std::chrono::steady_clock::now() + 3s;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}
std::uint32_t center(const FrameLease &frame) {
    return frame ? frame->pixels[(height / 2) * width + width / 2] : 0;
}
FrameLease observe(Layer &layer, std::uint32_t color, std::uint64_t after = 0) {
    FrameLease frame;
    require(await([&] {
        frame = FrameAccess::layer(layer);
        return frame && frame->generation > after && center(frame) == color;
    }), "worker did not publish the expected page/filter pixels");
    return frame;
}

class Solid : public Layer {
public:
    Solid() : pixels(width * height, background) {
        if (!init(width, height, 32)) throw std::runtime_error("init solid");
        opened = true;
        publish_frame(pixels.data());
    }
private:
    void *feed() override { return pixels.data(); }
    std::vector<std::uint32_t> pixels;
};

class Swap : public Filter {
public:
    Swap() { set_name("pdf in-place swap"); }
    int type() override { return 0; }
    FilterInstance *new_instance() override { return new Instance(*this); }
    std::atomic<int> calls{0};
    std::atomic<bool> intact{true};
    std::mutex mutex;
    std::condition_variable changed;
    bool hold = false, entered = false, release = false, settled = false, timedOut = false;
protected:
    void init_parameters(Linklist<Parameter> &) override {}
private:
    class Instance : public FilterInstance {
    public:
        Instance(Swap &swap) : FilterInstance(&swap), swap(swap) {}
        std::uint32_t *process(float, std::uint32_t *input) override {
            if (input[(height / 2) * width + width / 2] != 0xffff0000) swap.intact = false;
            for (int i = 0; i < width * height; ++i)
                input[i] = (input[i] & 0xff00ff00) | ((input[i] & 255) << 16) | ((input[i] >> 16) & 255);
            ++swap.calls;
            std::unique_lock lock(swap.mutex);
            if (swap.hold && !swap.entered) {
                const std::vector<std::uint32_t> snapshot(input, input + width * height);
                swap.entered = true;
                swap.changed.notify_all();
                swap.timedOut = !swap.changed.wait_for(lock, 8s, [&] { return swap.release; });
                if (!std::equal(snapshot.begin(), snapshot.end(), input)) swap.intact = false;
                swap.settled = true;
            }
            return input;
        }
    private:
        Swap &swap;
    };
};

void held_close(PDFLayer &layer, Swap &swap) {
    std::jthread closer;
    std::atomic<bool> closed{false};
    std::exception_ptr failure;
    bool waited = false;
    try {
        {
            std::lock_guard lock(swap.mutex);
            swap.hold = true;
        }
        {
            std::unique_lock lock(swap.mutex);
            require(swap.changed.wait_for(lock, 3s, [&] { return swap.entered; }), "filter did not enter hold");
        }
        closer = std::jthread([&] { layer.close(); closed = true; });
        require(await([&] { return !layer.is_running(); }), "close did not request worker stop");
        waited = !closed && bool(FrameAccess::layer(layer));
        require(waited, "close cleared the frame before the filter finished");
    } catch (...) { failure = std::current_exception(); }
    {
        std::lock_guard lock(swap.mutex);
        swap.release = true;
        swap.changed.notify_all();
    }
    if (!closer.joinable()) closer = std::jthread([&] { layer.close(); closed = true; });
    if (!await([&] { return closed.load(); })) {
        std::fputs("held filter released but close did not settle\n", stderr);
        std::exit(1);
    }
    closer.join();
    require(swap.entered && swap.settled && !swap.timedOut && swap.intact,
            "held filter storage changed or cleanup timed out");
    std::printf("held-filter entered=1 close-waited=%d released=1 settled=1 pending=0\n", waited);
    if (failure) std::rethrow_exception(failure);
}

void run(const std::filesystem::path &fixtures) {
    Context context;
    SdlScreen screen;
    require(context.init() && screen.init(width, height, 32), "init real context/SDL viewport");
    Solid underlay;
    require(screen.add_layer(&underlay), "attach ordinary colored layer");
    std::unique_ptr<Layer> native(Factory<Layer>::new_instance("PDFLayer"));
    auto *pdf = dynamic_cast<PDFLayer *>(native.get());
    require(pdf && !pdf->init(0, 10) && !pdf->init(16384, 1) &&
            !pdf->init(16383, 16383) && !pdf->init(10, 10, 24), "factory and geometry validation");
    const auto path = (fixtures / "two-pages.pdf").string();
    require(pdf->init(width, height) && pdf->open(path.c_str()), "open through real native factory");
    const auto first = FrameAccess::layer(*pdf);
    require(first && first->layout.width == width && first->layout.height == height &&
            first->layout.stride_bytes == width * 4 && center(first) == 0xffff0000,
            "open must publish the first frame synchronously");
    require(pdf->pageCount() == 2 && pdf->requestedPage() == 1 && pdf->readyPage() == 1,
            "first ready/requested page and count");
    require(!pdf->open((fixtures / "truncated.pdf").c_str()) &&
            FrameAccess::layer(*pdf) == first && pdf->readyPage() == 1, "failed replacement preserves pixels");
    require(!pdf->setPage(0) && !pdf->setPageSync(3) && pdf->requestedPage() == 1 &&
            !pdf->lastError().empty(), "bounds preserve current request");
    require(!pdf->init(32, 24), "opened geometry cannot resize");
    require(screen.add_layer(pdf) && pdf->set_blit("SRCALPHA"), "attach factory PDF");
    screen.clear(); screen.blit_layers();
    require(*static_cast<std::uint32_t *>(screen.coords(width/2, height/2)) == 0xffff0000,
            "compose first page without starting worker");
    require(first->pixels.front() == 0, "contain letterbox is transparent");
    require(*static_cast<std::uint32_t *>(screen.coords(0, 0)) == background, "letterbox reveals underlay");
    pdf->blitter->set_placement(SDL_Rect{0, 0, width, height}, LayoutFit::contain, 128);
    screen.clear(); screen.blit_layers();
    const auto mixed = *static_cast<std::uint32_t *>(screen.coords(width/2, height/2));
    for (int shift : {0, 8, 16}) {
        const int expected = (((background >> shift) & 255) * 127 +
                              ((0xffff0000u >> shift) & 255) * 128 + 127) / 255;
        require(std::abs(int((mixed >> shift) & 255) - expected) <= 2, "opacity composition mismatch");
    }
    pdf->blitter->set_placement(std::nullopt, LayoutFit::contain, 255);
    require(pdf->start() == 0, "start normal PDF layer worker");
    const auto repeat = observe(*pdf, 0xffff0000, first->generation);
    require(pdf->setPageSync(2) && pdf->readyPage() == 2 && pdf->requestedPage() == 2 &&
            center(FrameAccess::layer(*pdf)) == 0xff0000ff, "exact last page publishes before return");
    observe(*pdf, 0xff0000ff, repeat->generation);
    require(pdf->setPage(1), "live cached page selection");
    const auto red = observe(*pdf, 0xffff0000);
    Swap swap;
    auto *filter = swap.apply(pdf);
    require(filter, "apply in-place modifying filter");
    const auto filtered = observe(*pdf, 0xff0000ff, red->generation);
    observe(*pdf, 0xff0000ff, filtered->generation);
    require(swap.intact && swap.calls >= 2 && center(first) == 0xffff0000,
            "repeated feeds or older published snapshots corrupted by filter");
    held_close(*pdf, swap);
    { std::lock_guard lock(pdf->filters); delete filter; }
    require(!pdf->opened && !FrameAccess::layer(*pdf) && pdf->pageCount() == 0 &&
            pdf->readyPage() == 0 && pdf->requestedPage() == 0 && !pdf->setPage(1), "close retires frame and pages");
    require(pdf->open(path.c_str()) && pdf->start() == 0, "reopen attached stopped layer");
    const auto reopened = observe(*pdf, 0xffff0000, filtered->generation);
    require(pdf->setPageSync(2) && pdf->setPageSync(1), "cache revisit after filter removal");
    observe(*pdf, 0xffff0000, reopened->generation);
    pdf->stop();
    require(pdf->pageCount() == 2 && !pdf->init(32, 24), "stop preserves document; attached layer cannot resize");
    screen.rem_layer(pdf);
    pdf->close(); pdf->close();
    require(pdf->init(32, 24) && pdf->open(path.c_str()), "closed detached layer can resize/reopen");
    require(FrameAccess::layer(*pdf)->layout.width == 32, "resized first frame");
    // Both extension cases traverse the ordinary Context dispatch, not a
    // replacement test instantiator. A temporary copy changes only the suffix.
    const auto upper = std::filesystem::temp_directory_path() / ("freej-pdf-native-" + std::to_string(getpid()) + ".PDF");
    struct Remove { std::filesystem::path path; ~Remove() { std::error_code e; std::filesystem::remove(path, e); } } cleanup{upper};
    std::filesystem::copy_file(path, upper, std::filesystem::copy_options::overwrite_existing);
    for (auto filename : {path, upper.string()}) {
        std::unique_ptr<Layer> dispatched(context.open(filename.data(), width, height));
        require(dynamic_cast<PDFLayer *>(dispatched.get()) && center(FrameAccess::layer(*dispatched)) == 0xffff0000,
                "Context lowercase/uppercase PDF dispatch and synchronous pixels");
    }
    require(center(first) == 0xffff0000, "close/reopen invalidated retained first frame");
}
}

int main() {
    try {
        run(std::filesystem::current_path());
        std::printf("PDF native layer: %d checks passed\n", checks);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "check %d: %s\n", checks, error.what());
        return 1;
    }
}
