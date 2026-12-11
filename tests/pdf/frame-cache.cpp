#include "pdf_page_controller.h"

#include <climits>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace {
int checks = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
using Controller = freej::PdfPageController;
using Document = freej::PdfDocument;
using Error = Document::Error;
static_assert(std::is_const_v<Controller::FramePtr::element_type>);

struct TemporaryDirectory {
    std::filesystem::path path;
    TemporaryDirectory()
    {
        auto pattern = (std::filesystem::temp_directory_path() / "freej-pdf-cache-XXXXXX").string();
        const auto created = mkdtemp(pattern.data());
        if (!created) throw std::runtime_error("create same-path replacement directory");
        path = created;
    }
    ~TemporaryDirectory() { std::error_code error; std::filesystem::remove_all(path, error); }
};

std::uint32_t center(const Controller::FramePtr& frame)
{
    return frame->pixels[std::size_t(frame->height / 2) * (frame->stride / 4) + frame->width / 2];
}
}

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "fixture directory required");
        const std::filesystem::path fixtures = argv[1];
        Error error = Error::None;
        int renders = 0;
        const auto counted = [&](const Document& document, int width, int height, Error& result) {
            ++renders;
            return document.render(width, height, result);
        };
        Controller controller(1024, counted);
        require(Controller::defaultCacheBytes == 64 * 1024 * 1024, "64 MiB default budget");
        require(controller.cacheBudget() == 1024, "injected tiny budget");
        require(!controller.selectExact(1, 16, 8, error) && error == Error::NotOpen, "closed controller error");
        require(controller.open((fixtures / "two-pages.pdf").string(), error), "open color deck");
        const auto a = controller.selectExact(1, 16, 8, error);
        require(a && center(a) == 0xffff0000 && renders == 1, "A renders red");
        auto b = controller.selectExact(2, 16, 8, error);
        require(b && center(b) == 0xff0000ff && renders == 2, "B renders blue");
        std::weak_ptr<const Document::Frame> evicted = b;
        b.reset();
        require(controller.selectExact(1, 16, 8, error) == a && renders == 2, "A hit reuses allocation");
        auto memory = controller.memory();
        require(memory.cacheBytes == 1024 && memory.cachedFrames == 2, "two frames charge full target storage");
        require(memory.displayedBytes == 512 && memory.displayedSharedWithCacheBytes == 512 &&
                memory.retainedPixelBytes == 1024, "display reference does not duplicate backing buffer");
        require(bool(controller.selectExact(1, 8, 8, error)) && renders == 3, "geometry C renders");
        require(evicted.expired(), "least recently used B allocation released");
        require(controller.memory().cacheBytes == 768, "eviction leaves bounded cache");
        require(controller.selectExact(1, 16, 8, error) == a && renders == 3, "recent A survives eviction");
        require(bool(controller.selectExact(2, 16, 8, error)) && renders == 4, "evicted B renders again");
        require(controller.memory().cacheBytes == 1024, "cache returns to budget");
        const auto resized = controller.selectExact(2, 16, 9, error);
        require(resized && resized->height == 9 && renders == 5, "resize has separate cache key");
        require(controller.selectExact(2, 16, 9, error) == resized && renders == 5, "resized cache hit");
        const auto ready = controller.readyFrame();
        for (const auto& target : {std::pair{0, 8}, {8, -1}, {INT_MAX, 8}, {8192, 8192}})
            require(!controller.selectExact(1, target.first, target.second, error) &&
                    error == Error::InvalidTarget, "invalid target rejected before render");
        require(!controller.selectExact(0, 8, 8, error) && error == Error::OutOfRange, "page zero rejected");
        require(!controller.selectExact(3, 8, 8, error) && error == Error::OutOfRange, "last plus one rejected");
        require(controller.readyFrame() == ready && renders == 5, "invalid input preserves displayed frame");
        const auto overBudget = controller.selectExact(1, 20, 20, error);
        require(overBudget && renders == 6 && center(overBudget) == 0xffff0000, "valid uncached frame above budget");
        memory = controller.memory();
        require(memory.cacheBytes <= 1024 && memory.displayedBytes == 1600 &&
                memory.displayedSharedWithCacheBytes == 0 &&
                memory.retainedPixelBytes == memory.cacheBytes + 1600, "uncached displayed owner counted separately");
        require(controller.selectExact(1, 20, 20, error) != overBudget && renders == 7,
                "uncached selection renders again");
        const auto generation = controller.generation();
        const auto beforeFailedOpen = controller.readyFrame();
        require(!controller.open((fixtures / "absent.pdf").string(), error) && error == Error::Missing,
                "failed replacement reports missing");
        require(controller.generation() == generation && controller.readyFrame() == beforeFailedOpen,
                "failed replacement keeps generation and displayed frame");
        require(controller.selectExact(2, 16, 9, error) == resized && renders == 7,
                "failed replacement keeps cache usable");
        controller.close();
        controller.close();
        require(!controller.pageCount() && !controller.readyFrame() && !controller.memory().retainedPixelBytes,
                "repeated close releases all controller frame owners");
        require(center(a) == 0xffff0000, "borrower retains immutable owned pixels after close");

        TemporaryDirectory temporary;
        const auto samePath = temporary.path / "deck.pdf";
        std::filesystem::copy_file(fixtures / "two-pages.pdf", samePath);
        require(controller.open(samePath.string(), error), "open original same-path deck");
        auto original = controller.selectExact(1, 16, 8, error);
        const auto oldGeneration = controller.generation();
        require(original && center(original) == 0xffff0000 && renders == 8, "original same-path pixels");
        std::filesystem::copy_file(fixtures / "mixed-slides.pdf", samePath,
                                  std::filesystem::copy_options::overwrite_existing);
        require(controller.open(samePath.string(), error), "reopen replaced same-path deck");
        require(controller.generation() != oldGeneration && controller.pageCount() == 6 &&
                !controller.readyFrame() && !controller.memory().cacheBytes, "replacement invalidates all old keys");
        auto replacement = controller.selectExact(1, 16, 8, error);
        require(replacement && replacement != original && center(replacement) == 0xffffffff && renders == 9,
                "same-path replacement renders new pixels");
        require(center(original) == 0xffff0000, "old external frame stays valid");

        int paddedRenders = 0;
        Controller padded(160, [&](const Document& document, int width, int height, Error& result) {
            ++paddedRenders;
            auto frame = std::make_shared<Document::Frame>();
            frame->width = width; frame->height = height; frame->stride = 32;
            frame->pixels.resize(std::size_t(8) * height, 0xff000000u | document.pageInfo().number);
            result = Error::None;
            return frame;
        });
        require(padded.open((fixtures / "two-pages.pdf").string(), error), "open padded-stride renderer");
        require(bool(padded.selectExact(1, 5, 3, error)), "padded frame accepted");
        require(padded.memory().cacheBytes == 96, "charge actual stride times height, not width times four");
        require(bool(padded.selectExact(2, 5, 3, error)) && paddedRenders == 2, "second padded frame renders");
        require(padded.memory().cacheBytes == 96 && padded.memory().cachedFrames == 1, "padding forces eviction");
        require(bool(padded.selectExact(1, 5, 3, error)) && paddedRenders == 3, "padded evicted frame renders again");

        Controller noCache(0, counted);
        require(noCache.open((fixtures / "two-pages.pdf").string(), error), "open zero-budget controller");
        require(bool(noCache.selectExact(1, 16, 8, error)) && renders == 10, "zero budget permits valid frame");
        require(noCache.memory().cacheBytes == 0 && noCache.memory().displayedBytes == 512 &&
                noCache.memory().retainedPixelBytes == 512, "zero budget retains only displayed frame");
        std::cout << "pdf-frame-cache: " << checks << " assertions passed; " << renders
                  << " real renders, " << paddedRenders << " padded renders\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "pdf-frame-cache: assertion " << checks << ": " << error.what() << '\n';
        return 1;
    }
}
