#ifndef FREEJ_PDF_LAYER_H
#define FREEJ_PDF_LAYER_H

#include <config.h>
#ifdef WITH_PDF
#include <layer.h>
#include <memory>
#include <string>

// Native local, read-only PDF source. Page numbers are one-based; live page
// requests keep the last ready frame until the replacement finishes.
#if defined(__GNUC__)
class __attribute__((visibility("default"))) PDFLayer : public Layer {
#else
class PDFLayer : public Layer {
#endif
public:
    PDFLayer();
    ~PDFLayer() override;
    bool init(int width = 0, int height = 0, int bpp = 32) override;
    bool open(const char *file) override;
    void close() override;
    int pageCount() const;
    int requestedPage() const;
    int readyPage() const;
    bool setPage(int page);
    // Publishes the exact filtered frame before returning, including when the
    // ordinary producer is stopped. Suitable for deterministic show frames.
    bool setPageSync(int page);
    std::string lastError() const;

private:
#if defined(__GNUC__)
    struct __attribute__((visibility("hidden"))) State;
#else
    struct State;
#endif
    std::unique_ptr<State> state_;
    bool select(int page, bool synchronous);
    void *feed() override;
};

void register_pdf_layer();
#endif
#endif
