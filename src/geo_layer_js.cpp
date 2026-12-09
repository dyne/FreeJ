/*  FreeJ
 *  (c) Copyright 2001-2005 Denis Roio aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 2 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * "$Id: freej.cpp 654 2005-08-18 16:52:47Z jaromil $"
 *
 */

#include <callbacks_js.h>
#include <jsparser_data.h>
#include <config.h>
#include <geo_layer.h>
#include "editor/geometry_cue.h"
#include <algorithm>
#include <cmath>
#include <js/Promise.h>
#include <limits>
#include <new>

#include "geo_path_js.h"

DECLARE_CLASS("GeometryLayer", geometry_layer_class);

namespace {
using freej_path_js::array_length;
using freej_path_js::dense_element;
using freej_path_js::Stroke;
using freej_path_js::read_stroke;

JS(geometry_layer_stroke);
JS(geometry_layer_draw);
JS(geometry_layer_export_cue);
JS(geometry_layer_cue_frame);

// Script calls share one owner thread. Reentrant calls can arrive through
// another wrapper/realm, so key the guard by native layer throughout the stack.
struct DrawingScope;
thread_local DrawingScope *active_drawing = nullptr;

struct DrawingScope {
  GeoLayer &layer;
  JS::HandleObject target;
  GeoDrawing drawing;
  const uint32_t ink;
  bool failed = false;
  DrawingScope *previous;

  DrawingScope(GeoLayer &layer, JS::HandleObject target)
    : layer(layer), target(target), ink(layer.get_color()), previous(active_drawing) {
    JS::SetReservedSlot(target, 0, JS::PrivateValue(this));
    active_drawing = this;
  }
  void expire() { JS::SetReservedSlot(target, 0, JS::UndefinedValue()); }
  ~DrawingScope() {
    expire();
    active_drawing = previous;
  }
};

template<BindingMethod method>
JS(guard_canvas_write) {
  GET_LAYER(GeoLayer);
  for (auto *scope = active_drawing; scope; scope = scope->previous) {
    if (&scope->layer == lay) {
      scope->failed = true;
      JS_ERROR("use the scoped drawing target inside draw()");
    }
  }
  return method(cx, obj, argc, argv, rval);
}

template<BindingMethod method>
bool canvas_write(JSContext *cx, unsigned argc, JS::Value *frame) {
  return js_method<guard_canvas_write<method>, &geometry_layer_class>(cx, argc, frame);
}
}

////////////////////////////////
// Geometry Layer methods

JSFunctionSpec geometry_layer_methods[] = {
  ENTRY_METHODS(geometry_layer_class)  ,
  JS_FN("clear", canvas_write<geometry_layer_clear>, 0, 0),
  JS_FN("color", canvas_write<geometry_layer_color>, 4, 0),
  JS_FN("pixel", canvas_write<geometry_layer_pixel>, 2, 0),
  JS_FN("hline", canvas_write<geometry_layer_hline>, 3, 0),
  JS_FN("vline", canvas_write<geometry_layer_vline>, 3, 0),
  JS_FN("rectangle", canvas_write<geometry_layer_rectangle>, 4, 0),
  JS_FN("rectangle_fill", canvas_write<geometry_layer_rectangle_fill>, 4, 0),
  JS_FN("line", canvas_write<geometry_layer_line>, 4, 0),
  JS_FN("aaline", canvas_write<geometry_layer_aaline>, 4, 0),
  JS_FN("circle", canvas_write<geometry_layer_circle>, 3, 0),
  JS_FN("aacircle", canvas_write<geometry_layer_aacircle>, 3, 0),
  JS_FN("circle_fill", canvas_write<geometry_layer_circle_fill>, 3, 0),
  JS_FN("ellipse", canvas_write<geometry_layer_ellipse>, 4, 0),
  JS_FN("aaellipse", canvas_write<geometry_layer_aaellipse>, 4, 0),
  JS_FN("ellipse_fill", canvas_write<geometry_layer_ellipse_fill>, 4, 0),
  JS_FN("pie", canvas_write<geometry_layer_pie>, 5, 0),
  JS_FN("pie_fill", canvas_write<geometry_layer_pie_fill>, 5, 0),
  JS_FN("trigon", canvas_write<geometry_layer_trigon>, 6, 0),
  JS_FN("aatrigon", canvas_write<geometry_layer_aatrigon>, 6, 0),
  JS_FN("trigon_fill", canvas_write<geometry_layer_trigon_fill>, 6, 0),
  JS_FN("polyline", canvas_write<geometry_layer_polyline>, 1, 0),
  JS_FN("polygon", canvas_write<geometry_layer_polygon>, 1, 0),
  JS_FN("polygon_fill", canvas_write<geometry_layer_polygon_fill>, 1, 0),
  JS_FN("bezier", canvas_write<geometry_layer_bezier>, 2, 0),
  JS_FN("path", (js_method<freej_path_js::create, &geometry_layer_class>), 0, 0),
  JS_FN("stroke", canvas_write<geometry_layer_stroke>, 1, 0),
  JS_FN("draw", canvas_write<geometry_layer_draw>, 1, 0),
  JS_FN("exportCue", (js_method<geometry_layer_export_cue, &geometry_layer_class>), 2, 0),
  JS_FN("cueFrame", canvas_write<geometry_layer_cue_frame>, 4, 0),
  JS_FS_END
};

