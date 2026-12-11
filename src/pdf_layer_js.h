#ifndef FREEJ_PDF_LAYER_JS_H
#define FREEJ_PDF_LAYER_JS_H
#include <jsapi.h>
extern JSClass pdf_layer_class;
bool register_pdf_layer_js(JSContext *cx, JS::HandleObject global, JS::HandleObject layerPrototype);
#endif
