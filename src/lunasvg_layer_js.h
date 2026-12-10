#ifndef FREEJ_LUNASVG_LAYER_JS_H
#define FREEJ_LUNASVG_LAYER_JS_H

#include <jsapi.h>

extern JSClass svg_layer_class;

bool register_svg_layer(JSContext *cx, JS::HandleObject global, JS::HandleObject layer_prototype,
                        JS::MutableHandleObject node_prototype, JS::MutableHandleObject text_prototype);

#endif