// bool fun(JSContext *cx, JSObject *obj, unsigned argc, JS::Value *argv, JS::Value *rval)
JS_CONSTRUCTOR("GeometryLayer",geometry_layer_constructor,GeoLayer);  

/// color handling, a macro and some overloading tricks
#define OPTIONAL_COLOR_ARG(num) \
  uint32_t color; \
  if( argc>=(num+1) ) { \
    if((argv[num]).isDouble()) \
      color = (uint32_t) argv[num].toDouble(); \
    else \
      color = (uint32_t) ((argv[num]).toInt32()); \
  } else \
    color = lay->get_color();

JS(geometry_layer_clear) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);  

  GET_LAYER(GeoLayer);
  lay->clear();

  return true;
}

JS(geometry_layer_color) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(1);
  
  GET_LAYER(GeoLayer);

  // color accepts arguments in many ways
  // R,G,B,A or R,G,B or the whole 32bit value
  if (argc == 1) {
    JS_PROP_INT(hex, argv[0]);
    lay->set_color(hex);
    return true;
  }
  JS_CHECK_ARGC(3);
  uint16_t r, g, b, a = 0xff;
  if (!JS::ToUint16(cx, argv[0], &r) || !JS::ToUint16(cx, argv[1], &g) ||
      !JS::ToUint16(cx, argv[2], &b) || (argc == 4 && !JS::ToUint16(cx, argv[3], &a)))
    return false;
  lay->set_color(r, g, b, a);

  return true;
}

JS(geometry_layer_pixel) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);  


  JS_CHECK_ARGC(2);

  GET_LAYER(GeoLayer);
  
  uint16_t x,y;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y))
    return false;
  OPTIONAL_COLOR_ARG(2);

  lay->pixel(x, y, color);

  return true;
}
JS(geometry_layer_hline) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);  


  
  JS_CHECK_ARGC(3);

  GET_LAYER(GeoLayer);

  uint16_t x1,x2,y;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &x2) ||
      !JS::ToUint16(cx, argv[2], &y))
    return false;
  OPTIONAL_COLOR_ARG(3);


  lay->hline(x1, x2, y, color);

  return true;
}
JS(geometry_layer_vline) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);


  JS_CHECK_ARGC(3);

  GET_LAYER(GeoLayer);

  uint16_t x,y1,y2;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &y2))
    return false;
  OPTIONAL_COLOR_ARG(3);


  
  lay->vline(x, y1, y2, color);

  return true;
}

JS(geometry_layer_rectangle) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);


  JS_CHECK_ARGC(4);

  GET_LAYER(GeoLayer);

  uint16_t x1,x2,y1,y2;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &x2) ||
      !JS::ToUint16(cx, argv[3], &y2))
    return false;
//uint32_t col;
  OPTIONAL_COLOR_ARG(4);

  lay->rectangle(x1, y1, x2, y2, color);

  return true;
}

JS(geometry_layer_rectangle_fill) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);


  JS_CHECK_ARGC(4);

  GET_LAYER(GeoLayer);

  uint16_t x1,x2,y1,y2;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &x2) ||
      !JS::ToUint16(cx, argv[3], &y2))
    return false;
