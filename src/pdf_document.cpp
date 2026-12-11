#include "pdf_document.h"

#include <poppler-document.h>
#include <poppler-page.h>
#include <poppler-page-renderer.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <new>
#include <stdexcept>
#include <sys/stat.h>

namespace freej {

struct PdfDocument::State {
    std::unique_ptr<poppler::document> document;
    std::unique_ptr<poppler::page> page;
    PageInfo info;

    bool select(int number, Error& error)
    {
        if (number < 1 || number > document->pages()) {
            error = Error::OutOfRange;
            return false;
        }
        // This is the single conversion from the public one-based index.
        std::unique_ptr<poppler::page> replacement(document->create_page(number - 1));
        if (!replacement) {
            error = Error::UnreadableOrMalformed;
            return false;
        }
        const auto crop = replacement->page_rect(poppler::crop_box);
        if (!std::isfinite(crop.x()) || !std::isfinite(crop.y()) ||
            !std::isfinite(crop.width()) || !std::isfinite(crop.height()) ||
            crop.width() <= 0 || crop.height() <= 0) {
            error = Error::UnreadableOrMalformed;
            return false;
        }
        int rotation = 0;
        switch (replacement->orientation()) {
        case poppler::page::portrait: rotation = 0; break;
        case poppler::page::landscape: rotation = 90; break;
        case poppler::page::upside_down: rotation = 180; break;
        case poppler::page::seascape: rotation = 270; break;
        }
        info = {number, crop.x(), crop.y(), crop.width(), crop.height(), rotation};
        page = std::move(replacement);
        error = Error::None;
        return true;
    }
};

PdfDocument::PdfDocument() = default;
PdfDocument::~PdfDocument() = default;

bool PdfDocument::open(const std::string& path, Error& error)
{
    struct stat status {};
    if (path.find('\0') != std::string::npos) {
        error = Error::UnreadableOrMalformed;
        return false;
    }
    if (stat(path.c_str(), &status) != 0) {
        error = (errno == ENOENT || errno == ENOTDIR) ? Error::Missing : Error::UnreadableOrMalformed;
        return false;
    }
    if (!S_ISREG(status.st_mode)) {
        error = Error::UnreadableOrMalformed;
        return false;
    }
    // Check readability independently of Poppler's parser/lock result.
    const auto closeFile = [](std::FILE* file) { std::fclose(file); };
    std::unique_ptr<std::FILE, decltype(closeFile)> input(std::fopen(path.c_str(), "rb"), closeFile);
    if (!input) {
        error = Error::UnreadableOrMalformed;
        return false;
    }
    auto replacement = std::make_unique<State>();
    replacement->document.reset(poppler::document::load_from_file(path));
    if (!replacement->document) {
        error = Error::UnreadableOrMalformed;
        return false;
    }
    if (replacement->document->is_locked()) {
        error = Error::Locked;
        return false;
    }
    if (replacement->document->pages() <= 0) {
        error = Error::UnreadableOrMalformed;
        return false;
    }
    if (!replacement->select(1, error)) return false;
    state_ = std::move(replacement);
    error = Error::None;
    return true;
}

void PdfDocument::close() { state_.reset(); }
int PdfDocument::pageCount() const { return state_ ? state_->document->pages() : 0; }
PdfDocument::PageInfo PdfDocument::pageInfo() const { return state_ ? state_->info : PageInfo{}; }

bool PdfDocument::selectPage(int oneBasedPage, Error& error)
{
    if (!state_) {
        error = Error::NotOpen;
        return false;
    }
    return state_->select(oneBasedPage, error);
}

std::shared_ptr<const PdfDocument::Frame> PdfDocument::render(int width, int height, Error& error) const
{
    if (!state_) {
        error = Error::NotOpen;
        return {};
    }
    if (width <= 0 || height <= 0 || width > maxDimension || height > maxDimension ||
        std::size_t(width) > maxFrameBytes / sizeof(std::uint32_t) / std::size_t(height)) {
        error = Error::InvalidTarget;
        return {};
    }
    const auto& info = state_->info;
    const bool sideways = info.rotation == 90 || info.rotation == 270;
    const double pageWidth = sideways ? info.cropHeight : info.cropWidth;
    const double pageHeight = sideways ? info.cropWidth : info.cropHeight;
    const double scale = std::min(width / pageWidth, height / pageHeight);
    const double dpi = 72 * scale;
    const double fittedWidth = pageWidth * scale, fittedHeight = pageHeight * scale;
    if (!std::isfinite(dpi) || dpi <= 0 || !std::isfinite(fittedWidth) ||
        !std::isfinite(fittedHeight) || fittedWidth <= 0 || fittedHeight <= 0) {
        error = Error::RenderFailed;
        return {};
    }
    const int rasterWidth = std::clamp(int(std::lround(fittedWidth)), 1, width);
    const int rasterHeight = std::clamp(int(std::lround(fittedHeight)), 1, height);
    // RGB24 rows are padded to four bytes by Splash. Bound that allocation before rendering.
    const std::size_t predictedPitch = (std::size_t(rasterWidth) * 3 + 3) & ~std::size_t(3);
    if (predictedPitch > maxFrameBytes / std::size_t(rasterHeight)) {
        error = Error::InvalidTarget;
        return {};
    }
    try {
        if (!poppler::page_renderer::can_render()) {
            error = Error::RenderFailed;
            return {};
        }
        poppler::page_renderer renderer;
        renderer.set_paper_color(0xffffffff);
        renderer.set_image_format(poppler::image::format_rgb24);
        renderer.set_render_hints(poppler::page_renderer::antialiasing |
                                  poppler::page_renderer::text_antialiasing);
        // Poppler applies CropBox origin and intrinsic page rotation itself. The
        // slice is in oriented output pixels; never pass the PDF crop offsets here.
        const auto image = renderer.render_page(state_->page.get(), dpi, dpi,
            0, 0, rasterWidth, rasterHeight, poppler::rotate_0);
        const int rw = image.width(), rh = image.height(), pitch = image.bytes_per_row();
        if (!image.is_valid() || image.format() != poppler::image::format_rgb24 ||
            !image.const_data() || rw <= 0 || rh <= 0 || rw > width || rh > height ||
            pitch <= 0 || std::size_t(pitch) < std::size_t(rw) * 3 ||
            std::size_t(pitch) > maxFrameBytes / std::size_t(rh)) {
            error = Error::RenderFailed;
            return {};
        }
        auto frame = std::make_shared<Frame>();
        frame->width = width;
        frame->height = height;
        frame->stride = width * int(sizeof(std::uint32_t));
        frame->pixels.resize(std::size_t(width) * std::size_t(height), 0);
        const int left = (width - rw) / 2, top = (height - rh) / 2;
        for (int y = 0; y < rh; ++y) {
            const auto* row = reinterpret_cast<const unsigned char*>(image.const_data()) + std::size_t(y) * pitch;
            auto* out = frame->pixels.data() + std::size_t(y + top) * width + left;
            for (int x = 0; x < rw; ++x) {
                out[x] = 0xff000000u | std::uint32_t(row[3 * x]) << 16 |
                    std::uint32_t(row[3 * x + 1]) << 8 | std::uint32_t(row[3 * x + 2]);
            }
        }
        error = Error::None;
        return frame;
    } catch (const std::bad_alloc&) {
        error = Error::AllocationFailed;
    } catch (const std::length_error&) {
        error = Error::AllocationFailed;
    }
    return {};
}

const char* PdfDocument::errorMessage(Error error)
{
    switch (error) {
    case Error::None: return "No PDF error";
    case Error::Missing: return "PDF file does not exist";
    case Error::UnreadableOrMalformed: return "PDF file is unreadable or malformed";
    case Error::Locked: return "PDF requires a password";
    case Error::OutOfRange: return "PDF page is out of range";
    case Error::NotOpen: return "No PDF document is open";
    case Error::InvalidTarget: return "PDF target exceeds dimension or pixel storage limits";
    case Error::RenderFailed: return "PDF page could not be rasterized";
    case Error::AllocationFailed: return "PDF pixel allocation failed";
    case Error::Cancelled: return "PDF request was superseded or closed";
    }
    return "Unknown PDF error";
}

} // namespace freej
