#ifndef FREEJ_PDF_DOCUMENT_H
#define FREEJ_PDF_DOCUMENT_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#if defined(__GNUC__)
#pragma GCC visibility push(hidden)
#endif
namespace freej {

// Internal, synchronous backend. The owning host serializes access.
// No Poppler types cross this boundary.
class PdfDocument {
public:
    enum class Error { None, Missing, UnreadableOrMalformed, Locked, OutOfRange, NotOpen,
                       InvalidTarget, RenderFailed, AllocationFailed, Cancelled };
    struct PageInfo {
        int number = 0; // One-based, including at the public selection boundary.
        double cropX = 0, cropY = 0, cropWidth = 0, cropHeight = 0;
        int rotation = 0; // Intrinsic clockwise rotation: 0, 90, 180 or 270.
    };
    struct Frame {
        int width = 0, height = 0, stride = 0; // Stride in bytes, top row first.
        std::vector<std::uint32_t> pixels; // Native FreeJ 0xAARRGGBB words.
    };
    // Leaves room for a valid uncached frame above the later 64 MiB cache budget.
    static constexpr std::size_t maxFrameBytes = 128 * 1024 * 1024;
    static constexpr int maxDimension = 16383; // Four-byte pitch fits Layer geometry.

    PdfDocument();
    ~PdfDocument();
    PdfDocument(const PdfDocument&) = delete;
    PdfDocument& operator=(const PdfDocument&) = delete;

    // Stage and validate a replacement, preserving the active document on failure.
    bool open(const std::string& path, Error& error);
    void close();
    int pageCount() const;
    bool selectPage(int oneBasedPage, Error& error);
    PageInfo pageInfo() const;
    // Contain fit on white paper; letterboxing is transparent. Result owns all pixels.
    std::shared_ptr<const Frame> render(int width, int height, Error& error) const;
    static const char* errorMessage(Error error);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace freej
#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