//uint32_t col;
  OPTIONAL_COLOR_ARG(4);


  lay->rectangle_fill(x1, y1, x2, y2, color);

  return true;
}

JS(geometry_layer_line) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);


  JS_CHECK_ARGC(4);

  GET_LAYER(GeoLayer);

  uint16_t x1,x2,y1,y2;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &x2) ||
      !JS::ToUint16(cx, argv[3], &y2))
    return false;
  OPTIONAL_COLOR_ARG(4);


  lay->line(x1, y1, x2, y2, color);

  return true;
}
JS(geometry_layer_aaline) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(4);

  GET_LAYER(GeoLayer);

  uint16_t x1,x2,y1,y2;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &x2) ||
      !JS::ToUint16(cx, argv[3], &y2))
    return false;
  OPTIONAL_COLOR_ARG(4);

  lay->aaline(x1, y1, x2, y2, color);

  return true;
}
JS(geometry_layer_circle) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__); 

  JS_CHECK_ARGC(3); 

  GET_LAYER(GeoLayer);

  uint16_t x,y,r;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &r))
    return false;
  OPTIONAL_COLOR_ARG(3);


  lay->circle(x, y, r, color);
  return true;
}
JS(geometry_layer_aacircle) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(3);

  GET_LAYER(GeoLayer);

  uint16_t x,y,r;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &r))
    return false;
  OPTIONAL_COLOR_ARG(3);


  lay->aacircle(x, y, r, color);

  return true;
}
JS(geometry_layer_circle_fill) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(3);

  GET_LAYER(GeoLayer);

  uint16_t x,y,r;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &r))
    return false;
  OPTIONAL_COLOR_ARG(3);


  lay->circle_fill(x, y, r, color);

  return true;
}

