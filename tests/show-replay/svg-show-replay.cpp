#include "frame_storage.h"
#include "lunasvg_layer.h"

#include <context.h>
#include <sdl_screen.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {

using freej::SvgDocument;
using freej_engine::FrameAccess;
using freej_engine::FrameLease;
using namespace std::chrono_literals;

constexpr int width = 32, height = 24;
constexpr int screen_width = 48, screen_height = 32;
constexpr std::uint32_t background = 0xff286cb0;
constexpr std::uint32_t ring = 0x7fff8040; // LunaSVG truncates 0.5 opacity to 127.
constexpr std::uint32_t sibling = 0xff2040d0;
constexpr std::string_view art = R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="32" height="24">
  <path id="washer" fill="#ff8040" opacity="0.5" fill-rule="evenodd"
        d="M2 2H14V14H2Z M6 6H10V10H6Z"/>
  <rect x="22" y="2" width="4" height="4" fill="#2040d0"/>
</svg>)SVG";
constexpr std::string_view underlay = R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" width="48" height="32">
  <rect width="48" height="32" fill="#286cb0"/>
</svg>)SVG";

using Pixels = std::array<std::uint32_t, width * height>;

void require(bool condition, const char *reason) {
    if (!condition)
        throw std::runtime_error(reason);
}

