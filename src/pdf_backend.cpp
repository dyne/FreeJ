#include "pdf_backend.h"

#include <poppler-page-renderer.h>

namespace freej {

bool pdfCanRender()
{
    return poppler::page_renderer::can_render();
}

}
