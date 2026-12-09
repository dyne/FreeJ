#include "geo_path_js.h"

#include <algorithm>
#include <js/PropertyDescriptor.h>
#include <new>

namespace freej_path_js {

bool array_length(JSContext *cx, JS::HandleValue value, uint32_t &length) {
  bool is_array;
  if (!JS::IsArrayObject(cx, value, &is_array))
    return false;
  if (!is_array)
    JS_ERROR("expected an array");
  JS::RootedObject array(cx, &value.toObject());
  return JS::GetArrayLength(cx, array, &length);
}

bool dense_element(JSContext *cx, JS::HandleObject array, uint32_t index,
                     JS::MutableHandleValue value) {
  JS::RootedId id(cx);
  JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> desc(cx);
  if (!JS_IndexToId(cx, index, &id) ||
      !JS_GetOwnPropertyDescriptorById(cx, array, id, &desc))
    return false;
  // Inspect own data properties so holes and getters cannot supply coordinates.
  if (desc.get().isNothing() || !desc.get()->isDataDescriptor())
    JS_ERROR("expected dense arrays of point pairs");
  value.set(desc.get()->value());
  return true;
}

namespace {

void finalize_path(JS::GCContext *, JSObject *object) {
  delete JS::GetMaybePtrFromReservedSlot<GeoPath>(object, 0);
}

const JSClassOps path_class_ops = {
  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, finalize_path,
  nullptr, nullptr, nullptr
};
const JSClass path_class = {
  "GeometryPath", JSCLASS_HAS_RESERVED_SLOTS(1), &path_class_ops
};

GeoPath *path_value(JSObject *object) {
  return JS::GetClass(object) == &path_class
    ? JS::GetMaybePtrFromReservedSlot<GeoPath>(object, 0) : nullptr;
}

bool read_path_point(JSContext *cx, JS::HandleValue x, JS::HandleValue y,
                     GeoPath::Point &point) {
  if (!js_get_double(cx, x, point.x) || !js_get_double(cx, y, point.y))
    return false;
  if (point.x < GeoPath::min_coordinate || point.x > GeoPath::max_coordinate ||
      point.y < GeoPath::min_coordinate || point.y > GeoPath::max_coordinate)
    JS_ERROR("path coordinates must be within the signed 16-bit range");
  return true;
}

bool read_path_offset(JSContext *cx, JS::HandleValue value, GeoPath::Point &offset) {
  uint32_t length;
  if (!array_length(cx, value, length))
    return false;
  if (length != 2)
    JS_ERROR("stroke offset must contain exactly two coordinates");
  JS::RootedObject array(cx, &value.toObject());
  JS::RootedValue x(cx), y(cx);
  return dense_element(cx, array, 0, &x) && dense_element(cx, array, 1, &y) &&
         read_path_point(cx, x, y, offset);
}

template<typename Change>
bool update_path(JSContext *cx, JS::HandleObject object, JS::MutableHandleValue result,
                 Change change) {
  auto *path = path_value(object);
  if (!path)
    JS_ERROR("expected a GeometryLayer path receiver");
  try {
    if (!change(*path)) {
      if (!path->has_anchor())
        JS_ERROR("use moveTo to start a contour");
      JS_ERROR("path exceeds the flattening budget");
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  result.setObject(*object);
  return true;
}

JS(path_move_to) {
  JS_CHECK_ARGC(2);
  GeoPath::Point point;
  return read_path_point(cx, argv[0], argv[1], point) &&
         update_path(cx, obj, rval, [point](GeoPath &path) {
           path.move_to(point);
           return true;
         });
}

JS(path_line_to) {
  JS_CHECK_ARGC(2);
  GeoPath::Point point;
  return read_path_point(cx, argv[0], argv[1], point) &&
         update_path(cx, obj, rval, [point](GeoPath &path) { return path.line_to(point); });
}

JS(path_bezier_curve_to) {
  JS_CHECK_ARGC(6);
  GeoPath::Point control1, control2, end;
  return read_path_point(cx, argv[0], argv[1], control1) &&
         read_path_point(cx, argv[2], argv[3], control2) &&
         read_path_point(cx, argv[4], argv[5], end) &&
         update_path(cx, obj, rval, [=](GeoPath &path) {
           return path.cubic_to(control1, control2, end);
         });
}

JS(path_close) {
  return update_path(cx, obj, rval, [](GeoPath &path) { return path.close(); });
}

template<bool tangent, bool distance>
JS(path_sample) {
  JS_CHECK_ARGC(1);
  const auto *path = path_value(obj);
  if (!path)
    JS_ERROR("expected a GeometryLayer path receiver");
  double progress;
  if (!js_get_double(cx, argv[0], progress))
    return false;
  if constexpr (distance)
    progress = path->length() ? progress / path->length() : 0;
  progress = std::clamp(progress, 0.0, 1.0);
  const auto point = tangent ? path->tangent_at(progress) : path->point_at(progress);
  if (!point) {
    rval.setNull();
    return true;
  }
  JS::RootedValueArray<2> coordinates(cx);
  coordinates[0].setDouble(point->x);
  coordinates[1].setDouble(point->y);
  JS::RootedObject array(cx, JS::NewArrayObject(cx, coordinates));
  if (!array)
    return false;
  rval.setObject(*array);
  return true;
}

JS(path_trim);

JS(path_length) {
  const auto *path = path_value(obj);
  if (!path)
    JS_ERROR("expected a GeometryLayer path receiver");
  rval.setDouble(path->length());
  return true;
}

JS(path_contour_count) {
  const auto *path = path_value(obj);
  if (!path) JS_ERROR("expected a GeometryLayer path receiver");
  const auto &segments = path->segments();
  rval.setInt32(std::count_if(segments.begin(), segments.end(), [](const auto &s) { return s.starts_contour; }));
  return true;
}

JS(path_is_closed) {
  const auto *path = path_value(obj);
  if (!path) JS_ERROR("expected a GeometryLayer path receiver");
  const auto &segments = path->segments();
  rval.setBoolean(!segments.empty() && segments.back().closes_contour &&
      std::none_of(segments.begin() + 1, segments.end(), [](const auto &s) { return s.starts_contour; }));
  return true;
}

const JSFunctionSpec path_methods[] = {
  JS_FN("moveTo", js_method<path_move_to>, 2, 0),
  JS_FN("lineTo", js_method<path_line_to>, 2, 0),
  JS_FN("bezierCurveTo", js_method<path_bezier_curve_to>, 6, 0),
  JS_FN("closePath", js_method<path_close>, 0, 0),
  JS_FN("pointAt", (js_method<path_sample<false, false>>), 1, 0),
  JS_FN("pointAtDistance", (js_method<path_sample<false, true>>), 1, 0),
  JS_FN("tangentAt", (js_method<path_sample<true, false>>), 1, 0),
  JS_FN("tangentAtDistance", (js_method<path_sample<true, true>>), 1, 0),
  JS_FN("trim", js_method<path_trim>, 2, 0),
  JS_FN("contourCount", js_method<path_contour_count>, 0, 0),
  JS_FN("isClosed", js_method<path_is_closed>, 0, 0),
  JS_FN("length", js_method<path_length>, 0, 0),
  JS_FS_END
};

bool new_path(JSContext *cx, JS::MutableHandleValue rval, GeoPath path = {}) {
  JS::RootedObject object(cx, JS_NewObject(cx, &path_class));
  if (!object || !JS_DefineFunctions(cx, object, path_methods))
    return false;
  auto *owned = new (std::nothrow) GeoPath(std::move(path));
  if (!owned) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  JS::SetReservedSlot(object, 0, JS::PrivateValue(owned));
  rval.setObject(*object);
  return true;
}

JS(path_trim) {
  const auto *path = path_value(obj);
  if (!path || argc < 2 || argc > 3)
    JS_ERROR("trim requires normalized start, end and optional phase");
  double start, end, phase = 0;
  if (!js_get_double(cx, argv[0], start) || !js_get_double(cx, argv[1], end) ||
      (argc == 3 && !js_get_double(cx, argv[2], phase)))
    return false;
  try {
    auto result = path->trim(start, end, phase);
    if (!result) JS_ERROR("trim exceeds the measured path budget");
    return new_path(cx, rval, std::move(*result));
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
}

} // namespace

JS(create) { return new_path(cx, rval); }

bool read_stroke(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv,
                 Stroke &stroke) {
  JS_CHECK_ARGC(1);
  stroke.path = argv[0].isObject() ? path_value(&argv[0].toObject()) : nullptr;
  if (!stroke.path)
    JS_ERROR("expected a GeometryLayer path");

  double progress = 1.0;
  JS::RootedValue color(cx);
  if (argc > 1 && !argv[1].isUndefined()) {
    if (!argv[1].isObject())
      JS_ERROR("expected a stroke options object");
    JS::RootedObject options(cx, &argv[1].toObject());
    JS::RootedValue end(cx), translation(cx);
    if (!JS_GetProperty(cx, options, "end", &end) ||
        (!end.isUndefined() && !js_get_double(cx, end, progress)) ||
        !JS_GetProperty(cx, options, "offset", &translation) ||
        (!translation.isUndefined() && !read_path_offset(cx, translation, stroke.offset)) ||
        !JS_GetProperty(cx, options, "color", &color))
      return false;
    if (!color.isUndefined() && !color.isNumber())
      JS_ERROR("expected a packed numeric color");
  }

  stroke.end = std::clamp(progress, 0.0, 1.0);
  if (!color.isUndefined())
    stroke.ink = JS::ToUint32(color.toNumber());
  return true;
}

} // namespace freej_path_js
