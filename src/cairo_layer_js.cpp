/*  FreeJ
 *  (c) Copyright 2009-2010 Denis Roio <jaromil@dyne.org>
 *
 * This source code  is free software; you can  redistribute it and/or
 * modify it under the terms of the GNU Public License as published by
 * the Free Software  Foundation; either version 3 of  the License, or
 * (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but  WITHOUT ANY  WARRANTY; without  even the  implied  warranty of
 * MERCHANTABILITY or FITNESS FOR  A PARTICULAR PURPOSE.  Please refer
 * to the GNU Public License for more details.
 *
 * You should  have received  a copy of  the GNU Public  License along
 * with this source code; if  not, write to: Free Software Foundation,
 * Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */

#include <jsparser.h>
#include <callbacks_js.h>
#include <jsparser_data.h>
#include <config.h>

#ifdef WITH_CAIRO
#include <cairo_layer.h>
#include "geo_path_js.h"
#include "vector_draw_js.h"


DECLARE_CLASS("VectorLayer", vector_layer_class);

namespace {
JS(vector_layer_clear);
JS(vector_layer_packed_color);
JS(vector_layer_circle_fill);

template<BindingMethod method>
JS(guarded_write) {
  GET_LAYER(CairoLayer);
  return vector_canvas_write_allowed(cx, *lay) && method(cx, obj, argc, argv, rval);
}

template<BindingProperty property>
JSP(guarded_property) {
  GET_LAYER(CairoLayer);
  return vector_canvas_write_allowed(cx, *lay) && property(cx, obj, vp);
}

}


////////////////////////////////
// Vector Layer methods
// basically exposing Cairo's API

JSFunctionSpec vector_layer_methods[] = {
  ENTRY_METHODS(vector_layer_class),
  JS_FN("set_color", (js_method<guarded_write<vector_layer_color>, &vector_layer_class>), 4, 0),
  JS_FN("translate", (js_method<guarded_write<vector_layer_translate>, &vector_layer_class>), 2, 0),
  JS_FN("scale", (js_method<guarded_write<vector_layer_scale>, &vector_layer_class>), 2, 0),
  JS_FN("rotate", (js_method<guarded_write<vector_layer_rotate>, &vector_layer_class>), 1, 0),
  JS_FN("save", (js_method<guarded_write<vector_layer_save>, &vector_layer_class>), 0, 0),
  JS_FN("restore", (js_method<guarded_write<vector_layer_restore>, &vector_layer_class>), 0, 0),
  JS_FN("lineTo", (js_method<guarded_write<vector_layer_lineto>, &vector_layer_class>), 2, 0),
  JS_FN("beginPath", (js_method<guarded_write<vector_layer_beginpath>, &vector_layer_class>), 0, 0),
  JS_FN("moveTo", (js_method<guarded_write<vector_layer_moveto>, &vector_layer_class>), 2, 0),
  JS_FN("quadraticCurveTo", (js_method<guarded_write<vector_layer_quadcurveto>, &vector_layer_class>), 4, 0),
  JS_FN("bezierCurveTo", (js_method<guarded_write<vector_layer_beziercurveto>, &vector_layer_class>), 6, 0),
  JS_FN("arc", (js_method<guarded_write<vector_layer_arc>, &vector_layer_class>), 5, 0),
  JS_FN("rect", (js_method<guarded_write<vector_layer_rect>, &vector_layer_class>), 4, 0),
  JS_FN("closePath", (js_method<guarded_write<vector_layer_closepath>, &vector_layer_class>), 0, 0),
  JS_FN("fill", (js_method<guarded_write<vector_layer_fill>, &vector_layer_class>), 4, 0),
  JS_FN("fillRect", (js_method<guarded_write<vector_layer_fillrect>, &vector_layer_class>), 4, 0),
  JS_FN("path", (js_method<freej_path_js::create, &vector_layer_class>), 0, 0),
  JS_FN("draw", (js_method<vector_layer_draw, &vector_layer_class>), 1, 0),
  JS_FN("rgba", (js_method<vector_layer_rgba, &vector_layer_class>), 1, 0),
  JS_FN("exportCue", (js_method<vector_layer_export_cue, &vector_layer_class>), 2, 0),
  JS_FN("cueFrame", (js_method<vector_layer_cue_frame, &vector_layer_class>), 4, 0),
  JS_FN("stroke", (js_method<guarded_write<vector_layer_stroke>, &vector_layer_class>), 4, 0),
  JS_FN("clear", (js_method<guarded_write<vector_layer_clear>, &vector_layer_class>), 0, 0),
  JS_FN("color", (js_method<guarded_write<vector_layer_packed_color>, &vector_layer_class>), 1, 0),
  JS_FN("circle_fill", (js_method<guarded_write<vector_layer_circle_fill>, &vector_layer_class>), 3, 0),
  JS_FN("push_color", (js_method<guarded_write<vector_layer_push_color>, &vector_layer_class>), 0, 0),
  JS_FN("pop_color", (js_method<guarded_write<vector_layer_pop_color>, &vector_layer_class>), 0, 0),
  JS_FS_END
};