JS(geometry_layer_ellipse) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(4);

  GET_LAYER(GeoLayer);

  uint16_t x,y,rx,ry;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &rx) ||
      !JS::ToUint16(cx, argv[3], &ry))
    return false;
  OPTIONAL_COLOR_ARG(4);


  lay->ellipse(x, y, rx, ry, color);
  return true;
}
JS(geometry_layer_aaellipse) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(4);

  GET_LAYER(GeoLayer);

  uint16_t x,y,rx,ry;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &rx) ||
      !JS::ToUint16(cx, argv[3], &ry))
    return false;
  OPTIONAL_COLOR_ARG(4);


  lay->aaellipse(x, y, rx, ry, color);
  return true;
}
JS(geometry_layer_ellipse_fill) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(4);

  GET_LAYER(GeoLayer);

  uint16_t x,y,rx,ry;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &rx) ||
      !JS::ToUint16(cx, argv[3], &ry))
    return false;
  OPTIONAL_COLOR_ARG(4);


  lay->ellipse_fill(x, y, rx, ry, color);

  return true;
}
JS(geometry_layer_pie) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(5);

  GET_LAYER(GeoLayer);

  uint16_t x,y,rad,start,end;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &rad) ||
      !JS::ToUint16(cx, argv[3], &start) ||
      !JS::ToUint16(cx, argv[4], &end))
    return false;
  OPTIONAL_COLOR_ARG(5);


  lay->pie(x, y, rad, start, end, color);

  return true;
}
JS(geometry_layer_pie_fill) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(5);

  GET_LAYER(GeoLayer);

  uint16_t x,y,rad,start,end;
  if (!JS::ToUint16(cx, argv[0], &x) ||
      !JS::ToUint16(cx, argv[1], &y) ||
      !JS::ToUint16(cx, argv[2], &rad) ||
      !JS::ToUint16(cx, argv[3], &start) ||
      !JS::ToUint16(cx, argv[4], &end))
    return false;
  OPTIONAL_COLOR_ARG(5);


  lay->pie_fill(x, y, rad, start, end, color);

  return true;
}
JS(geometry_layer_trigon) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(6);

  GET_LAYER(GeoLayer);

  uint16_t x1,y1,x2,y2,x3,y3;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &x2) ||
      !JS::ToUint16(cx, argv[3], &y2) ||
      !JS::ToUint16(cx, argv[4], &x3) ||
      !JS::ToUint16(cx, argv[5], &y3))
    return false;
  OPTIONAL_COLOR_ARG(6);


  lay->trigon(x1, y1, x2, y2, x3, y3, color);

  return true;
}
JS(geometry_layer_aatrigon) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(6);

  GET_LAYER(GeoLayer);

  uint16_t x1,y1,x2,y2,x3,y3;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &x2) ||
      !JS::ToUint16(cx, argv[3], &y2) ||
      !JS::ToUint16(cx, argv[4], &x3) ||
      !JS::ToUint16(cx, argv[5], &y3))
    return false;
  OPTIONAL_COLOR_ARG(6);


  lay->aatrigon(x1, y1, x2, y2, x3, y3, color);

  return true;
}
JS(geometry_layer_trigon_fill) {
  //  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JS_CHECK_ARGC(6);

  GET_LAYER(GeoLayer);

  uint16_t x1,y1,x2,y2,x3,y3;
  if (!JS::ToUint16(cx, argv[0], &x1) ||
      !JS::ToUint16(cx, argv[1], &y1) ||
      !JS::ToUint16(cx, argv[2], &x2) ||
      !JS::ToUint16(cx, argv[3], &y2) ||
      !JS::ToUint16(cx, argv[4], &x3) ||
      !JS::ToUint16(cx, argv[5], &y3))
    return false;
  OPTIONAL_COLOR_ARG(6);


  lay->trigon_fill(x1, y1, x2, y2, x3, y3, color);

  return true;
}
namespace {

constexpr uint32_t max_contour_points = 1024;
// Keep the native sampler's powers representable even near the last point.
constexpr uint32_t max_bezier_points = 16;
constexpr uint32_t max_bezier_steps = 4096;
constexpr uint32_t max_bezier_work = 1u << 20;

struct Contour {
  std::vector<int16_t> x;
  std::vector<int16_t> y;
};

bool integer_in_range(JS::HandleValue value, double minimum, double maximum) {
  if (!value.isNumber())
    return false;
  const double number = value.toNumber();
  return number >= minimum && number <= maximum && std::trunc(number) == number;
}

bool contour_coord(JSContext *cx, JS::HandleObject pair, uint32_t index, int16_t &out) {
  JS::RootedValue coord(cx);
  if (!dense_element(cx, pair, index, &coord))
    return false;
  if (!integer_in_range(coord, std::numeric_limits<int16_t>::min(),
                        std::numeric_limits<int16_t>::max()))
    JS_ERROR("coordinates must be signed 16-bit integers");
  out = static_cast<int16_t>(coord.toNumber());
  return true;
}

bool read_contour(JSContext *cx, JS::HandleValue points, uint32_t minimum,
                  uint32_t steps, Contour &contour) {
  uint32_t count;
  if (!array_length(cx, points, count))
    return false;
  if (count < minimum || count > (steps ? max_bezier_points : max_contour_points))
    JS_ERROR("point count is out of range");
  // The kernel makes count * steps + 1 samples, with quadratic work per sample.
  if (steps && steps > (max_bezier_work / count / count - 1) / count)
    JS_ERROR("point count and steps exceed the Bézier sampling budget");

  try {
    contour.x.resize(count);
    contour.y.resize(count);
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  JS::RootedObject array(cx, &points.toObject()), pair(cx);
  JS::RootedValue element(cx);
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t length;
    if (!dense_element(cx, array, i, &element) || !array_length(cx, element, length))
      return false;
    if (length != 2)
      JS_ERROR("each point must contain exactly two coordinates");
    pair = &element.toObject();
    if (!contour_coord(cx, pair, 0, contour.x[i]) ||
        !contour_coord(cx, pair, 1, contour.y[i]))
      return false;
  }
  return true;
}

bool contour_color(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv,
                   unsigned index, uint32_t default_ink, uint32_t &color) {
  if (argc <= index) {
    color = default_ink;
    return true;
  }
  if (!argv[index].isNumber())
    JS_ERROR("expected a packed numeric color");
  color = JS::ToUint32(argv[index].toNumber());
  return true;
}

using ContourDraw = int (GeoLayer::*)(int16_t *, int16_t *, int, uint32_t);

bool draw_contour(JSContext *cx, GeoLayer &layer, unsigned argc,
                  const JS::HandleValueArray &argv, uint32_t minimum, ContourDraw draw) {
  Contour contour;
  uint32_t color;
  if (!read_contour(cx, argv[0], minimum, 0, contour) ||
      !contour_color(cx, argc, argv, 1, layer.get_color(), color))
    return false;
  if ((layer.*draw)(contour.x.data(), contour.y.data(), int(contour.x.size()), color) < 0)
    JS_ERROR("could not draw contour");
  return true;
}

JS(geometry_layer_stroke) {
  GET_LAYER(GeoLayer);
  Stroke stroke;
  if (!read_stroke(cx, argc, argv, stroke))
    return false;
  if (lay->stroke(*stroke.path, stroke.end, stroke.offset, stroke.ink.value_or(lay->get_color())) < 0)
    JS_ERROR("could not stroke path");
  return true;
}

const JSClass target_class = {"GeometryDrawing", JSCLASS_HAS_RESERVED_SLOTS(1)};

using Kind = GeoDrawing::Kind;
template<Kind kind, unsigned coords>
bool record_mark(JSContext *cx, DrawingScope &scope, unsigned argc, const JS::HandleValueArray &argv) {
  if (argc < coords || argc > coords + 1 || (kind == Kind::clear && !argc))
    JS_ERROR("invalid drawing argument count");
  GeoDrawing::Mark mark{kind, scope.ink};
  if (argc > coords) {
    if (!argv[coords].isNumber())
      JS_ERROR("expected a packed numeric color");
    mark.color = JS::ToUint32(argv[coords].toNumber());
  }
  int16_t *fields[] = {&mark.x, &mark.y, &mark.x2, &mark.y2};
  for (unsigned i = 0; i < coords; ++i) {
    if (!integer_in_range(argv[i], kind == Kind::circle_fill && i == 2 ? 0 : -32768, 32767))
      JS_ERROR("expected signed 16-bit pixel coordinates and a nonnegative radius");
    *fields[i] = static_cast<int16_t>(argv[i].toNumber());
  }
  if (!scope.drawing.append(mark))
    JS_ERROR("drawing exceeds the raster mark limit");
  return true;
}

bool record_polyline(JSContext *cx, DrawingScope &scope, unsigned argc, const JS::HandleValueArray &argv) {
  if (argc < 1 || argc > 2)
    JS_ERROR("expected points and an optional color");
  Contour contour;
  uint32_t ink;
  if (!read_contour(cx, argv[0], 2, 0, contour) ||
      !contour_color(cx, argc, argv, 1, scope.ink, ink))
    return false;
  for (size_t i = 1; i < contour.x.size(); ++i) {
    if (!scope.drawing.append({Kind::line, ink, contour.x[i - 1], contour.y[i - 1],
                               contour.x[i], contour.y[i]}))
      JS_ERROR("drawing exceeds the raster mark limit");
  }
  return true;
}

bool record_stroke(JSContext *cx, DrawingScope &scope, unsigned argc, const JS::HandleValueArray &argv) {
  if (argc > 2)
    JS_ERROR("expected path and optional stroke options");
  Stroke stroke;
  if (!read_stroke(cx, argc, argv, stroke))
    return false;
  if (!scope.drawing.stroke(*stroke.path, stroke.end, stroke.offset, stroke.ink.value_or(scope.ink)))
    JS_ERROR("stroke exceeds the raster bounds or drawing mark limit");
  return true;
}

template<auto record>
JS(target_method) {
  auto *scope = JS::GetClass(obj) == &target_class
    ? JS::GetMaybePtrFromReservedSlot<DrawingScope>(obj, 0) : nullptr;
  if (!scope)
    JS_ERROR("drawing target is outside its callback");
  try {
    if (record(cx, *scope, argc, argv))
      return true;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  }
  scope->failed = true;
  return false;
}

const JSFunctionSpec target_methods[] = {
  JS_FN("clear", (js_method<target_method<record_mark<Kind::clear, 0>>>), 1, 0),
  JS_FN("pixel", (js_method<target_method<record_mark<Kind::pixel, 2>>>), 2, 0),
  JS_FN("line", (js_method<target_method<record_mark<Kind::line, 4>>>), 4, 0),
  JS_FN("circle_fill", (js_method<target_method<record_mark<Kind::circle_fill, 3>>>), 3, 0),
  JS_FN("polyline", js_method<target_method<record_polyline>>, 1, 0),
  JS_FN("stroke", js_method<target_method<record_stroke>>, 1, 0),
  JS_FS_END
};

JS(geometry_layer_draw) {
  if (argc != 1 || !argv[0].isObject() || !JS::IsCallable(&argv[0].toObject()))
    JS_ERROR("draw requires one synchronous callback");
  GET_LAYER(GeoLayer);
  JS::RootedObject target(cx, JS_NewObject(cx, &target_class));
  if (!target || !JS_DefineFunctions(cx, target, target_methods))
    return false;
  DrawingScope scope(*lay, target);
  JS::RootedValue argument(cx, JS::ObjectValue(*target)), result(cx);
  if (!JS::Call(cx, JS::UndefinedHandleValue, argv[0], JS::HandleValueArray(argument), &result))
    return false;
  scope.expire(); // A returned object's then getter may itself run script.
  if (result.isObject()) {
    JS::RootedObject object(cx, &result.toObject());
    if (JS::IsPromiseObject(object))
      JS_ERROR("draw callbacks must finish synchronously");
    JS::RootedValue then(cx);
    if (!JS_GetProperty(cx, object, "then", &then))
      return false;
    if (then.isObject() && JS::IsCallable(&then.toObject()))
      JS_ERROR("draw callbacks must finish synchronously");
  }
  if (scope.failed)
    JS_ERROR("drawing contains a rejected operation");
  if (!lay->publish(scope.drawing))
    JS_ERROR("could not publish drawing");
  return true;
}

JS(geometry_layer_export_cue) {
  if (argc != 2)
    JS_ERROR("exportCue requires a project-relative path and a JSON cue string");
  std::string path, text;
  if (!js_get_string(cx, argv[0], path) || !js_get_string(cx, argv[1], text))
    return false;
  try {
    const auto digest = freej_edit::export_geometry_cue(freej_edit::geometry_cue_path(path), text);
    JS::RootedString result(cx, JS_NewStringCopyN(cx, digest.data(), digest.size()));
    if (!result) return false;
    rval.setString(result);
    return true;
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
    return false;
  }
}

JS(geometry_layer_cue_frame) {
  if (argc != 4)
    JS_ERROR("cueFrame requires path, SHA-256 identity, frame and layer indices");
  GET_LAYER(GeoLayer);
  std::string path, digest;
  if (!js_get_string(cx, argv[0], path) || !js_get_string(cx, argv[1], digest))
    return false;
  if (!integer_in_range(argv[2], 0, 4095) || !integer_in_range(argv[3], 0, 7))
    JS_ERROR("expected bounded frame and layer indices");
  try {
    const auto cue = freej_edit::load_geometry_cue(freej_edit::geometry_cue_path(path), digest);
    if (lay->geo.w != cue.width || lay->geo.h != cue.height)
      JS_ERROR("cue canvas must match the GeometryLayer");
    if (!lay->publish(cue.drawing(argv[2].toNumber(), argv[3].toNumber())))
      JS_ERROR("could not publish cue frame");
    return true;
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
    return false;
  }
}

} // namespace

