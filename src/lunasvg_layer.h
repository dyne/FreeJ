#ifndef FREEJ_LUNASVG_LAYER_H
#define FREEJ_LUNASVG_LAYER_H

#include <config.h>
#ifdef WITH_LUNASVG

#include "svg_document.h"

#include <layer.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

class LunaSvgLayer : public Layer {
public:
    LunaSvgLayer();
    ~LunaSvgLayer() override;

    bool init(int width = 0, int height = 0, int bpp = 32) override;
    bool open(const char *file) override;
    void close() override;

    bool load_svg(std::string_view xml);
    freej::SvgDocument::Handle by_id(const std::string &id);
    bool set_matrix(freej::SvgDocument::Handle part, freej::SvgDocument::Matrix matrix);
    std::shared_ptr<const freej::SvgDocument::Frame> render_element(
        freej::SvgDocument::Handle part, freej::SvgDocument::Target target);

    // The binding reads or edits native values here, then publishes them to JS
    // after releasing the drawing lock. The callback must never call JS.
    template<typename Operation>
    void with_svg_document(Operation operation) {
        std::lock_guard lock(drawing_mutex_);
        if (document_)
            operation(*document_);
    }
private:
    bool replace_document(std::string_view xml, const char *filename);
    void *feed() override;

    // Take the Layer lock first when both locks are needed.
    std::mutex drawing_mutex_;
    std::unique_ptr<freej::SvgDocument> document_;
    // Only the Layer worker writes this, through feed() and the filter chain.
    std::vector<std::uint32_t> filter_input_;
};

void register_lunasvg_layer();

#endif
#endif
