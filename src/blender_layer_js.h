#pragma once
#include <jsapi.h>
extern JSClass blender_layer_class;
bool register_blender_layer_js(JSContext*, JS::HandleObject, JS::HandleObject);