JS(geometry_layer_polyline) {
  JS_CHECK_ARGC(1);
  GET_LAYER(GeoLayer);
  return draw_contour(cx, *lay, argc, argv, 2, &GeoLayer::polyline);
}

JS(geometry_layer_polygon) {
  JS_CHECK_ARGC(1);
  GET_LAYER(GeoLayer);
  return draw_contour(cx, *lay, argc, argv, 3, &GeoLayer::polygon);
}

JS(geometry_layer_polygon_fill) {
  JS_CHECK_ARGC(1);
  GET_LAYER(GeoLayer);
  return draw_contour(cx, *lay, argc, argv, 3, &GeoLayer::polygon_fill);
}

JS(geometry_layer_bezier) {
  JS_CHECK_ARGC(2);
  GET_LAYER(GeoLayer);
  if (!integer_in_range(argv[1], 2, max_bezier_steps))
    JS_ERROR("Bézier steps must be an integer in range");
  const auto steps = static_cast<uint32_t>(argv[1].toNumber());
  Contour contour;
  uint32_t color;
  if (!read_contour(cx, argv[0], 3, steps, contour) ||
      !contour_color(cx, argc, argv, 2, lay->get_color(), color))
    return false;
  if (lay->bezier(contour.x.data(), contour.y.data(), int(contour.x.size()), steps, color) < 0)
    JS_ERROR("could not draw Bézier");
  return true;
}

