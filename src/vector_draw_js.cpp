#include "vector_draw_js.h"
#ifdef WITH_CAIRO

#include "editor/geometry_cue.h"
#include "geo_path_js.h"
#include "vector_painter.h"
#include <cairo_layer.h>
#include <js/Promise.h>
#include <js/GCAPI.h>
#include <js/experimental/TypedData.h>
#include <cmath>

namespace {

struct DrawingScope;
thread_local DrawingScope *active_drawing = nullptr;
const JSClass target_class = {"VectorDrawing", JSCLASS_HAS_RESERVED_SLOTS(1)};

struct DrawingScope {
  CairoLayer &layer;
  JS::HandleObject target;
  DrawingScope *previous = active_drawing;
  std::unique_ptr<VectorPainter> painter;
  std::size_t operations = 0;
  bool failed = false;

  DrawingScope(CairoLayer &layer, JS::HandleObject object) : layer(layer), target(object) {
    JS::SetReservedSlot(target, 0, JS::PrivateValue(this));
    active_drawing = this;
  }
  void expire() { JS::SetReservedSlot(target, 0, JS::UndefinedValue()); }
  ~DrawingScope() {
    expire();
    active_drawing = previous;
  }
  bool prepare(bool clears_canvas) {
    if (++operations > 65536) return false;
    if (!painter) painter = layer.begin_drawing(clears_canvas);
    return bool(painter);
  }
  cairo_t *style() const { return painter ? painter->context() : layer.cairo; }
};

DrawingScope *drawing_scope(JSContext *cx, JS::HandleObject object) {
  auto *scope = JS::GetClass(object) == &target_class
    ? JS::GetMaybePtrFromReservedSlot<DrawingScope>(object, 0) : nullptr;
  if (!scope) JS_ReportErrorASCII(cx, "drawing target is outside its callback");
  return scope;
}

bool argument(JSContext *cx, JS::HandleValue value, VectorOp op, double &out) {
  if (value.isString()) {
    std::string name;
    if (!js_get_string(cx, value, name)) return false;
    if (const auto style = vector_style_value(op, name)) {
      out = *style;
      return true;
    }
    JS_ERROR("unknown vector style");
  }
  return js_get_double(cx, value, out);
}

bool dash_pattern(JSContext *cx, JS::HandleValue value, std::vector<double> &dashes) {
  uint32_t size;
  if (!freej_path_js::array_length(cx, value, size))
    return false;
  if (size > 32) JS_ERROR("dash pattern exceeds 32 entries");
  JS::RootedObject array(cx, &value.toObject());
  JS::RootedValue item(cx);
  dashes.resize(size);
  for (uint32_t i = 0; i < size; ++i)
    if (!freej_path_js::dense_element(cx, array, i, &item) || !js_get_double(cx, item, dashes[i]))
      return false;
  return true;
}

bool apply(DrawingScope &scope, const VectorCommand &command) {
  return scope.prepare(command.op == VectorOp::clear) && scope.painter->apply(command);
}

template<VectorOp op>
JS(target_method) {
  auto *scope = drawing_scope(cx, obj);
  if (!scope) return false;
  try {
    if constexpr (op == VectorOp::stroke) {
      if (argc && argv[0].isObject()) {
        freej_path_js::Stroke stroke;
        if (argc <= 2 && freej_path_js::read_stroke(cx, argc, argv, stroke) && scope->prepare(false) &&
            scope->painter->stroke_path(*stroke.path, stroke.end, stroke.offset, stroke.ink))
          return true;
        scope->failed = true;
        if (JS_IsExceptionPending(cx)) return false;
        JS_ERROR("invalid measured stroke");
      }
    }
    VectorCommand command{op};
    command.count = argc;
    if (argc <= command.args.size()) {
      bool parsed = true;
      for (unsigned i = 0; i < argc; ++i) {
        const bool ok = op == VectorOp::line_dash && i == 0
            ? dash_pattern(cx, argv[i], command.dashes)
            : argument(cx, argv[i], op, command.args[i]);
        if (!ok) { parsed = false; break; }
      }
      if (parsed && apply(*scope, command)) return true;
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  }
  scope->failed = true;
  if (JS_IsExceptionPending(cx)) return false;
  JS_ReportErrorUTF8(cx, "invalid VectorLayer drawing operation: %s", vector_spec(op).name.data());
  return false;
}

JS(target_path) {
  auto *scope = drawing_scope(cx, obj);
  if (!scope) return false;
  if (freej_path_js::create(cx, obj, argc, argv, rval)) return true;
  scope->failed = true;
  return false;
}

JS(target_set_color) {
  if (argc == 1 || argc == 2) {
    JS::RootedValueArray<4> channels(cx);
    for (unsigned i = 0; i < 3; ++i) channels[i].set(argv[0]);
    channels[3].set(argc == 1 ? JS::Int32Value(255) : argv[1].get());
    return target_method<VectorOp::color>(cx, obj, channels.length(), channels, rval);
  }
  return target_method<VectorOp::color>(cx, obj, argc, argv, rval);
}

template<VectorOp op, bool set>
bool style_property(JSContext *cx, unsigned argc, JS::Value *frame) {
  auto args = JS::CallArgsFromVp(argc, frame);
  if (!args.thisv().isObject()) JS_ERROR("expected scoped VectorLayer drawing target");
  JS::RootedObject target(cx, &args.thisv().toObject());
  if constexpr (set) {
    args.rval().setUndefined();
    return target_method<op>(cx, target, argc, args, args.rval());
  }
  auto *scope = drawing_scope(cx, target);
  if (!scope) return false;
  if constexpr (op == VectorOp::line_width) args.rval().setDouble(cairo_get_line_width(scope->style()));
  if constexpr (op == VectorOp::fill_rule) args.rval().setInt32(cairo_get_fill_rule(scope->style()));
  if constexpr (op == VectorOp::line_cap) {
    const char *names[] = {"butt", "round", "square"};
    auto *name = JS_NewStringCopyZ(cx, names[cairo_get_line_cap(scope->style())]);
    if (!name) return false;
    args.rval().setString(name);
  }
  if constexpr (op == VectorOp::line_join) {
    const char *names[] = {"miter", "round", "bevel"};
    auto *name = JS_NewStringCopyZ(cx, names[cairo_get_line_join(scope->style())]);
    if (!name) return false;
    args.rval().setString(name);
  }
  if constexpr (op == VectorOp::miter_limit)
    args.rval().setDouble(cairo_get_miter_limit(scope->style()));
  if constexpr (op == VectorOp::dash_offset) {
    double offset = 0;
    cairo_get_dash(scope->style(), nullptr, &offset);
    args.rval().setDouble(offset);
  }
  return true;
}

#define VECTOR_TARGET(name, op, args) JS_FN(name, (js_method<target_method<VectorOp::op>>), args, 0)
const JSFunctionSpec target_methods[] = {
  VECTOR_TARGET("clear", clear, 0),
  VECTOR_TARGET("color", color, 1),
  JS_FN("set_color", js_method<target_set_color>, 1, 0),
  JS_FN("path", js_method<target_path>, 0, 0),
  VECTOR_TARGET("beginPath", begin_path, 0),
  VECTOR_TARGET("moveTo", move, 2),
  VECTOR_TARGET("lineTo", line, 2),
  VECTOR_TARGET("quadraticCurveTo", quadratic, 4),
  VECTOR_TARGET("bezierCurveTo", cubic, 6),
  VECTOR_TARGET("closePath", close_path, 0),
  VECTOR_TARGET("rect", rect, 4),
  VECTOR_TARGET("arc", arc, 5),
  VECTOR_TARGET("fill", fill, 0),
  VECTOR_TARGET("stroke", stroke, 0),
  VECTOR_TARGET("fillRect", fill_rect, 4),
  VECTOR_TARGET("circle_fill", circle_fill, 3),
  VECTOR_TARGET("translate", translate, 2),
  VECTOR_TARGET("scale", scale, 2),
  VECTOR_TARGET("rotate", rotate, 1),
  VECTOR_TARGET("save", save, 0),
  VECTOR_TARGET("restore", restore, 0),
  VECTOR_TARGET("setFillRule", fill_rule, 1),
  VECTOR_TARGET("setLineWidth", line_width, 1),
  VECTOR_TARGET("setLineCap", line_cap, 1),
  VECTOR_TARGET("push_color", push_color, 0),
  VECTOR_TARGET("pop_color", pop_color, 0),
  VECTOR_TARGET("trimStroke", trim_stroke, 2),
  VECTOR_TARGET("setLineJoin", line_join, 1),
  VECTOR_TARGET("setMiterLimit", miter_limit, 1),
  VECTOR_TARGET("setLineDash", line_dash, 1),
  VECTOR_TARGET("setDashOffset", dash_offset, 1),
  VECTOR_TARGET("transform", transform, 6),
  VECTOR_TARGET("clip", clip, 0),
  VECTOR_TARGET("beginGroup", begin_group, 0),
  VECTOR_TARGET("endGroup", end_group, 0),
  VECTOR_TARGET("beginMask", begin_mask, 0),
  VECTOR_TARGET("endMask", end_mask, 0),
  VECTOR_TARGET("beginLinearGradient", linear_gradient, 4),
  VECTOR_TARGET("beginRadialGradient", radial_gradient, 6),
  VECTOR_TARGET("addGradientStop", gradient_stop, 2),
  VECTOR_TARGET("useGradient", use_gradient, 0),
  VECTOR_TARGET("erase", erase, 0),
  VECTOR_TARGET("blurMask", blur_mask, 1),
  JS_FS_END
};
#undef VECTOR_TARGET

#define VECTOR_STYLE(name, op) JS_PSGS(name, (style_property<VectorOp::op, false>), (style_property<VectorOp::op, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT)
const JSPropertySpec target_styles[] = {
  VECTOR_STYLE("fillStyle", fill_rule),
  VECTOR_STYLE("fillRule", fill_rule),
  VECTOR_STYLE("lineWidth", line_width),
  VECTOR_STYLE("lineCap", line_cap),
  VECTOR_STYLE("lineJoin", line_join),
  VECTOR_STYLE("miterLimit", miter_limit),
  VECTOR_STYLE("dashOffset", dash_offset),
  JS_PS_END
};
#undef VECTOR_STYLE

bool synchronous_result(JSContext *cx, JS::HandleValue result) {
  if (!result.isObject()) return true;
  JS::RootedObject object(cx, &result.toObject());
  if (JS::IsPromiseObject(object)) JS_ERROR("draw callbacks must finish synchronously");
  JS::RootedValue then(cx);
  if (!JS_GetProperty(cx, object, "then", &then)) return false;
  if (then.isObject() && JS::IsCallable(&then.toObject())) JS_ERROR("draw callbacks must finish synchronously");
  return true;
}

} // namespace

bool vector_canvas_write_allowed(JSContext *cx, CairoLayer &layer) {
  for (auto *scope = active_drawing; scope; scope = scope->previous) {
    if (&scope->layer == &layer) {
      scope->failed = true;
      JS_ERROR("use the scoped drawing target inside draw()");
    }
  }
  return true;
}

JS(vector_layer_draw) {
  GET_LAYER(CairoLayer);
  if (!vector_canvas_write_allowed(cx, *lay)) return false;
  if (argc != 1 || !argv[0].isObject() || !JS::IsCallable(&argv[0].toObject()))
    JS_ERROR("draw requires one synchronous callback");
  JS::RootedObject target(cx, JS_NewObject(cx, &target_class));
  if (!target || !JS_DefineFunctions(cx, target, target_methods) || !JS_DefineProperties(cx, target, target_styles))
    return false;
  DrawingScope scope(*lay, target);
  JS::RootedValue argument(cx, JS::ObjectValue(*target)), result(cx);
  if (!JS::Call(cx, JS::UndefinedHandleValue, argv[0], JS::HandleValueArray(argument), &result))
    return false;
  scope.expire();
  if (!synchronous_result(cx, result)) return false;
  if (scope.failed) JS_ERROR("drawing contains a rejected operation");
  if (scope.painter && !lay->publish_drawing(*scope.painter))
    JS_ERROR("could not publish drawing (ensure save and restore are balanced)");
  return true;
}

JS(vector_layer_rgba) {
  GET_LAYER(CairoLayer);
  std::string alpha;
  if (argc != 1) JS_ERROR("rgba requires straight or premultiplied alpha");
  if (!js_get_string(cx, argv[0], alpha)) return false;
  if (alpha != "straight" && alpha != "premultiplied")
    JS_ERROR("rgba requires straight or premultiplied alpha");

  const auto width = lay->geo.w, height = lay->geo.h;
  JS::RootedObject pixels(cx, JS_NewUint8Array(cx, std::size_t(width) * height * 4));
  if (!pixels) return false;
  {
    JS::AutoCheckCannotGC no_gc;
    bool shared = false;
    auto *bytes = JS_GetUint8ArrayData(pixels, &shared, no_gc);
    lay->copy_rgba(bytes, alpha == "premultiplied");
  }
  JS::RootedObject result(cx, JS_NewPlainObject(cx));
  JS::RootedString association(cx, JS_NewStringCopyN(cx, alpha.data(), alpha.size()));
  if (!result || !association) return false;
  JS::RootedValue mode(cx, JS::StringValue(association)), data(cx, JS::ObjectValue(*pixels));
  JS::RootedValue w(cx, JS::Int32Value(width)), h(cx, JS::Int32Value(height)), stride(cx, JS::Int32Value(width * 4));
  if (!JS_DefineProperty(cx, result, "width", w, JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "height", h, JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "stride", stride, JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "alpha", mode, JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "pixels", data, JSPROP_ENUMERATE))
    return false;
  rval.setObject(*result);
  return true;
}

JS(vector_layer_export_cue) {
  if (argc != 2)
    JS_ERROR("exportCue requires a project-relative path and a JSON cue string");
  std::string path, text;
  if (!js_get_string(cx, argv[0], path) || !js_get_string(cx, argv[1], text)) return false;
  try {
    const auto digest = freej_edit::export_geometry_cue(freej_edit::geometry_cue_path(path), text,
                                                       freej_edit::CueKind::vector);
    JS::RootedString result(cx, JS_NewStringCopyN(cx, digest.data(), digest.size()));
    if (!result) return false;
    rval.setString(result);
    return true;
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
    return false;
  }
}

JS(vector_layer_cue_frame) {
  GET_LAYER(CairoLayer);
  if (!vector_canvas_write_allowed(cx, *lay)) return false;
  if (argc != 4) JS_ERROR("cueFrame requires path, SHA-256 identity, frame and layer indices");
  std::string path, digest;
  if (!js_get_string(cx, argv[0], path) || !js_get_string(cx, argv[1], digest)) return false;
  double frame, layer;
  if (!js_get_double(cx, argv[2], frame) || !js_get_double(cx, argv[3], layer)) return false;
  if (frame < 0 || frame > 4095 || layer < 0 || layer > 7 || std::trunc(frame) != frame || std::trunc(layer) != layer)
    JS_ERROR("expected bounded frame and layer indices");
  try {
    const auto cue = freej_edit::load_geometry_cue(freej_edit::geometry_cue_path(path), digest);
    if (cue.kind != freej_edit::CueKind::vector || lay->geo.w != cue.width || lay->geo.h != cue.height)
      JS_ERROR("expected a vector cue matching the VectorLayer canvas");
    auto painter = lay->begin_drawing(true, false);
    if (!painter || !cue.paint_vector(frame, layer, *painter) || !lay->publish_drawing(*painter))
      JS_ERROR("could not publish vector cue frame");
    return true;
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
    return false;
  }
}

#endif
