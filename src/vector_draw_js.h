#pragma once

#include <callbacks_js.h>

#ifdef WITH_CAIRO
class CairoLayer;

bool vector_canvas_write_allowed(JSContext *, CairoLayer &);
JS(vector_layer_draw);
JS(vector_layer_rgba);
JS(vector_layer_export_cue);
JS(vector_layer_cue_frame);
#endif
