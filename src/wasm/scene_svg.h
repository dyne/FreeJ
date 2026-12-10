#pragma once

#include "svg_document.h"

#include <js/TypeDecls.h>

namespace freej {

// Each reactor scene owns its assets until close. JS brands the handles before
// passing document and part indices through the private scene bindings.
class SceneSvgAssets {
public:
    explicit SceneSvgAssets(SvgDocument::Target target) : target_(target) {}
    bool create(JSContext *cx, unsigned argc, JS::Value *vp);
    bool access(JSContext *cx, unsigned argc, JS::Value *vp);
    std::shared_ptr<const SvgDocument::Frame> render(JS::HandleValue asset);

private:
    SvgDocument *document(JS::HandleValue asset);
    SvgDocument::Target target_;
    std::vector<std::unique_ptr<SvgDocument>> assets_;
    std::size_t xmlBytes_ = 0;
};

} // namespace freej
