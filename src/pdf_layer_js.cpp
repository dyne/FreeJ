#include "pdf_layer_js.h"
#include <pdf_layer.h>
#include <callbacks_js.h>
#include <factory.h>
#include <cmath>
#include <limits>
#include <new>

namespace {
template<BindingMethod method>
JS(pdf_method) {
    try { return method(cx, obj, argc, argv, rval); }
    catch (const std::bad_alloc &) { JS_ReportOutOfMemory(cx); return false; }
}

bool positive_integer(JSContext *cx, JS::HandleValue value, int &result) {
    double number;
    if (!js_get_double(cx, value, number)) return false;
    if (number <= 0 || number != std::floor(number) || number > std::numeric_limits<int>::max())
        JS_ERROR("PDF dimensions and page numbers must be positive integers within range");
    result = static_cast<int>(number);
    return true;
}

JS(pdf_construct) {
    if (!js_get_owner(cx)) return false;
    JS_CHECK_ARGC(2);
    int width, height;
    if (!positive_integer(cx, argv[0], width) || !positive_integer(cx, argv[1], height)) return false;
    std::unique_ptr<Layer> layer(Factory<Layer>::new_instance("PDFLayer"));
    auto *pdf = dynamic_cast<PDFLayer *>(layer.get());
    if (!pdf || !pdf->init(width, height))
        JS_ERROR("cannot create a PDF layer with the given dimensions");
    js_set_private(obj, pdf);
    return js_own_layer(cx, obj, layer.release());
}

bool native_failure(JSContext *cx, PDFLayer &layer) {
    JS_ReportErrorUTF8(cx, "PDFLayer: %s", layer.lastError().c_str());
    return false;
}

JS(pdf_open) {
    GET_LAYER(PDFLayer);
    JS_CHECK_ARGC(1);
    std::string path;
    if (!js_get_string(cx, argv[0], path)) return false;
    if (path.find('\0') != std::string::npos) JS_ERROR("PDF file path contains a null character");
    if (!lay->open(path.c_str())) return native_failure(cx, *lay);
    rval.setBoolean(true);
    return true;
}

JS(pdf_close) {
    GET_LAYER(PDFLayer);
    lay->close();
    return true;
}

JS(pdf_exact) {
    GET_LAYER(PDFLayer);
    JS_CHECK_ARGC(1);
    int page;
    if (!positive_integer(cx, argv[0], page)) return false;
    if (!lay->setPageSync(page)) return native_failure(cx, *lay);
    rval.setBoolean(true);
    return true;
}

JSP(pdf_count) { GET_LAYER(PDFLayer); vp.setInt32(lay->pageCount()); return true; }
JSP(pdf_ready) { GET_LAYER(PDFLayer); vp.setInt32(lay->readyPage()); return true; }
JSP(pdf_page) { GET_LAYER(PDFLayer); vp.setInt32(lay->requestedPage()); return true; }
JSP(pdf_set_page) {
    try {
        GET_LAYER(PDFLayer);
        int page;
        if (!positive_integer(cx, vp, page)) return false;
        return lay->setPage(page) || native_failure(cx, *lay);
    } catch (const std::bad_alloc &) { JS_ReportOutOfMemory(cx); return false; }
}

JSPropertySpec properties[] = {
    JS_PSG("pageCount", (js_property<&pdf_layer_class, pdf_count>), JSPROP_ENUMERATE),
    JS_PSG("readyPage", (js_property<&pdf_layer_class, pdf_ready>), JSPROP_ENUMERATE),
    JS_PSGS("page", (js_property<&pdf_layer_class, pdf_page>),
                   (js_property<&pdf_layer_class, pdf_set_page, true>), JSPROP_ENUMERATE),
    JS_PS_END
};
JSFunctionSpec methods[] = {
    JS_FN("open", (js_method<pdf_method<pdf_open>, &pdf_layer_class>), 1, 0),
    JS_FN("close", (js_method<pdf_close, &pdf_layer_class>), 0, 0),
    JS_FN("setPageSync", (js_method<pdf_method<pdf_exact>, &pdf_layer_class>), 1, 0),
    JS_FS_END
};
}

JSClass pdf_layer_class = {"PDFLayer", JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
bool register_pdf_layer_js(JSContext *cx, JS::HandleObject global, JS::HandleObject layerPrototype) {
    return JS_InitClass(cx, global, &pdf_layer_class, layerPrototype, "PDFLayer",
        js_construct<&pdf_layer_class, pdf_method<pdf_construct>>, 2,
        properties, methods, nullptr, nullptr) != nullptr;
}