template<class Predicate>
bool await(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

Pixels expected_art(int washer_x = 0) {
    Pixels image{};
    for (int y = 2; y < 14; ++y) {
        for (int x = 2; x < 14; ++x) {
            if (x < 6 || x >= 10 || y < 6 || y >= 10)
                image[y * width + x + washer_x] = ring;
        }
    }
    for (int y = 2; y < 6; ++y)
        for (int x = 22; x < 26; ++x)
            image[y * width + x] = sibling;
    return image;
}

std::uint32_t swap_red_blue(std::uint32_t pixel) {
    return (pixel & 0xff00ff00) | ((pixel & 0xff) << 16) | ((pixel >> 16) & 0xff);
}

bool matches(const FrameLease &lease, const Pixels &pixels) {
    return lease && lease->layout.width == width && lease->layout.height == height &&
           lease->layout.stride_bytes == width * 4 &&
           std::ranges::equal(lease->pixels, pixels);
}

FrameLease observe(Layer &layer, const Pixels &pixels, std::uint64_t after = 0) {
    FrameLease lease;
    const bool ready = await([&] {
        lease = FrameAccess::layer(layer);
        return lease && lease->generation > after && matches(lease, pixels);
    });
    if (!ready && lease && lease->pixels.size() == pixels.size()) {
        const auto mismatch = std::mismatch(pixels.begin(), pixels.end(), lease->pixels.begin());
        if (mismatch.first != pixels.end())
            std::fprintf(stderr, "frame pixel %td: expected %08x, got %08x\n",
                         mismatch.first - pixels.begin(), *mismatch.first, *mismatch.second);
    }
    require(ready, "worker did not publish the expected complete native frame");
    return lease;
}

void expect_screen(SdlScreen &screen, const Pixels &artwork, int left, int top) {
    screen.clear();
    screen.blit_layers();
    for (int y = 0; y < screen_height; ++y) {
        for (int x = 0; x < screen_width; ++x) {
            const auto ink = x >= left && x < left + width && y >= top && y < top + height
                ? artwork[(y - top) * width + x - left] : 0u;
            const auto actual = *static_cast<const std::uint32_t *>(screen.coords(x, y));
            const int alpha = ink >> 24;
            require(actual >> 24 == 255, "opaque underlay lost alpha");
            for (const int shift : {0, 8, 16}) {
                const int under = background >> shift & 255;
                const int over = ink >> shift & 255;
                const int expected = (under * (255 - alpha) + over * alpha + 127) / 255;
                const int actual_channel = actual >> shift & 255;
                // SDL's integer blend varies slightly between scalar and SIMD paths.
                const int tolerance = alpha == 0 || alpha == 255 ? 0 : 2;
                if (std::abs(expected - actual_channel) > tolerance) {
                    std::fprintf(stderr, "viewport (%d,%d) channel %d: expected %d, got %d\n",
                                 x, y, shift / 8, expected, actual_channel);
                    throw std::runtime_error("viewport pixel differs from the straight-alpha composition");
                }
            }
        }
    }
}

class FeedGate {
public:
    void hold(const std::uint32_t *pixels) {
        std::unique_lock lock(mutex_);
        if (entered_)
            return;
        Pixels held{};
        std::copy_n(pixels, held.size(), held.begin());
        entered_ = true;
        ready_.notify_all();
        timed_out_ = !ready_.wait_for(lock, 8s, [&] { return released_; });
        intact_ = std::equal(held.begin(), held.end(), pixels);
        settled_ = true;
    }

    bool wait_entered() {
        std::unique_lock lock(mutex_);
        return ready_.wait_for(lock, 2s, [&] { return entered_; });
    }

    void release() {
        std::lock_guard lock(mutex_);
        released_ = true;
        ready_.notify_all();
    }

    bool settled_cleanly() {
        std::lock_guard lock(mutex_);
        return entered_ && released_ && settled_ && intact_ && !timed_out_;
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    bool entered_ = false, released_ = false, settled_ = false;
    bool intact_ = false, timed_out_ = false;
};

class SwapFilter : public Filter {
public:
    explicit SwapFilter(Pixels expected, FeedGate *gate = nullptr)
        : expected_(expected), gate_(gate) {
        set_name("replay swap red/blue");
    }

    int type() override { return 0; }

    FilterInstance *new_instance() override {
        return new Instance(*this);
    }

    std::atomic<bool> intact{true};

protected:
    void init_parameters(Linklist<Parameter> &) override {}

private:
    class Instance : public FilterInstance {
    public:
        explicit Instance(SwapFilter &owner) : FilterInstance(&owner), owner_(owner) {}

        std::uint32_t *process(float, std::uint32_t *input) override {
            const auto &expected = owner_.expected_;
            if (!std::equal(expected.begin(), expected.end(), input))
                owner_.intact = false;
            std::transform(input, input + expected.size(), input, swap_red_blue);
            if (owner_.gate_)
                owner_.gate_->hold(input);
            return input;
        }

    private:
        SwapFilter &owner_;
    };

    const Pixels expected_;
    FeedGate *const gate_;
};

void remove_filter(Layer &layer, FilterInstance *filter) {
    std::lock_guard lock(layer.filters);
    delete filter;
}

void edit_and_close_while_held(LunaSvgLayer &layer, FeedGate &gate, SvgDocument::Handle washer) {
    std::jthread editor, closer;
    std::atomic<bool> edit_done{false}, close_done{false};
    bool edit_ok = false, entered = false, close_waiting = false;
    std::exception_ptr failure;
    try {
        entered = gate.wait_entered();
        require(entered && layer.is_running(), "filter did not hold an active feed");

        editor = std::jthread([&] {
            edit_ok = layer.set_matrix(washer, {1, 0, 0, 1, 1, 0});
            edit_done = true;
        });
        require(await([&] { return edit_done.load(); }) && edit_ok,
                "artwork edit did not finish during held filter");

        closer = std::jthread([&] {
            layer.close();
            close_done = true;
        });
        require(await([&] { return !layer.is_running(); }), "close did not request worker stop");
        close_waiting = !close_done && FrameAccess::layer(layer) != nullptr;
        require(close_waiting, "close retired the frame before the held filter settled");
    } catch (...) {
        failure = std::current_exception();
    }

    gate.release();
    if (!closer.joinable()) {
        closer = std::jthread([&] {
            layer.close();
            close_done = true;
        });
    }
    const bool settled = await([&] {
        return (!editor.joinable() || edit_done) && close_done;
    });
    if (!settled) {
        std::fprintf(stderr, "held-feed cleanup released the gate, pending edit=%d close=%d\n",
                     editor.joinable() && !edit_done, closer.joinable() && !close_done);
        std::exit(1); // The pending thread still borrows layer/test state.
    }
    if (editor.joinable())
        editor.join();
    closer.join();
    const bool held_settled = gate.settled_cleanly();
    std::printf("held-feed entered=%d edit=%d close-waited=%d released=1 settled=%d pending=0\n",
                entered, edit_ok, close_waiting, held_settled);
    if (failure)
        std::rethrow_exception(failure);
    require(held_settled, "edit or close interfered with the held filter buffer");
    require(!layer.opened && !FrameAccess::layer(layer) && !layer.by_id("washer") &&
            !layer.set_matrix(washer, {}), "closed layer kept an opened document or frame");
}

void replay() {
    const auto original = expected_art();
    const auto moved = expected_art(5);
    auto filtered = original;
    std::ranges::transform(original, filtered.begin(), swap_red_blue);
    FeedGate gate;
    SwapFilter swap(original), hold(moved, &gate);

    Context context;
    SdlScreen screen;
    require(context.init() && screen.init(screen_width, screen_height, 32),
            "initialize real SDL viewport");
    LunaSvgLayer back;
    require(back.init(screen_width, screen_height) && back.load_svg(underlay) &&
            screen.add_layer(&back) && back.start() == 0, "start colored underlay");
    require(await([&] {
        auto frame = FrameAccess::layer(back);
        return frame && frame->pixels.front() == background;
    }), "underlay did not publish");

    std::unique_ptr<Layer> layer(Factory<Layer>::new_instance("SVGLayer"));
    auto *svg = dynamic_cast<LunaSvgLayer *>(layer.get());
    require(svg && svg->init(width, height) && svg->load_svg(art) &&
            screen.add_layer(svg) && svg->set_blit("SRCALPHA") && svg->start() == 0,
            "start retained factory layer with source alpha");

    const auto first = observe(*svg, original);
    const auto washer = svg->by_id("washer");
    const SvgDocument::Target isolated{12, 12, SvgDocument::Fit::Contain};
    const auto element = svg->render_element(washer, isolated);
    require(element && element->pixels[0] == 255 && element->pixels[1] == 128 &&
            element->pixels[2] == 64 && element->pixels[3] == ring >> 24 &&
            element->pixels[4 * (4 * 12 + 4) + 3] == 0, "element-only RGBA or hole mismatch");
    expect_screen(screen, original, 0, 0);

    auto *swap_instance = swap.apply(svg);
    require(swap_instance != nullptr, "attach in-place pixel filter");
    const auto with_filter = observe(*svg, filtered, first->generation);
    expect_screen(screen, filtered, 0, 0);
    const auto repeated = observe(*svg, filtered, with_filter->generation);
    require(swap.intact && matches(first, original),
            "filter writes contaminated repeated feed input or an older published frame");
    remove_filter(*svg, swap_instance);
    const auto restored = observe(*svg, original, repeated->generation);
    observe(*svg, original, restored->generation);
    expect_screen(screen, original, 0, 0);

    svg->set_position(3, 4);
    require(await([&] {
        std::lock_guard<Layer> lock(*svg);
        return svg->geo.x == 3 && svg->geo.y == 4;
    }), "whole-layer placement did not apply");
    expect_screen(screen, original, 3, 4);
    require(svg->set_matrix(washer, {1, 0, 0, 1, 5, 0}), "edit washer independently of layer placement");
    const auto moved_frame = observe(*svg, moved, restored->generation);
    expect_screen(screen, moved, 3, 4);
    const auto moved_element = svg->render_element(washer, isolated);
    require(moved_element && moved_element->pixels == element->pixels && matches(first, original),
            "element edit or layer placement changed an independent snapshot");

    require(!svg->load_svg("<invalid") && svg->by_id("washer") == washer,
            "failed inline replacement discarded active artwork");
    auto *held_instance = hold.apply(svg);
    require(held_instance != nullptr, "attach held-feed filter");
    edit_and_close_while_held(*svg, gate, washer);
    require(hold.intact, "held filter received an incomplete or contaminated frame");
    remove_filter(*svg, held_instance);
    require(matches(moved_frame, moved) && moved_element->pixels == element->pixels,
            "close invalidated a published layer or element snapshot");
    expect_screen(screen, Pixels{}, 0, 0);
    require(svg->load_svg(art) && !svg->set_matrix(washer, {}) && svg->start() == 0,
            "reopen failed or reused an old part handle");
    observe(*svg, original, moved_frame->generation);
    std::puts("SVG replay verified viewport, layer, filter, element and held-feed snapshots");
}

} // namespace

int main() {
    try {
        replay();
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
