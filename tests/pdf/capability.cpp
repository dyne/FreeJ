#include <config.h>
#include "pdf_backend.h"

#include <cstdio>

#ifndef WITH_PDF
#error The PDF capability test requires WITH_PDF
#endif

int main()
{
    if (!freej::pdfCanRender()) {
        std::fputs("Poppler has no usable Splash raster backend\n", stderr);
        return 1;
    }
    std::puts("PDF capability has a linked raster backend");
}
