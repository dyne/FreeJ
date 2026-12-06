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
#include <cmath>
#include <js/PropertyDescriptor.h>
#include <limits>
#include <new>

DECLARE_CLASS("GeometryLayer", geometry_layer_class);

////////////////////////////////
// Geometry Layer methods

JSFunctionSpec geometry_layer_methods[] = {
  ENTRY_METHODS(geometry_layer_class)  ,
  JS_FN("clear", (js_method<geometry_layer_clear, &geometry_layer_class>), 0, 0),
  JS_FN("color", (js_method<geometry_layer_color, &geometry_layer_class>), 4, 0),
  JS_FN("pixel", (js_method<geometry_layer_pixel, &geometry_layer_class>), 2, 0),
  JS_FN("hline", (js_method<geometry_layer_hline, &geometry_layer_class>), 3, 0),
  JS_FN("vline", (js_method<geometry_layer_vline, &geometry_layer_class>), 3, 0),
  JS_FN("rectangle", (js_method<geometry_layer_rectangle, &geometry_layer_class>), 4, 0),
  JS_FN("rectangle_fill", (js_method<geometry_layer_rectangle_fill, &geometry_layer_class>), 4, 0),
  JS_FN("line", (js_method<geometry_layer_line, &geometry_layer_class>), 4, 0),
  JS_FN("aaline", (js_method<geometry_layer_aaline, &geometry_layer_class>), 4, 0),
  JS_FN("circle", (js_method<geometry_layer_circle, &geometry_layer_class>), 3, 0),
  JS_FN("aacircle", (js_method<geometry_layer_aacircle, &geometry_layer_class>), 3, 0),
  JS_FN("circle_fill", (js_method<geometry_layer_circle_fill, &geometry_layer_class>), 3, 0),
  JS_FN("ellipse", (js_method<geometry_layer_ellipse, &geometry_layer_class>), 4, 0),
  JS_FN("aaellipse", (js_method<geometry_layer_aaellipse, &geometry_layer_class>), 4, 0),
  JS_FN("ellipse_fill", (js_method<geometry_layer_ellipse_fill, &geometry_layer_class>), 4, 0),
  JS_FN("pie", (js_method<geometry_layer_pie, &geometry_layer_class>), 5, 0),
  JS_FN("pie_fill", (js_method<geometry_layer_pie_fill, &geometry_layer_class>), 5, 0),
  JS_FN("trigon", (js_method<geometry_layer_trigon, &geometry_layer_class>), 6, 0),
  JS_FN("aatrigon", (js_method<geometry_layer_aatrigon, &geometry_layer_class>), 6, 0),
  JS_FN("trigon_fill", (js_method<geometry_layer_trigon_fill, &geometry_layer_class>), 6, 0),
  JS_FN("polyline", (js_method<geometry_layer_polyline, &geometry_layer_class>), 1, 0),
  JS_FN("polygon", (js_method<geometry_layer_polygon, &geometry_layer_class>), 1, 0),
  JS_FN("polygon_fill", (js_method<geometry_layer_polygon_fill, &geometry_layer_class>), 1, 0),
  JS_FN("bezier", (js_method<geometry_layer_bezier, &geometry_layer_class>), 2, 0),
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

bool array_length(JSContext *cx, JS::HandleValue value, uint32_t &length) {
  bool is_array;
  if (!JS::IsArrayObject(cx, value, &is_array))
    return false;
  if (!is_array)
    JS_ERROR("expected an array");
  JS::RootedObject array(cx, &value.toObject());
  return JS::GetArrayLength(cx, array, &length);
}

bool contour_element(JSContext *cx, JS::HandleObject array, uint32_t index,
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

bool integer_in_range(JS::HandleValue value, double minimum, double maximum) {
  if (!value.isNumber())
    return false;
  const double number = value.toNumber();
  return number >= minimum && number <= maximum && std::trunc(number) == number;
}

bool contour_coord(JSContext *cx, JS::HandleObject pair, uint32_t index, int16_t &out) {
  JS::RootedValue coord(cx);
  if (!contour_element(cx, pair, index, &coord))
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
    if (!contour_element(cx, array, i, &element) || !array_length(cx, element, length))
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
                   unsigned index, GeoLayer &layer, uint32_t &color) {
  if (argc <= index) {
    color = layer.get_color();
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
      !contour_color(cx, argc, argv, 1, layer, color))
    return false;
  if ((layer.*draw)(contour.x.data(), contour.y.data(), int(contour.x.size()), color) < 0)
    JS_ERROR("could not draw contour");
  return true;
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
      !contour_color(cx, argc, argv, 2, *lay, color))
    return false;
  if (lay->bezier(contour.x.data(), contour.y.data(), int(contour.x.size()), steps, color) < 0)
    JS_ERROR("could not draw Bézier");
  return true;
}

