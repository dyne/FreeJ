#include "lunasvg_layer.h"

#ifdef WITH_LUNASVG

#include "rgba_pixels.h"

#include <factory.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

namespace {

void *make_lunasvg_layer() { return static_cast<Layer *>(new LunaSvgLayer); }

} // namespace

void register_lunasvg_layer() {
    static const int registered = Factory<Layer>::register_instantiator(
        "SVGLayer", "lunasvg", make_lunasvg_layer);
    (void)registered;
}

LunaSvgLayer::LunaSvgLayer() {
    set_name("SVG");
    type = UNKNOWN;
}

LunaSvgLayer::~LunaSvgLayer() {
    close();
}

bool LunaSvgLayer::init(int width, int height, int bpp) {
    // Geometry stores pitch in a uint16_t, and PlutoVG limits either axis to < 32768.
    constexpr int max_width = std::numeric_limits<std::uint16_t>::max() / 4;
    constexpr int max_height = (1 << 15) - 1;
    if (width <= 0 || width > max_width || height <= 0 || height > max_height ||
        (bpp != 0 && bpp != 32))
        return false;
    std::lock_guard<Layer> layer_lock(*this);
    std::lock_guard drawing_lock(drawing_mutex_);
    if (opened || screen || is_running())
        return false;
    return Layer::init(width, height, 32);
}

bool LunaSvgLayer::open(const char *file) {
    if (!file || !*file)
        return false;

    std::error_code status_error;
    if (!std::filesystem::is_regular_file(file, status_error))
        return false;

    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = input.tellg();
    std::string xml;
    if (size <= 0 || static_cast<std::uintmax_t>(size) > freej::SvgDocument::maxXmlBytes ||
        static_cast<std::uintmax_t>(size) > xml.max_size() ||
        size > std::numeric_limits<std::streamsize>::max() || !input.seekg(0))
        return false;
    xml.resize(static_cast<std::size_t>(size));
    if (!input.read(xml.data(), size))
        return false;
    return replace_document(xml, file);
}

bool LunaSvgLayer::load_svg(std::string_view xml) {
    return replace_document(xml, "");
}

bool LunaSvgLayer::replace_document(std::string_view xml, const char *filename) {
    auto candidate = std::make_unique<freej::SvgDocument>();
    if (!candidate->load(xml))
        return false;

    std::lock_guard<Layer> layer_lock(*this);
    std::lock_guard drawing_lock(drawing_mutex_);
    if (!geo.bytesize)
        return false;
    document_ = std::move(candidate);
    set_filename(filename);
    opened = true;
    return true;
}

void LunaSvgLayer::close() {
    // The filter chain can still be using filter_input_. Join without holding
    // either lock, then retire the artwork and the most recent published frame.
    stop();
    std::lock_guard<Layer> layer_lock(*this);
    std::lock_guard drawing_lock(drawing_mutex_);
    clear_frame();
    document_.reset();
    opened = false;
}

freej::SvgDocument::Handle LunaSvgLayer::by_id(const std::string &id) {
    std::lock_guard lock(drawing_mutex_);
    return document_ ? document_->byId(id) : freej::SvgDocument::Handle{};
}

bool LunaSvgLayer::set_matrix(freej::SvgDocument::Handle part, freej::SvgDocument::Matrix matrix) {
    std::lock_guard lock(drawing_mutex_);
    return document_ && document_->setMatrix(part, matrix);
}

std::shared_ptr<const freej::SvgDocument::Frame> LunaSvgLayer::render_element(
    freej::SvgDocument::Handle part, freej::SvgDocument::Target target) {
    std::lock_guard lock(drawing_mutex_);
    return document_ ? document_->renderElement(part, target) : nullptr;
}

void *LunaSvgLayer::feed() {
    std::shared_ptr<const freej::SvgDocument::Frame> frame;
    {
        std::lock_guard lock(drawing_mutex_);
        if (document_)
            frame = document_->render({geo.w, geo.h, freej::SvgDocument::Fit::Contain});
    }
    if (!frame)
        return nullptr;

    // The document owns its cached straight RGBA frame. Filters get a fresh,
    // mutable native-word copy on every feed, including cache hits.
    filter_input_.resize(std::size_t(frame->width) * frame->height);
    for (int y = 0; y < frame->height; ++y) {
        const auto *rgba = frame->pixels.data() + std::size_t(y) * frame->stride;
        auto *row = filter_input_.data() + std::size_t(y) * frame->width;
        for (int x = 0; x < frame->width; ++x, rgba += 4)
            row[x] = freej_pixels::unpack_rgba(rgba);
    }
    return filter_input_.data();
}

#endif