JSPropertySpec vector_layer_properties[] = {
  JS_PSGS("fillStyle", (js_property<&vector_layer_class, vector_layer_fillstyle_g>), (js_property<&vector_layer_class, guarded_property<vector_layer_fillstyle_s>, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSGS("strokeStyle", (js_property<&vector_layer_class, vector_layer_strokestyle_g>), (js_property<&vector_layer_class, guarded_property<vector_layer_strokestyle_s>, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSGS("lineCap", (js_property<&vector_layer_class, vector_layer_linecap_g>), (js_property<&vector_layer_class, guarded_property<vector_layer_linecap_s>, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSGS("lineWidth", (js_property<&vector_layer_class, vector_layer_linewidth_g>), (js_property<&vector_layer_class, guarded_property<vector_layer_linewidth_s>, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PS_END
};


// properties TODO: fillStyle, strokeStyle, lineCap, lineWidth

JS_CONSTRUCTOR("VectorLayer", vector_layer_constructor, CairoLayer);



bool CairoLayer::set_color(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv, int idx) {

  double r,g,b,a;

  if(argc==1) {

    if (!js_get_double(cx, argv[idx], g))
      return false;
    func("%s gray [%.2f]", __FUNCTION__, g);
    js_debug_argument(cx, argv[idx]);
    color->set_gray(g);
    return true;

  } else if(argc==2) {

    if (!js_get_double(cx, argv[idx], g))
      return false;
    if (!js_get_double(cx, argv[idx+1], a))
      return false;

    // g is a double
    // a is a signed integer
    func("%s gray [%.2f] alpha [%.2f]", __FUNCTION__, g, a);
    js_debug_property(cx, argv[idx]);
    js_debug_property(cx, argv[idx+1]);

    color->set_gray_alpha(g,a);
    return true;

  } else if(argc==3) {
    if (!js_get_double(cx, argv[idx], r))
      return false;
    if (!js_get_double(cx, argv[idx+1], g))
      return false;
    if (!js_get_double(cx, argv[idx+2], b))
      return false;

    func("%s r[%.2f] g[%.2f] b[%.2f]", __FUNCTION__, r, g, b);
    //    js_debug_property(cx, &argv[idx]);
    //    js_debug_property(cx, &argv[idx+1]);
    //    js_debug_property(cx, &argv[idx+2]);

    color->set_rgb(r, g, b);
    return true;

  } else if(argc==4) {

    if (!js_get_double(cx, argv[idx], r))
      return false;
    if (!js_get_double(cx, argv[idx+1], g))
      return false;
    if (!js_get_double(cx, argv[idx+2], b))
      return false;
    if (!js_get_double(cx, argv[idx+3], a))
      return false;

    func("%s r[%.2f] g[%.2f] b[%.2f] a[%.2f]", __FUNCTION__, r, g, b, a);
    // js_debug_property(cx, &argv[idx]);
    // js_debug_property(cx, &argv[idx+1]);
    // js_debug_property(cx, &argv[idx+2]);
    // js_debug_property(cx, &argv[idx+3]);

    color->set_rgba(r, g, b, a);
    return true;
    
  }

  error("usage of color with %u args not (yet?) supported",argc);

  return false;
}

JS(vector_layer_color) {

  GET_LAYER(CairoLayer);

  lay->set_color(cx, argc, argv, 0);
  return true;
}

JS(vector_layer_translate) {

  JS_CHECK_ARGC(2);

  GET_LAYER(CairoLayer);

  int32_t tx, ty;
  
  if (!js_get_int(cx, argv[0], tx))
    return false;
  if (!js_get_int(cx, argv[1], ty))
    return false;

  func("%s x[%i] y[%i]", __FUNCTION__, tx, ty);

  lay->translate(tx, ty);

  return true;
}

JS(vector_layer_scale) {
  JS_CHECK_ARGC(2);

  GET_LAYER(CairoLayer);

  double sx, sy;
  if (!js_get_double(cx, argv[0], sx))
    return false;
  if (!js_get_double(cx, argv[1], sy))
    return false;

  func("%s x[%.2f] y[%.2f]", __FUNCTION__, sx, sy );

  lay->scale(sx, sy);

  return true;

}

JS(vector_layer_rotate) {
  JS_CHECK_ARGC(1);

  GET_LAYER(CairoLayer);

  JS_PROP_DOUBLE(angle, argv[0]);

  func("%s angle[%.2f]", __FUNCTION__, angle);

  lay->rotate(angle);

  return true;

}

JS(vector_layer_save) {
  GET_LAYER(CairoLayer);
  lay->save();
  return true;
}
JS(vector_layer_restore) {
  GET_LAYER(CairoLayer);
  lay->restore();
  return true;
}

JS(vector_layer_lineto) {

  JS_CHECK_ARGC(2);

  GET_LAYER(CairoLayer);

  int32_t x, y;
  if (!js_get_int(cx, argv[0], x))
    return false;
  if (!js_get_int(cx, argv[1], y))
    return false;

  func("%s x[%i] y[%i]", __FUNCTION__ , x, y );

  lay->line_to(x, y);

  return true;
}

JS(vector_layer_beginpath) {
  GET_LAYER(CairoLayer);  
  lay->new_path();
  return true;
}
JS(vector_layer_closepath) {
  GET_LAYER(CairoLayer);  
  lay->close_path();
  return true;
}

JS(vector_layer_moveto) {

  JS_CHECK_ARGC(2);

  GET_LAYER(CairoLayer);

  int32_t x, y;
  if (!js_get_int(cx, argv[0], x))
    return false;
  if (!js_get_int(cx, argv[1], y))
    return false;

  func("%s x[%i] y[%i]", __FUNCTION__, x, y  );

  lay->move_to(x, y);

  return true;
}

JS(vector_layer_quadcurveto) {

  JS_CHECK_ARGC(4);
  GET_LAYER(CairoLayer);

  int32_t x1, y1;
  if (!js_get_int(cx, argv[0], x1))
    return false;
  if (!js_get_int(cx, argv[1], y1))
    return false;

  int32_t x2, y2;
  if (!js_get_int(cx, argv[2], x2))
    return false;
  if (!js_get_int(cx, argv[3], y2))
    return false;

  
  lay->quad_curve_to( x1, y1, x2, y2) ;

  return true;
}

JS(vector_layer_beziercurveto) {

  JS_CHECK_ARGC(6);

  GET_LAYER(CairoLayer);

  int32_t x1, y1;
  if (!js_get_int(cx, argv[0], x1))
    return false;
  if (!js_get_int(cx, argv[1], y1))
    return false;

  int32_t x2, y2;
  if (!js_get_int(cx, argv[2], x2))
    return false;
  if (!js_get_int(cx, argv[3], y2))
    return false;

  int32_t x3, y3;
  if (!js_get_int(cx, argv[4], x3))
    return false;
  if (!js_get_int(cx, argv[5], y3))
    return false;
  
  func("Vector bezier curve :: x1[%i] y1[%i] x2[%i] y2[%i] x3[%i] y3[%i]",
       x1, y1, x2, y2, x3, y3 );
  
  lay->curve_to(x1, y1, x2, y2, x3, y3);

  return true;
}

JS(vector_layer_rect) {
  JS_CHECK_ARGC(4);

  GET_LAYER(CairoLayer);

  double x1, y1, x2, y2;
  if (!js_get_double(cx, argv[0], x1))
    return false;
  if (!js_get_double(cx, argv[1], y1))
    return false;
  if (!js_get_double(cx, argv[2], x2))
    return false;
  if (!js_get_double(cx, argv[3], y2))
    return false;

  func("Vector rect :: x[%i] y[%i] to x[%i] y[%i]",x1, y1, x2, y2);

  lay->rect(x1, y1, x2, y2);

  return true;

}

JS(vector_layer_arc) {

  JS_CHECK_ARGC(5);

  GET_LAYER(CairoLayer);

  int32_t xc, yc;
  if (!js_get_int(cx, argv[0], xc))
    return false;
  if (!js_get_int(cx, argv[1], yc))
    return false;

  double radius, angle1, angle2;
  if (!js_get_double(cx, argv[2], radius))
    return false;
  if (!js_get_double(cx, argv[3], angle1))
    return false;
  if (!js_get_double(cx, argv[4], angle2))
    return false;

  func("Vector arc :: x[%i] y[%i] rad[%.2f] angle1[%.2f] angle2[%.2f]",
       xc, yc, radius, angle1, angle2 );
  
  lay->arc(xc, yc, radius, angle1, angle2);

  return true;
}

JS(vector_layer_fillrect) {

  JS_CHECK_ARGC(4);

  GET_LAYER(CairoLayer);  

  int32_t x1, y1;
  if (!js_get_int(cx, argv[0], x1))
    return false;
  if (!js_get_int(cx, argv[1], y1))
    return false;

  int32_t x2, y2;
  if (!js_get_int(cx, argv[2], x2))
    return false;
  if (!js_get_int(cx, argv[3], y2))
    return false;

  func("Vector fill_rect :: x1[%i] y1[%i] x2[%i] y2[%i]",
       x1, y1, x2, y2);

  lay->fill_rect(x1, y1, x2, y2);

  return true;
}
  
JS(vector_layer_fill) {
  func("%s",__FUNCTION__);
  GET_LAYER(CairoLayer);

  if(argc>0)
    lay->set_color(cx, argc, argv, 0);

  lay->fill();
  return true;
}
JS(vector_layer_stroke) {
  GET_LAYER(CairoLayer);
  if (argc && argv[0].isObject()) {
    freej_path_js::Stroke stroke;
    if (argc > 2)
      JS_ERROR("expected path and optional stroke options");
    if (!freej_path_js::read_stroke(cx, argc, argv, stroke))
      return false;
    if (!lay->stroke_path(*stroke.path, stroke.end, stroke.offset, stroke.ink))
      JS_ERROR("could not stroke path");
    return true;
  }

  if (argc > 4)
    JS_ERROR("expected at most four color channels");
  if (argc && !lay->set_color(cx, argc, argv, 0))
    return false;
  lay->stroke();
  return true;
}

namespace {

bool optional_ink(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv,
                  unsigned index, std::optional<uint32_t> &ink) {
  if (argc <= index || argv[index].isUndefined())
    return true;
  if (!argv[index].isNumber())
    JS_ERROR("expected a packed numeric color");
  ink = JS::ToUint32(argv[index].toNumber());
  return true;
}

JS(vector_layer_clear) {
  GET_LAYER(CairoLayer);
  std::optional<uint32_t> ink;
  if (argc > 1)
    JS_ERROR("clear accepts one optional packed color");
  if (!optional_ink(cx, argc, argv, 0, ink))
    return false;
  if (!lay->clear(ink))
    JS_ERROR("could not clear layer");
  return true;
}

JS(vector_layer_packed_color) {
  GET_LAYER(CairoLayer);
  if (argc == 3 || argc == 4)
    return lay->set_color(cx, argc, argv, 0);
  if (argc != 1 || !argv[0].isNumber())
    JS_ERROR("expected a packed color or RGB(A) channels");
  const auto rgba = JS::ToUint32(argv[0].toNumber());
  lay->color->set_rgba(rgba >> 24, (rgba >> 16) & 0xff, (rgba >> 8) & 0xff, rgba & 0xff);
  return true;
}

JS(vector_layer_circle_fill) {
  GET_LAYER(CairoLayer);
  double x, y, radius;
  std::optional<uint32_t> ink;
  if (argc < 3 || argc > 4)
    JS_ERROR("expected x, y, radius and optional packed color");
  if (!js_get_double(cx, argv[0], x) || !js_get_double(cx, argv[1], y) ||
      !js_get_double(cx, argv[2], radius) || !optional_ink(cx, argc, argv, 3, ink))
    return false;
  if (x < GeoPath::min_coordinate || x > GeoPath::max_coordinate ||
      y < GeoPath::min_coordinate || y > GeoPath::max_coordinate ||
      radius < 0 || radius > GeoPath::max_coordinate)
    JS_ERROR("circle coordinates and radius are out of range");
  if (!lay->circle_fill(x, y, radius, ink))
    JS_ERROR("could not fill circle");
  return true;
}

} // namespace

JS(vector_layer_push_color) {
  func("%s",__FUNCTION__);
  GET_LAYER(CairoLayer);  
  lay->push_color();
  return true;
}
JS(vector_layer_pop_color) {
  func("%s",__FUNCTION__);
  GET_LAYER(CairoLayer);  
  lay->pop_color();
  return true;
}

JSP(vector_layer_fillstyle_g) {
  func("%s",__FUNCTION__);
  //  js_debug_property(cx, vp);

  //  GET_LAYER(CairoLayer);

  return true;
}
JSP(vector_layer_fillstyle_s) {
  func("%s",__FUNCTION__);
  //  js_debug_property(cx, vp);

  GET_LAYER(CairoLayer);

  // check if this makes sense
  int32_t rule;
  if (!js_get_int(cx, vp, rule)) return false;
  cairo_set_fill_rule(lay->cairo, static_cast<cairo_fill_rule_t>(rule));

  // if( JSVAL_IS_NUM(vp) )
  //   func("FILLSTYLE set is NUMBER");

  // if( (vp).isObject() )
  //   func("FILLSTYLE set is OBJECT");

  // if( JS_IsArrayObject(cx, &(vp).toObject() ) )
  //   func("FILLSTYLE set is ARRAY");

  return true;
}

JSP(vector_layer_strokestyle_g) { 
  func("%s",__FUNCTION__);
  //  js_debug_property(cx, vp);

  return true;
}
JSP(vector_layer_strokestyle_s) { 
  func("%s",__FUNCTION__);
  //  js_debug_property(cx, vp);

  //  GET_LAYER(CairoLayer);  

  //  JS_PROP_NUMBER(num, vp);
  //  func("num is %f", num);

  // if( (vp).isObject() )
  //   func("FILLSTYLE set is OBJECT");
  
  // if( JS_IsArrayObject(cx, &(vp).toObject() ) )
  //   func("FILLSTYLE set is ARRAY");
  
  return true;
}

JSP(vector_layer_linecap_g)     {
  func("%s",__FUNCTION__);
  //  js_debug_property(cx, vp);

  return true;
}
JSP(vector_layer_linecap_s)     {
  //  js_debug_property(cx, vp);

  GET_LAYER(CairoLayer);  

  std::string cap;
  if (!js_get_string(cx, vp, cap)) return false;
  if (cap.empty()) return true;
  switch(cap[0]) { // we parse fast, using only first letter
    // [b]utt, [r]ound, [s]quare
  case 'b':
    cairo_set_line_cap(lay->cairo, CAIRO_LINE_CAP_BUTT);
    break;
  case 'r':
    cairo_set_line_cap(lay->cairo, CAIRO_LINE_CAP_ROUND);
    break;
  case 's':
    cairo_set_line_cap(lay->cairo, CAIRO_LINE_CAP_SQUARE);
    break;
  default:
    error("VectorLayer line cap not supported: %s", cap.c_str());
    error("use: butt, round or square");
    break;
  }
  return true;
}

JSP(vector_layer_linewidth_g)   { 
  func("%s",__FUNCTION__);
  //  js_debug_property(cx, vp);

  GET_LAYER(CairoLayer);  

  vp.setNumber(cairo_get_line_width(lay->cairo));

  return true; }

JSP(vector_layer_linewidth_s)   {
  func("%s",__FUNCTION__);
  //  js_debug_property(cx, vp);

  GET_LAYER(CairoLayer);  

  JS_PROP_DOUBLE(wid, vp);

  lay->set_line_width(wid);

  return true;
}

#endif
